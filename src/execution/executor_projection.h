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

class ProjectionExecutor : public AbstractExecutor {
 private:
  std::unique_ptr<AbstractExecutor> prev_;  // 投影节点的儿子节点
  // const std::vector<ColMeta> &prev_cols_;
  std::vector<ColMeta> cols_;  // 需要投影的字段
  size_t len_;                 // 字段总长度
  std::vector<size_t> sel_idxs_;  // 每个投影的字段在原先表所有字段的索引
  bool is_error_;

  bool is_agg_ = false;

 public:
  ProjectionExecutor(std::unique_ptr<AbstractExecutor> prev,
                     const std::vector<TabCol> &sel_cols) {
    prev_ = std::move(prev);
    if (prev_->getType() == "AggregateExecutor") {
      is_agg_ = true;
      return;
    }
    size_t curr_offset = 0;
    auto &prev_cols = prev_->cols();

    for (auto &sel_col : sel_cols) {
      auto pos = get_col(prev_cols, sel_col);
      sel_idxs_.push_back(pos - prev_cols.begin());
      auto col = *pos;
      col.offset = curr_offset;
      curr_offset += col.len;
      cols_.push_back(col);
    }
    // std::cout << 111 << std::endl;

    len_ = curr_offset;

    is_error_ = false;

    // TODO check is_error
  }

  void beginTuple() override {
    is_agg_ = false;
    if (prev_->getType() == "AggregateExecutor") {
      is_agg_ = true;
    }
    prev_->beginTuple();
    // std::cout << "prev_begin" << std::endl;
  }

  void nextTuple() override {
    prev_->nextTuple();
    // std::cout << "prev_next" << std::endl;
  }

  std::unique_ptr<RmRecord> Next() override {
    if (is_agg_) {
      return std::move(prev_->Next());
    }
    if (prev_->is_end()) {
      return nullptr;
    }
    auto prev_record = prev_->Next();
    // std::cout << 111 << std::endl;
    if (prev_record == nullptr) {
      return nullptr;
    }

    auto proj_record = std::make_unique<RmRecord>(len_);
    // std::cout << "make proj_rec start" << std::endl;
    for (size_t i = 0; i < sel_idxs_.size(); i++) {
      const auto &prev_col = prev_->cols()[sel_idxs_[i]];
      const auto &proj_col = cols_[i];

      memcpy(proj_record->data + proj_col.offset,
             prev_record->data + prev_col.offset, prev_col.len);
    }
    // std::cout << 222 << std::endl;
    // std::cout << "make proj_rec ok" << std::endl;

    return std::move(proj_record);
  }
  const std::vector<ColMeta> &cols() const override {
    if (is_agg_) {
      return prev_->cols();
    }
    return cols_;
  }

  Rid &rid() override { return prev_->rid(); }

  bool is_end() const override { return prev_->is_end(); }

  std::string getType() override { return "ProjectionExecutor"; };

  size_t tupleLen() const override { return len_; }

  std::string dfs() override { return prev_->getType(); }

  bool is_error() override { return is_error_; }
};