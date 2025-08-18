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
#include "system/sm.h"

class AntiJoinExecutor : public AbstractExecutor {
 private:
  std::unique_ptr<AbstractExecutor> left_;   // 左儿子节点（需要join的表）
  std::unique_ptr<AbstractExecutor> right_;  // 右儿子节点（需要join的表）
  size_t len_;                               // join后获得的每条记录的长度
  std::vector<ColMeta> cols_;                // join后获得的记录的字段
  std::vector<ColMeta> return_cols_;
  std::vector<Condition> fed_conds_;  // join条件

  std::unique_ptr<RmRecord> now_record_;
  bool isend;

  std::unique_ptr<RmRecord> rd1_;

  bool is_error_;

 public:
  AntiJoinExecutor(std::unique_ptr<AbstractExecutor> left,
                   std::unique_ptr<AbstractExecutor> right,
                   std::vector<Condition> conds) {
    left_ = std::move(left);
    right_ = std::move(right);
    len_ = left_->tupleLen();
    cols_ = left_->cols();
    for (auto one : cols_) {
      return_cols_.push_back(one);
    }
    auto right_cols = right_->cols();
    for (auto &col : right_cols) {
      col.offset += left_->tupleLen();
    }

    isend = false;
    fed_conds_ = std::move(conds);

    std::unordered_map<std::string, int> fl;
    for (auto col : return_cols_) {
      fl.insert({col.tab_name, 1});
    }

    for (auto col : right_cols) {
      if (fl.count(col.tab_name)) {
        throw InternalError("anti_join_executor error");
      }
    }
    cols_.insert(cols_.end(), right_cols.begin(), right_cols.end());
  }

  void beginTuple() override {
    left_->beginTuple();
    right_->beginTuple();
    if (left_->is_end()) {
      isend = true;
      return;
    }
    rd1_ = left_->Next();
    // while (true) {
    while (!left_->is_end()) {
      bool flag_anti = true;
      for (; !right_->is_end(); right_->nextTuple()) {
        auto rd2 = right_->Next();
        if (EC::compareConds2(rd1_, rd2, cols_, fed_conds_)) {
          flag_anti = false;
          break;
        }
      }

      if (flag_anti) {
        now_record_ = std::make_unique<RmRecord>(len_);
        if (rd1_->size) {
          memcpy(now_record_->data, rd1_->data, rd1_->size);
        }
        return;
      } else {
        now_record_ = nullptr;
      }

      left_->nextTuple();
      if (left_->is_end()) {
        break;
      }
      rd1_ = left_->Next();
      right_->beginTuple();
    }

    isend = true;
    return;
  }

  void nextTuple() override {
    if (left_->is_end()) {
      isend = true;
      return;
    }

    // right_->nextTuple();
    left_->nextTuple();
    if (left_->is_end()) {
      isend = true;
      return;
    }
    rd1_ = left_->Next();
    right_->beginTuple();

    // while (true) {
    while (!left_->is_end()) {
      bool flag_anti = true;
      for (; !right_->is_end(); right_->nextTuple()) {
        auto rd2 = right_->Next();
        if (EC::compareConds2(rd1_, rd2, cols_, fed_conds_)) {
          flag_anti = false;
          break;
        }
      }

      if (flag_anti) {
        now_record_ = std::make_unique<RmRecord>(len_);
        if (rd1_->size) {
          memcpy(now_record_->data, rd1_->data, rd1_->size);
        }
        return;

      } else {
        now_record_ = nullptr;
      }

      left_->nextTuple();
      if (left_->is_end()) {
        break;
      }
      rd1_ = left_->Next();
      right_->beginTuple();
    }

    isend = true;
    return;
  }

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return _abstract_rid; }

  bool is_end() const override { return isend; }

  size_t tupleLen() const override { return len_; }

  const std::vector<ColMeta> &cols() const override { return return_cols_; }

  std::string getType() override { return "AntiJoinExecutor"; };

  // bool is_error() override { return is_error_; }
};