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
#include "executor_cond_help.h"
#include "index/ix.h"
#include "scan_filter.h"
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
  ScanFilter filter_;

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
    filter_ = ScanFilter(conds_, cols_);

    has_done = false;
    now_record_ = nullptr;
    // // S 锁
    // if (context_ != nullptr) {
    //   context_->lock_mgr_->lock_shared_on_table(context_->txn_,
    //   fh_->GetFd());
    // }
  }

  void beginTuple() override {
    has_done = false;
    scan_ = std::make_unique<RmScan>(fh_);
    if (scan_->is_end()) {
      has_done = true;
      return;
    }
    has_done = false;
    rid_ = scan_->rid();
    for (; !scan_->is_end(); scan_->next()) {
      //   std::cout << "start3" << std::endl;

      rid_ = scan_->rid();

      // if (context_ && context_->tx_manager_) {
      //   context_->tx_manager_->get_lock_manager()->lock_shared_on_record(
      //       context_, tab_name_, rid_);
      // }

      now_record_ = fh_->get_record(rid_, context_);

      // if (context_ && context_->tx_manager_) {
      //   context_->tx_manager_->get_lock_manager()->unlock(context_,
      //   tab_name_,
      //                                                     rid_);
      // }

      if (context_ != nullptr && context_->tx_manager_ != nullptr) {
        if (now_record_ == nullptr) {
          continue;
        }
        auto record2 = context_->tx_manager_->MVCCGetOKRecord(
            context_, tab_name_, rid_, *now_record_);
        now_record_ = std::move(record2);

        if (now_record_ == nullptr) {
          continue;
        }
        if (filter_.match(now_record_)) {
          // context_->lock_mgr_->lock_shared_on_record(context_, tab_name_,
          // rid_);
          // std::cout << "MMVC ok record\n";
          return;
        }
        continue;
      }
      // auto record2 = context_->tx_manager_->MVCCGetOKRecord(context_,
      // tab_name_, rid_, *now_record_); if
      // (!EC::compareConds(now_record_.get(), cols_, conds_)) { continue; }
      // else { return;
      // }
      if (filter_.match(now_record_)) {
        // context_->lock_mgr_->lock_shared_on_record(context_, tab_name_,
        // rid_);
        return;
      }
    }
    has_done = true;
  }

  void nextTuple() override {
    if (has_done) {
      return;
    }
    if (scan_->is_end()) {
      has_done = true;
      //   std::cout << "next1" << std::endl;

      return;
    }
    scan_->next();

    for (; !scan_->is_end(); scan_->next()) {
      rid_ = scan_->rid();
      now_record_ = fh_->get_record(rid_, context_);
      if (context_ != nullptr && context_->tx_manager_ != nullptr) {
        if (now_record_ == nullptr) {
          continue;
        }
        auto record2 = context_->tx_manager_->MVCCGetOKRecord(
            context_, tab_name_, rid_, *now_record_);
        now_record_ = std::move(record2);
        if (now_record_ == nullptr) {
          continue;
        }
        if (filter_.match(now_record_)) {
          // context_->lock_mgr_->lock_shared_on_record(context_, tab_name_,
          // rid_);
          // std::cout << "MMVC ok record\n";
          return;
        }
        continue;
      }
      if (filter_.match(now_record_)) {
        // context_->lock_mgr_->lock_shared_on_record(context_, tab_name_,
        // rid_);
        return;
      }
    }

    // std::cout << "next1" << std::endl;

    // std::cout << "endend" << std::endl;

    has_done = true;
  }

  bool is_end() const override {
    // return true;
    return ((scan_->is_end()) || (has_done));
  }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "SeqScanExecutor"; };

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return rid_; }

  size_t tupleLen() const override { return len_; };
};