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
#include "record/rm_scan.h"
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
  std::unique_ptr<RmScan> scan_;  // table_iterator（持具体类型以便 current()）

  SmManager *sm_manager_;

  std::unique_ptr<RmRecord> now_record_;

  bool has_done{false};
  ScanFilter filter_;

  /** 从 pinned page 的 view 物化一条 owned record */
  static std::unique_ptr<RmRecord> materialize(RecordView view) {
    if (!view.valid()) {
      return nullptr;
    }
    return std::make_unique<RmRecord>(view.size, view.data);
  }

  /**
   * 在当前 scan 位置尝试产出一行：
   * 如果无事务，页内 view 过滤，命中再物化
   * 如果有事务，先查版本链；无链则 view 过滤后物化；有链才物化后走 MVCC 回溯
   * 返回 true 表示已停在匹配行。
   */
  bool try_current_slot() {
    rid_ = scan_->rid();
    RecordView view = scan_->current();
    if (!view.valid()) {
      return false;
    }

    if (context_ != nullptr && context_->tx_manager_ != nullptr) {
      auto version_link =
          context_->tx_manager_->GetVersionLink(tab_name_, rid_);
      if (!version_link.has_value()) {
        // 无版本链：页上数据即可见，过滤后再拷贝
        if (!filter_.match_data(view.data)) {
          return false;
        }
        now_record_ = materialize(view);
        return now_record_ != nullptr;
      }
      // 有版本链则要必须物化后沿 undo 回溯
      now_record_ = materialize(view);
      now_record_ = context_->tx_manager_->MVCCGetOKRecord(
          context_, tab_name_, rid_, std::move(now_record_));
      if (now_record_ == nullptr) {
        return false;
      }
      return filter_.match(now_record_);
    }

    if (!filter_.match_data(view.data)) {
      return false;
    }
    now_record_ = materialize(view);
    return now_record_ != nullptr;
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
    filter_ = ScanFilter(conds_, cols_);

    has_done = false;
    now_record_ = nullptr;
  }

  void beginTuple() override {
    has_done = false;
    now_record_ = nullptr;
    scan_ = std::make_unique<RmScan>(fh_);
    if (scan_->is_end()) {
      has_done = true;
      return;
    }
    for (; !scan_->is_end(); scan_->next()) {
      if (try_current_slot()) {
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
      return;
    }
    scan_->next();
    now_record_ = nullptr;

    for (; !scan_->is_end(); scan_->next()) {
      if (try_current_slot()) {
        return;
      }
    }

    has_done = true;
  }

  bool is_end() const override {
    return ((scan_ == nullptr) || (scan_->is_end()) || (has_done));
  }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "SeqScanExecutor"; };

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return rid_; }

  size_t tupleLen() const override { return len_; };
};
