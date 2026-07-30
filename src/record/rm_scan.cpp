/**
 *
 * 之前的rm_scan写的太烂，有些地方没有unpin，导致出现了非常诡异的段错误。
 * 并且发现我这种写法，会导致出现频繁的pin和unpin，性能下降很严重。
 * 所以直接copy了Kosthi的。
 */

// /* Copyright (c) 2023 Renmin University of China
// RMDB is licensed under Mulan PSL v2.
// You can use this software according to the terms and conditions of the Mulan
// PSL v2. You may obtain a copy of Mulan PSL v2 at:
//         http://license.coscl.org.cn/MulanPSL2
// THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY
// KIND, EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
// NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE. See the
// Mulan PSL v2 for more details. */
//
// #include "rm_scan.h"
//
// #include "rm_file_handle.h"
//
// /**
//  * @brief 初始化file_handle和rid
//  * @param file_handle
//  */
// RmScan::RmScan(const RmFileHandle *file_handle) : file_handle_(file_handle) {
//   // Todo:
//   // 初始化file_handle和rid（指向第一个存放了记录的位置）
//   rid_.page_no = 1;
//   rid_.slot_no = -1;
//   if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
//     is_end_ = true;
//   }
//   RmScan::next();
// }
//
// /**
//  * @brief 找到文件中下一个存放了记录的位置
//  */
// void RmScan::next() {
//   // Todo:
//   // 找到文件中下一个存放了记录的非空闲位置，用rid_来指向这个位置
//   if (is_end()) return;
//
//   auto page_handle = file_handle_->fetch_page_handle(rid_.page_no);
//   if (page_handle.page == nullptr) {
//     return;
//   }
//   // std::cout << "RmScan: fd: rid: " << file_handle_->fd_ << " " <<
//   // rid_.page_no
//   // << " " << rid_.slot_no << std::endl;
//   int pos = -1;
//   int mmax_n = file_handle_->file_hdr_.num_records_per_page;
//   while (pos == -1) {
//     // if (is_end()) break;
//
//     pos = Bitmap::next_bit(1, page_handle.bitmap, mmax_n, rid_.slot_no);
//
//     if (pos >= mmax_n) {
//       rid_.page_no++;
//       rid_.slot_no = -1;
//       if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
//         is_end_ = true;
//         file_handle_->buffer_pool_manager_->unpin_page(
//             page_handle.page->get_page_id(), false);
//         return;
//       }
//       file_handle_->buffer_pool_manager_->unpin_page(
//           page_handle.page->get_page_id(), false);
//       page_handle = file_handle_->fetch_page_handle(rid_.page_no);
//       pos = -1;
//       continue;
//     }
//     rid_.slot_no = pos;
//     // 8.9
//     // 我焯啊!!!!!!原来是因为这里没有unpin导致的啊!!!!!!!!!
//     file_handle_->buffer_pool_manager_->unpin_page(
//         page_handle.page->get_page_id(), false);
//     return;
//   }
// }
//
// /**
//  * @brief ​ 判断是否到达文件末尾
//  */
// bool RmScan::is_end() const {
//   // Todo: 修改返回值
//   if (rid_.page_no >= file_handle_->file_hdr_.num_pages) {
//     return true;
//   }
//   if (is_end_) {
//     return true;
//   }
//   return false;
// }
//
// /**
//  * @brief RmScan内部存放的rid
//  */
// Rid RmScan::rid() const { return rid_; }

#include "rm_scan.h"

#include "rm_file_handle.h"

/**
 * @brief 初始化file_handle和rid
 * @param file_handle
 */
RmScan::RmScan(const RmFileHandle *file_handle)
    : file_handle_(file_handle), cur_page_handle_() {
  // Todo:
  // 初始化file_handle和rid（指向第一个存放了记录的位置）
  rid_ = {RM_FIRST_RECORD_PAGE,
          -1};  // 这里的slot_no为-1，这样next之后会找到第0个位置。防止漏掉
  if (rid_.page_no < file_handle_->file_hdr_.num_pages) {
    cur_page_handle_ = file_handle_->fetch_page_handle(rid_.page_no);
    // 这里设置-1，Bit::next_bit即是0，直接设置为0，会少判断0
    next();
    return;
  }
  // 如果初始化之后就不满足的话，就设置特殊值。
  rid_.page_no = RM_NO_PAGE;
}

/**
 * @brief 找到文件中下一个存放了记录的位置
 */
void RmScan::next() {
  // Todo:
  // 找到文件中下一个存放了记录的非空闲位置，用rid_来指向这个位置
  do {
    // 把Bitmap中下一个位置是1的槽位找到，赋值给rid
    rid_.slot_no = Bitmap::next_bit(
        true, cur_page_handle_.bitmap,
        file_handle_->file_hdr_.num_records_per_page, rid_.slot_no);

    // 如果rid是合法的，那么就直接return。
    // 这里不需要unpin，否则我们还需要pin（file_handle)，这样一直pin和unpin性能开销大。
    // 所以此时先不unpin，等到这个page结束了再unpin。
    if (rid_.slot_no < file_handle_->file_hdr_.num_records_per_page) {
      return;
    }
    // 一定要 unpin，否则多次 scan 以后所有页面都会无法替换！
    file_handle_->buffer_pool_manager_->unpin_page(
        cur_page_handle_.page->get_page_id(), false);
    if (++rid_.page_no >= file_handle_->file_hdr_.num_pages) {
      break;
    }

    cur_page_handle_ =
        file_handle_->fetch_page_handle(rid_.page_no);  // 得到下一个page
    rid_.slot_no = -1;
  } while (true);

  // while (rid_.page_no < file_handle_->file_hdr_.num_pages) {
  //     rid_.slot_no = Bitmap::next_bit(true, rm_page_handle.bitmap,
  //     file_handle_->file_hdr_.num_records_per_page,
  //                                     rid().slot_no);
  //     if (rid_.slot_no < file_handle_->file_hdr_.num_records_per_page) {
  //         return;
  //     }
  //     // 一定要 unpin，否则多次 scan 以后所有页面都会无法替换！
  //     file_handle_->buffer_pool_manager_->unpin_page(cur_page_handle_.page->get_page_id(),
  //     false);
  //     ++rid_.page_no;
  //     rid_.slot_no = -1;
  // }
  rid_.page_no = RM_NO_PAGE;
}

/**
 * @brief 判断是否到达文件末尾
 */
bool RmScan::is_end() const {
  // Todo: 修改返回值
  return rid_.page_no == RM_NO_PAGE;
}

/**
 * @brief RmScan内部存放的rid
 */
Rid RmScan::rid() const { return rid_; }

RecordView RmScan::current() const {
  if (is_end() || cur_page_handle_.page == nullptr) {
    return {};
  }
  return RecordView{cur_page_handle_.get_slot(rid_.slot_no),
                    file_handle_->file_hdr_.record_size};
}
