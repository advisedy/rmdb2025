/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan
PSL v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY
KIND, EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE. See the
Mulan PSL v2 for more details. */

#pragma once

#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "executor_cond_help.h"
#include "index/ix.h"
#include "system/sm.h"

class IndexScanExecutor : public AbstractExecutor {
 private:
  std::string tab_name_;          // 表名称
  TabMeta tab_;                   // 表的元数据
  std::vector<Condition> conds_;  // 扫描条件
  std::vector<Condition> conds2_;
  RmFileHandle *fh_;                  // 表的数据文件句柄
  std::vector<ColMeta> cols_;         // 需要读取的字段
  size_t len_;                        // 选取出来的一条记录的长度
  std::vector<Condition> fed_conds_;  // 扫描条件，和conds_字段相同

  std::vector<std::string>
      index_col_names_;   // index scan涉及到的索引包含的字段
  IndexMeta index_meta_;  // index scan涉及到的索引元数据

  Rid rid_;
  std::unique_ptr<RecScan> scan_;

  SmManager *sm_manager_;

  std::unique_ptr<RmRecord> now_record_{nullptr};

  std::unordered_map<Rid, bool, RidHash> has_rid_map_;

 public:
  IndexScanExecutor(SmManager *sm_manager, std::string tab_name,
                    std::vector<Condition> conds,
                    std::vector<std::string> index_col_names, Context *context)
      : has_rid_map_(), now_record_(nullptr) {
    sm_manager_ = sm_manager;
    context_ = context;
    tab_name_ = std::move(tab_name);
    tab_ = sm_manager_->db_.get_table(tab_name_);
    conds_ = std::move(conds);
    // index_no_ = index_no;
    index_col_names_ = index_col_names;
    index_meta_ = *(tab_.get_index_meta(index_col_names_));
    fh_ = sm_manager_->fhs_.at(tab_name_).get();
    cols_ = tab_.cols;
    len_ = cols_.back().offset + cols_.back().len;
    std::map<CompOp, CompOp> swap_op = {
        {OP_EQ, OP_EQ}, {OP_NE, OP_NE}, {OP_LT, OP_GT},
        {OP_GT, OP_LT}, {OP_LE, OP_GE}, {OP_GE, OP_LE},
    };

    for (auto &cond : conds_) {
      if (cond.lhs_col.tab_name != tab_name_) {
        // lhs is on other table, now rhs must be on this table
        assert(!cond.is_rhs_val && cond.rhs_col.tab_name == tab_name_);
        // swap lhs and rhs
        std::swap(cond.lhs_col, cond.rhs_col);
        cond.op = swap_op.at(cond.op);
      }
    }
    fed_conds_ = conds_;
    conds2_.clear();
    has_rid_map_.clear();
  }

  void set_min(char *key, int pos) {
    // pos = std::min(pos, conds2_.size());
    SV::set_min(key, pos, conds2_, index_meta_.cols);
  }
  void set_max(char *key, int pos) {
    SV::set_max(key, pos, conds2_, index_meta_.cols);
  }

  // 获取conds中我们想要的那一个cond
  int get_cond_by_colname(const std::vector<Condition> &conds,
                          const std::string &name) {
    for (int i = 0; i < conds.size(); i++) {
      if (conds[i].lhs_col.col_name != name) {
        continue;
      }
      if (conds[i].lhs_col.tab_name != tab_name_) {
        continue;
      }
      return i;
    }
    return -1;
  }

  void beginTuple() override {
    has_rid_map_.clear();
    conds2_
        .clear();  // 我焯这个清空至关重要!!!!否则调用多次beginTuple会导致段错误!!!!!!
    std::string ix_name = sm_manager_->get_ix_manager()->get_index_name(
        index_meta_.tab_name, index_meta_.cols);

    auto &tree = sm_manager_->ihs_[ix_name];

    auto lower = tree->leaf_begin();
    auto upper = tree->leaf_end();

    // int pos = -1;

    bool flag = 0;

    for (auto &index_col : index_meta_.cols) {
      int pos = get_cond_by_colname(conds_, index_col.name);
      if (pos == -1) {
        flag = 1;
        break;
      }
      auto cond = conds_[pos];
      if (cond.op != OP_EQ) {
        flag = 1;
        conds2_.push_back(cond);
        break;
      }
      conds2_.push_back(cond);
    }
    assert(!conds2_.empty());
    int len = index_meta_.col_tot_len;
    char *key = new char[len];
    // // 全是等号
    if (!flag) {
      int pos = conds2_.size();
      set_min(key, pos);
      lower = tree->lower_bound(key);
      set_max(key, pos);
      upper = tree->upper_bound(key);
    } else {
      int pos = conds2_.size() - 1;
      switch (conds2_.back().op) {
        case OP_EQ:
          pos += 1;
          set_min(key, pos);
          lower = tree->lower_bound(key);
          set_max(key, pos);
          upper = tree->upper_bound(key);
          break;
        case OP_GE:
          set_min(key, pos + 1);
          lower = tree->lower_bound(key);
          //   if (pos > 0) {
          set_max(key, pos);
          upper = tree->upper_bound(key);
          //   }
          break;
        case OP_GT:
          set_max(key, pos + 1);
          lower = tree->lower_bound(key);
          //   if (pos > 0) {
          set_max(key, pos);
          upper = tree->upper_bound(key);
          //   }
          break;
        case OP_LE:
          //   set_max(key, pos + 1);
          //   upper = tree->upper_bound(key);
          //   if (pos > 0) {
          //   set_min(key, pos);
          //   lower = tree->lower_bound(key);
          //   }
          //   if (pos - 1 >= 0) {
          set_min(key, pos);
          lower = tree->lower_bound(key);
          //   }
          set_max(key, pos + 1);
          upper = tree->upper_bound(key);
          break;
        case OP_LT:

          //   set_min(key, pos + 1);
          //   upper = tree->lower_bound(key);
          //   if (pos > 0) {
          //   set_min(key, pos);
          //   lower = tree->lower_bound(key);
          //   }
          //   if (pos - 1 >= 0) {
          set_min(key, pos);
          lower = tree->lower_bound(key);
          //   }
          set_min(key, pos + 1);
          upper = tree->upper_bound(key);
          break;
        default:
          assert(0);
          break;
      }
    }

    delete[] key;
    // lower = tree->leaf_begin();
    // upper = tree->leaf_end();
    scan_ = std::make_unique<IxScan>(tree.get(), lower, upper,
                                     sm_manager_->get_bpm());
    for (; !scan_->is_end(); scan_->next()) {
      rid_ = scan_->rid();
      if (has_rid_map_[rid_]) {
        continue;
      }
      auto record = fh_->get_record(rid_, context_);
      if (record == nullptr) {
        continue;
      }
      now_record_ = context_->tx_manager_->MVCCGetOKRecord(context_, tab_name_,
                                                           rid_, *record);
      if (now_record_ == nullptr) continue;
      if (EC::compareConds(now_record_, cols_, conds_)) {
        if (has_rid_map_.find(rid_) == has_rid_map_.end()) {
          has_rid_map_[rid_] = true;
          break;
        }
      }
    }
  }

  void nextTuple() override {
    // return;
    if (scan_->is_end()) {
      return;
    }
    scan_->next();
    for (; !scan_->is_end(); scan_->next()) {
      rid_ = scan_->rid();
      auto record = fh_->get_record(rid_, context_);
      if (record == nullptr) {
        continue;
      }
      now_record_ = context_->tx_manager_->MVCCGetOKRecord(context_, tab_name_,
                                                           rid_, *record);
      if (now_record_ == nullptr) continue;
      if (EC::compareConds(now_record_, cols_, conds_)) {
        if (has_rid_map_.find(rid_) == has_rid_map_.end()) {
          has_rid_map_[rid_] = true;
          break;
        }
      }
    }
  }

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return rid_; }

  bool is_end() const override { return ((scan_->is_end())); }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "IxScanExecutor"; };

  size_t tupleLen() const override { return len_; };
};
