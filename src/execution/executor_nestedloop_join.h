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

class NestedLoopJoinExecutor : public AbstractExecutor {
 private:
  std::unique_ptr<AbstractExecutor> left_;   // 左儿子节点（需要join的表）
  std::unique_ptr<AbstractExecutor> right_;  // 右儿子节点（需要join的表）
  size_t len_;                               // join后获得的每条记录的长度
  size_t l_len, r_len;
  std::vector<ColMeta> cols_;  // join后获得的记录的字段

  std::vector<Condition> fed_conds_;  // join条件

  std::unique_ptr<RmRecord> now_record_;
  bool isend;

  std::unique_ptr<RmRecord> rd1_;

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
    std::cout << "nes beginTuple" << std::endl;
    left_->beginTuple();
    right_->beginTuple();
    if (left_->is_end()) {
      isend = true;
      std::cout << "nest begin end left_->is_end" << std::endl;

      return;
    }
    rd1_ = left_->Next();

    while (!left_->is_end()) {
      for (; !right_->is_end(); right_->nextTuple()) {
        auto rd2 = right_->Next();
        if (!EC::compareConds2(rd1_, rd2, cols_, fed_conds_)) {
          continue;
        }
        now_record_->ClearData();
        now_record_ = std::make_unique<RmRecord>(len_);
        if (l_len != rd1_->size) {
          std::cout << "*******error size1" << std::endl;
        }
        if (r_len != rd2->size) {
          std::cout << "*******error size2" << std::endl;
        }
        if (l_len) {
          memcpy(now_record_->data, rd1_->data, l_len);
        }
        if (r_len) {
          memcpy(now_record_->data + l_len, rd2->data, r_len);
        }
        std::cout << "nest begin end" << std::endl;
        return;
      }

      left_->nextTuple();
      if (left_->is_end()) {
        break;
      }
      rd1_ = left_->Next();
      right_->beginTuple();
    }

    isend = true;
    std::cout << "nest begin end" << std::endl;

    return;
  }

  void nextTuple() override {
    std::cout << "nes nextTuple" << std::endl;

    if (NestedLoopJoinExecutor::is_end()) {
      return;
    }

    if (left_->is_end()) {
      isend = true;
      std::cout << "nest next end left_->is_end" << std::endl;

      return;
    }

    if (!right_->is_end()) {
      right_->nextTuple();
    } else {
      left_->nextTuple();
      if (left_->is_end()) {
        isend = true;
        std::cout << "nest next end left_->is_end" << std::endl;

        return;
      }
      rd1_ = left_->Next();
      right_->beginTuple();
    }

    while (!left_->is_end()) {
      for (; !right_->is_end(); right_->nextTuple()) {
        auto rd2 = right_->Next();

        if (!EC::compareConds2(rd1_, rd2, cols_, fed_conds_)) {
          continue;
        }
        now_record_ = std::make_unique<RmRecord>(len_);
        if (l_len != rd1_->size) {
          std::cout << "*******error size1" << std::endl;
        }
        if (r_len != rd2->size) {
          std::cout << "*******error size2" << std::endl;
        }
        if (l_len) {
          memcpy(now_record_->data, rd1_->data, l_len);
        }
        if (r_len) {
          memcpy(now_record_->data + l_len, rd2->data, r_len);
        }

        std::cout << "nest next end" << std::endl;

        return;
      }

      left_->nextTuple();
      if (left_->is_end()) {
        break;
      }
      rd1_ = left_->Next();
      right_->beginTuple();
    }

    isend = true;
    std::cout << "nest next end" << std::endl;

    return;
  }

  std::unique_ptr<RmRecord> Next() override { return std::move(now_record_); }

  Rid &rid() override { return _abstract_rid; }

  bool is_end() const override { return isend; }

  size_t tupleLen() const override { return len_; }

  const std::vector<ColMeta> &cols() const override { return cols_; }

  std::string getType() override { return "NestedLoopJoinExecutor"; };
};