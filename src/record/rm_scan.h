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

#include "rm_defs.h"
#include "rm_file_handle.h"

class RmFileHandle;

/** 不拥有数据：指向 RmScan 当前 pinned page 上的 slot。 */
struct RecordView {
  char *data = nullptr;
  int size = 0;
  bool valid() const { return data != nullptr && size > 0; }
};

class RmScan : public RecScan {
  const RmFileHandle *file_handle_;
  RmPageHandle cur_page_handle_;
  Rid rid_;
  auto find_next() const -> bool;

 public:
  bool is_end_{false};
  RmScan(const RmFileHandle *file_handle);

  void next() override;

  bool is_end() const override;

  Rid rid() const override;

  /** 当前 slot 的零拷贝视图；仅在 !is_end() 且页仍被 pin 时有效。 */
  RecordView current() const;
};
