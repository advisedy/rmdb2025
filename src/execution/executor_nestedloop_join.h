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
#include <cstddef>
#include <vector>

#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "executor_cond_help.h"
#include "index/ix.h"
#include "system/sm.h"


class NestedLoopJoinExecutor : public AbstractExecutor {
 private:
  std::unique_ptr<AbstractExecutor> left_;   // 左儿子节点（需要join的表）
  std::unique_ptr<AbstractExecutor> right_;  // 右儿子节点（需要join的表）
  size_t len_;  // join后获得的每条记录的长度
  size_t l_len, r_len;
  std::vector<ColMeta> cols_;  // join后获得的记录的字段

  std::vector<Condition> fed_conds_;  // join条件

  std::unique_ptr<RmRecord> now_record_{nullptr};
  bool isend;

  std::unique_ptr<RmRecord> rd1_{nullptr};

  // 物化后的右表
  std::vector<std::unique_ptr<RmRecord>> right_rows_;
  size_t right_idx_{0};

  void materialize_right() {
    right_rows_.clear();
    right_->beginTuple();
    for (; !right_->is_end(); right_->nextTuple()) {
      auto rd = right_->Next();
      if (rd != nullptr) {
        right_rows_.push_back(std::move(rd));
      }
    }
    right_idx_ = 0;
  }

  /** 拼接左右元组；right 来自物化缓存，不转移所有权 */
  void emit_join(const RmRecord *left_rec, const RmRecord *right_rec) {
    now_record_ = std::make_unique<RmRecord>(len_);
    if (l_len && left_rec != nullptr) {
      memcpy(now_record_->data, left_rec->data, l_len);
    }
    if (r_len && right_rec != nullptr) {
      memcpy(now_record_->data + l_len, right_rec->data, r_len);
    }
  }

  /**
   * 从当前 left 与 right_idx_ 起找下一对匹配。
   * 返回 true 表示已产出 now_record_。
   */
  bool find_next_match() {
    while (!left_->is_end()) {
      if (rd1_ == nullptr) {
        rd1_ = left_->Next();
        right_idx_ = 0;
        if (rd1_ == nullptr) {
          left_->nextTuple();
          continue;
        }
      }

      for (; right_idx_ < right_rows_.size(); ++right_idx_) {
        const auto &rd2 = right_rows_[right_idx_];
        if (!EC::compareConds2(rd1_, rd2, cols_, fed_conds_)) {
          continue;
        }
        emit_join(rd1_.get(), rd2.get());
        ++right_idx_;  // 下次从下一右元组继续
        return true;
      }

      // 当前左元组扫完所有右元组，换下一个左
      left_->nextTuple();
      rd1_ = nullptr;
      right_idx_ = 0;
    }
    return false;
  }

 public:
  NestedLoopJoinExecutor(std::unique_ptr<AbstractExecutor> left,
                         std::unique_ptr<AbstractExecutor> right,
                         std::vector<Condition> conds) {
    left_ = std::move(left);
    right_ = std::move(right);
    l_len = left_->tupleLen();
    r_len = right_->tupleLen();
    len_ = left_->tupleLen() + right_->tupleLen();
    cols_ = left_->cols();
    auto right_cols = right_->cols();
    for (auto &col : right_cols) {
      col.offset += left_->tupleLen();
    }

    cols_.insert(cols_.end(), right_cols.begin(), right_cols.end());
    isend = false;
    fed_conds_ = std::move(conds);
  }

  void beginTuple() override {
    isend = false;
    now_record_ = nullptr;
    rd1_ = nullptr;
    right_idx_ = 0;

    // 右表只扫一遍
    materialize_right();

    left_->beginTuple();
    if (left_->is_end() || right_rows_.empty()) {
      isend = true;
      return;
    }

    if (!find_next_match()) {
      isend = true;
    }
  }

  void nextTuple() override {
    if (is_end()) {
      return;
    }

    if (!find_next_match()) {
      isend = true;
      now_record_ = nullptr;
    }
  }

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return _abstract_rid; }

  bool is_end() const override { return isend; }

  size_t tupleLen() const override { return len_; }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "NestedLoopJoinExecutor"; };
};
