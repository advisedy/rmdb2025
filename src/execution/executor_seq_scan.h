/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "index/ix.h"
#include "system/sm.h"

class SeqScanExecutor : public AbstractExecutor {
 private:
  std::string tab_name_;              // 表的名称
  std::vector<Condition> conds_;      // scan的条件
  RmFileHandle *fh_;                  // 表的数据文件句柄
  std::vector<ColMeta> cols_;         // scan后生成的记录的字段
  size_t len_;                        // scan后生成的每条记录的长度
  std::vector<Condition> fed_conds_;  // 同conds_，两个字段相同

  Rid rid_;
  std::unique_ptr<RecScan> scan_;  // table_iterator

  SmManager *sm_manager_;

  std::unique_ptr<RmRecord> now_record_;

  bool has_done{false};

  // a>b返回1，=返回0，<返回-1
  int compare(const char *a, const char *b, int col_len, ColType col_type) {
    switch (col_type) {
      case TYPE_INT: {
        const int ai = *reinterpret_cast<const int *>(a);
        const int bi = *reinterpret_cast<const int *>(b);
        std::cout << ai << " " << bi << " " << (ai > bi) - (ai < bi)
                  << std::endl;
        return (ai > bi) - (ai < bi);
      }
      case TYPE_FLOAT: {
        const float af = *reinterpret_cast<const float *>(a);
        const float bf = *reinterpret_cast<const float *>(b);
        std::cout << af << " " << bf << " " << (af > bf) - (af < bf)
                  << std::endl;
        return (af > bf) - (af < bf);
      }
      case TYPE_STRING:
        std::cout << "WHAT!?" << std::endl;
        return memcmp(a, b, col_len);
      default:
        throw InternalError("Unexpected data type!");
    }
  }

  // 目前的col_meta知道了，cond也知道了，来判断出来record是否可以
  bool cmp_cond(const RmRecord *record, ColMeta col_meta, Condition &cond) {
    // RmRecord l_record = *record;
    // Condition r_cond = cond;
    // int l_offset = col_meta.offset;
    // return false;
    // 如果右边是一个val的话

    if (cond.is_rhs_val) {
      // 得到col_meta对应的值，然后进行比较
      char *lhs_data = record->data + col_meta.offset;
      char *rhs_data = cond.rhs_val.raw->data;

      Value l_v, r_v;

      // 解决int与float的比较问题
      if (cond.rhs_val.type != col_meta.type) {
        if (col_meta.type == ColType::TYPE_INT) {
          // 将record的value转化成float
          int a = *reinterpret_cast<const int *>(lhs_data);
          l_v.set_float(a);
          l_v.init_raw(sizeof(float));
          lhs_data = l_v.raw->data;
        } else if (col_meta.type == ColType::TYPE_FLOAT) {
          // 将cond的value转化成float
          int b = *reinterpret_cast<const int *>(rhs_data);
          r_v.set_float(b);
          r_v.init_raw(sizeof(float));
          rhs_data = r_v.raw->data;
        }
      }

      //   char *lhs_data = record->data + col_meta.offset;
      //   char *rhs_data = cond.rhs_val.raw->data;
      //   std::cout << "81283123asda2***\n";
      int cmp = compare(lhs_data, rhs_data, col_meta.len, col_meta.type);
      switch (cond.op) {
        case OP_EQ:
          return cmp == 0;
        case OP_NE:
          return cmp != 0;
        case OP_LT:
          return cmp < 0;
        case OP_GT:
          return cmp > 0;
        case OP_LE:
          return cmp <= 0;
        case OP_GE:
          return cmp >= 0;
        default:
          throw InternalError("Unexpected op type!");
      }
    } else {
      // 如果右边是一个col的话
      // TODO
      // 得到col_meta对应的值，和cond对应的列，然后找到cond对应的列的值，然后进行比较
    }

    return false;
  }

  // 传递record，cols，conds去判断这个record是否可以
  bool compareConds(const RmRecord *record, const std::vector<ColMeta> &cols,
                    std::vector<Condition> &conds) {
    for (size_t i = 0; i < conds.size(); i++) {
      Condition &cond = conds[i];
      bool fl = 0;
      for (size_t j = 0; j < cols.size(); j++) {
        if (cols[j].name != cond.lhs_col.col_name) {
          continue;
        }
        if (!cmp_cond(record, cols[j], cond)) {
          return false;
        } else {
          fl = 1;
          break;
        }
      }
      if (fl == 0) {
        return false;
      }
    }

    return true;
  }

 public:
  SeqScanExecutor(SmManager *sm_manager, std::string tab_name,
                  std::vector<Condition> conds, Context *context) {
    sm_manager_ = sm_manager;
    tab_name_ = std::move(tab_name);
    conds_ = std::move(conds);
    TabMeta &tab = sm_manager_->db_.get_table(tab_name_);
    fh_ = sm_manager_->fhs_.at(tab_name_).get();
    cols_ = tab.cols;
    len_ = cols_.back().offset + cols_.back().len;

    context_ = context;

    fed_conds_ = conds_;

    has_done = false;
  }

  void beginTuple() override {
    scan_ = std::make_unique<RmScan>(fh_);
    // std::cout << "start" << std::endl;
    rid_ = scan_->rid();
    // std::cout << "start2" << std::endl;

    for (; !scan_->is_end(); scan_->next()) {
      //   std::cout << "start3" << std::endl;

      rid_ = scan_->rid();
      now_record_ = fh_->get_record(rid_, context_);
      if (!compareConds(now_record_.get(), cols_, conds_)) {
        continue;
      } else {
        // std::cout << "start4" << std::endl;
        return;
      }
    }
    has_done = true;
  }

  void nextTuple() override {
    if (scan_->is_end()) {
      has_done = true;
      //   std::cout << "next1" << std::endl;

      return;
    }
    scan_->next();
    // std::cout << "next2" << std::endl;

    for (; !scan_->is_end(); scan_->next()) {
      rid_ = scan_->rid();
      now_record_ = fh_->get_record(rid_, context_);
      if (!compareConds(now_record_.get(), cols_, conds_)) {
        continue;
      } else {
        // std::cout << "next3" << std::endl;

        return;
      }
    }

    // std::cout << "next1" << std::endl;

    // std::cout << "endend" << std::endl;

    has_done = true;
  }

  bool is_end() const override { return ((scan_->is_end()) || (has_done)); }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "SeqScanExecutor"; };

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return rid_; }
};