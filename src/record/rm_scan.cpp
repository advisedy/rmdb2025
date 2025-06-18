/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "rm_scan.h"

#include "rm_file_handle.h"

/**
 * @brief 初始化file_handle和rid
 * @param file_handle
 */
RmScan::RmScan(const RmFileHandle *file_handle) : file_handle_(file_handle) {
  // Todo:
  // 初始化file_handle和rid（指向第一个存放了记录的位置）
  rid_.page_no = 1;
  rid_.slot_no = -1;
  next();
}

/**
 * @brief 找到文件中下一个存放了记录的位置
 */
void RmScan::next() {
  // Todo:
  // 找到文件中下一个存放了记录的非空闲位置，用rid_来指向这个位置
  if (is_end()) return;

  auto page_handle = file_handle_->fetch_page_handle(rid_.page_no);
  if (page_handle.page == nullptr) {
    return;
  }
  int pos = -1;
  int mmax_n = file_handle_->file_hdr_.num_records_per_page;
  while (pos == -1) {
    // if (is_end()) break;

    pos = Bitmap::next_bit(1, page_handle.bitmap, mmax_n, rid_.slot_no);

    if (pos == mmax_n) {
      rid_.page_no++;
      rid_.slot_no = -1;
      if (rid_.page_no >= file_handle_->file_hdr_.num_pages) break;
      page_handle = file_handle_->fetch_page_handle(rid_.page_no);
      pos = -1;
      continue;
    }
    rid_.slot_no = pos;
    break;
  }
}

/**
 * @brief ​ 判断是否到达文件末尾
 */
bool RmScan::is_end() const {
  // Todo: 修改返回值
  if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
    return true;
  }
  //   if (rid_.slot_no == -1) return true;
  return false;
  //   if (find_next()) return false;
  //   return true;
  //   if (rid_.page_no == -1) {
  //     return true;
  //   }

  //   if (rid_.page_no != file_handle_->file_hdr_.num_pages) {
  //     return false;
  //   }
  //   auto page_handle = file_handle_->fetch_page_handle(rid_.page_no);
  //   int mmax_n = file_handle_->file_hdr_.bitmap_size;
  //   auto pos = Bitmap::next_bit(1, page_handle.bitmap, mmax_n, rid_.slot_no);
  //   if (pos == mmax_n) return true;
  //   return false;
}

/**
 * @brief RmScan内部存放的rid
 */
Rid RmScan::rid() const { return rid_; }

auto RmScan::find_next() const -> bool {
  if ((rid_.page_no == -1)) {
    return false;
  }
  auto page_handle = file_handle_->fetch_page_handle(rid_.page_no);

  int pos = -1;
  int mmax_n = file_handle_->file_hdr_.bitmap_size;
  auto tem_rid{rid_};
  while (pos == -1) {
    pos = Bitmap::next_bit(1, page_handle.bitmap, mmax_n, tem_rid.slot_no);

    if (pos == mmax_n) {
      tem_rid.page_no = page_handle.page_hdr->next_free_page_no;
      tem_rid.slot_no = -1;
      if (tem_rid.page_no == -1) {
        return false;
      }
      page_handle = file_handle_->fetch_page_handle(tem_rid.page_no);
      pos = -1;
      continue;
    }
    tem_rid.slot_no = pos;
    return true;
  }
  return false;
}