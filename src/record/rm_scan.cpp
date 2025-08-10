/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan
PSL v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY
KIND, EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE. See the
Mulan PSL v2 for more details. */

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
  if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
    is_end_ = true;
  }
  RmScan::next();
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
  // std::cout << "RmScan: fd: rid: " << file_handle_->fd_ << " " <<
  // rid_.page_no
  // << " " << rid_.slot_no << std::endl;
  int pos = -1;
  int mmax_n = file_handle_->file_hdr_.num_records_per_page;
  while (pos == -1) {
    // if (is_end()) break;

    pos = Bitmap::next_bit(1, page_handle.bitmap, mmax_n, rid_.slot_no);

    if (pos >= mmax_n) {
      rid_.page_no++;
      rid_.slot_no = -1;
      if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
        is_end_ = true;
        file_handle_->buffer_pool_manager_->unpin_page(
            page_handle.page->get_page_id(), false);
        return;
      }
      file_handle_->buffer_pool_manager_->unpin_page(
          page_handle.page->get_page_id(), false);
      page_handle = file_handle_->fetch_page_handle(rid_.page_no);
      pos = -1;
      continue;
    }
    rid_.slot_no = pos;
    // 8.9
    // 我焯啊!!!!!!原来是因为这里没有unpin导致的啊!!!!!!!!!
    file_handle_->buffer_pool_manager_->unpin_page(
        page_handle.page->get_page_id(), false);
    return;
  }
}

/**
 * @brief ​ 判断是否到达文件末尾
 */
bool RmScan::is_end() const {
  // Todo: 修改返回值
  return is_end_;
  if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
    return true;
  }
  return false;
}

/**
 * @brief RmScan内部存放的rid
 */
Rid RmScan::rid() const { return rid_; }
