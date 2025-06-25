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
  std::vector<ColMeta> cols_;               // 需要投影的字段
  size_t len_;                              // 字段总长度
  std::vector<size_t> sel_idxs_;

 public:
  ProjectionExecutor(std::unique_ptr<AbstractExecutor> prev,
                     const std::vector<TabCol> &sel_cols) {
    prev_ = std::move(prev);

    size_t curr_offset = 0;
    // std::cout << 111 << std::endl;
    auto &prev_cols = prev_->cols();
    // std::cout << 111 << std::endl;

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
  }

  void beginTuple() override {}

  void nextTuple() override {}

  std::unique_ptr<RmRecord> Next() override {
    auto input_record = prev_->Next();
    if (!input_record) {
      return nullptr;
    }
    auto output_record = std::make_unique<RmRecord>(len_);
    for (size_t i = 0; i < sel_idxs_.size(); i++) {
      const auto &in_col = prev_->cols()[sel_idxs_[i]];
      const auto &out_col = cols_[i];

      memcpy(output_record->data + out_col.offset,
             input_record->data + in_col.offset, in_col.len);
    }

    return output_record;
    return nullptr;
  }
  const std::vector<ColMeta> &cols() const override { return cols_; }
  Rid &rid() override { return prev_->rid(); }
};