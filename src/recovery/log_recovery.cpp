/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "log_recovery.h"

#include <cstring>
#include <iostream>

#include "record/rm_file_handle.h"

void RecoveryManager::ensure_page_exists(RmFileHandle *fh, int page_no) {
  // log里的rid可能指向一个还没在文件里建出来的page（页只在内存里待过就崩了）
  while (fh->file_hdr_.num_pages <= page_no) {
    auto page_handle = fh->create_new_page_handle();
    buffer_pool_manager_->unpin_page(page_handle.page->get_page_id(), true);
  }
}

bool RecoveryManager::page_needs_redo(RmFileHandle *fh, int page_no,
                                      lsn_t lsn) {
  auto page_handle = fh->fetch_page_handle(page_no);
  bool needs_redo = page_handle.page->get_page_lsn() < lsn;
  buffer_pool_manager_->unpin_page(page_handle.page->get_page_id(), false);
  return needs_redo;
}

/**
 * @description: analyze阶段，需要获得脏页表（DPT）和未完成的事务列表（ATT）
 * 这里简化一下：不搞完整DPT了，主要是扫一遍log
 * 1. 还在跑、没commit/abort的事务放进undo_map_
 * 2. insert/delete/update放进redo_list_
 */
void RecoveryManager::analyze() {
  undo_map_.clear();
  redo_list_.clear();
  lsn_offset_.clear();
  lsn_len_.clear();
  recovery_needed_ = false;

  int file_size = disk_manager_->get_file_size(LOG_FILE_NAME);
  if (file_size <= 0) {
    std::cout << "[recovery] empty or missing log, skip analyze\n";
    return;
  }

  // 静态检查点：从上次 checkpoint 记录的 log 文件 offset 开始扫
  int file_offset = 0;
  if (disk_manager_->is_file(CHECK_POINT_NAME)) {
    int cp_fd = disk_manager_->open_file(CHECK_POINT_NAME);
    int last_cp = 0;
    disk_manager_->read_last_check_point(cp_fd,
                                         reinterpret_cast<char *>(&last_cp));
    disk_manager_->close_file(cp_fd);
    if (last_cp > 0 && last_cp <= file_size) {
      file_offset = last_cp;
    }
    std::cout << "[recovery] analyze from checkpoint offset=" << file_offset
              << " log_size=" << file_size << "\n";
  }
  recovery_needed_ = file_offset < file_size;

  char *buffer_log = new char[LOG_BUFFER_SIZE];

  while (file_offset < file_size) {
    memset(buffer_log, 0, LOG_BUFFER_SIZE);
    int read_bytes =
        disk_manager_->read_log(buffer_log, LOG_BUFFER_SIZE, file_offset);
    if (read_bytes <= 0) {
      break;
    }

    int buffer_offset = 0;
    bool progressed = false;

    while (buffer_offset + LOG_HEADER_SIZE <= read_bytes) {
      uint32_t log_tot_len = *reinterpret_cast<uint32_t *>(
          buffer_log + buffer_offset + OFFSET_LOG_TOT_LEN);
      if (log_tot_len < (uint32_t)LOG_HEADER_SIZE ||
          buffer_offset + (int)log_tot_len > read_bytes) {
        break;
      }

      LogType log_type = *reinterpret_cast<LogType *>(
          buffer_log + buffer_offset + OFFSET_LOG_TYPE);
      lsn_t lsn = *reinterpret_cast<lsn_t *>(buffer_log + buffer_offset +
                                             OFFSET_LSN);
      txn_id_t tid = *reinterpret_cast<txn_id_t *>(buffer_log + buffer_offset +
                                                   OFFSET_LOG_TID);

      // 记一下这条log在文件里的位置，后面redo/undo要重新读
      lsn_offset_[lsn] = file_offset;
      lsn_len_[lsn] = (int)log_tot_len;

      switch (log_type) {
        case LogType::begin: {
          // 新事务，先算它是loser，后面遇到commit/abort再erase
          undo_map_[tid].push_back(lsn);
          break;
        }
        case LogType::commit:
        case LogType::ABORT: {
          // 事务结束了，不用undo了
          undo_map_.erase(tid);
          break;
        }
        case LogType::INSERT:
        case LogType::DELETE:
        case LogType::UPDATE: {
          undo_map_[tid].push_back(lsn);
          redo_list_.push_back(lsn);
          break;
        }
        default:
          break;
      }

      buffer_offset += (int)log_tot_len;
      file_offset += (int)log_tot_len;
      progressed = true;
    }

    // 文件末尾可能有半截log，解析不动就停
    if (!progressed) {
      break;
    }
    if (read_bytes < LOG_BUFFER_SIZE) {
      break;
    }
  }

  delete[] buffer_log;
  std::cout << "[recovery] analyze done: redo=" << redo_list_.size()
            << " loser_txns=" << undo_map_.size() << "\n";
}

/**
 * @description: 重做所有未落盘的操作
 */
void RecoveryManager::redo() {
  for (lsn_t redo_lsn : redo_list_) {
    int log_len = lsn_len_[redo_lsn];
    int log_off = lsn_offset_[redo_lsn];
    char *buffer = new char[log_len];
    memset(buffer, 0, log_len);
    disk_manager_->read_log(buffer, log_len, log_off);
    LogType log_type = *reinterpret_cast<LogType *>(buffer);

    switch (log_type) {
      case LogType::INSERT: {
        InsertLogRecord insert_log;
        insert_log.deserialize(buffer);
        std::string tab_name(insert_log.table_name_,
                             insert_log.table_name_size_);
        auto it = sm_manager_->fhs_.find(tab_name);
        if (it == sm_manager_->fhs_.end()) {
          break;
        }
        auto *fh = it->second.get();
        ensure_page_exists(fh, insert_log.rid_.page_no);
        if (page_needs_redo(fh, insert_log.rid_.page_no, redo_lsn)) {
          if (!fh->is_record(insert_log.rid_)) {
            fh->insert_record(insert_log.rid_, insert_log.insert_value_.data);
          }
          fh->set_page_lsn(insert_log.rid_.page_no, redo_lsn);
        }
        break;
      }
      case LogType::DELETE: {
        DeleteLogRecord delete_log;
        delete_log.deserialize(buffer);
        std::string tab_name(delete_log.table_name_,
                             delete_log.table_name_size_);
        auto it = sm_manager_->fhs_.find(tab_name);
        if (it == sm_manager_->fhs_.end()) {
          break;
        }
        auto *fh = it->second.get();
        if (fh->file_hdr_.num_pages > delete_log.rid_.page_no &&
            page_needs_redo(fh, delete_log.rid_.page_no, redo_lsn)) {
          if (fh->is_record(delete_log.rid_)) {
            fh->delete_record(delete_log.rid_, nullptr);
          }
          fh->set_page_lsn(delete_log.rid_.page_no, redo_lsn);
        }
        break;
      }
      case LogType::UPDATE: {
        UpdateLogRecord update_log;
        update_log.deserialize(buffer);
        std::string tab_name(update_log.table_name_,
                             update_log.table_name_size_);
        auto it = sm_manager_->fhs_.find(tab_name);
        if (it == sm_manager_->fhs_.end()) {
          break;
        }
        auto *fh = it->second.get();
        ensure_page_exists(fh, update_log.rid_.page_no);
        if (page_needs_redo(fh, update_log.rid_.page_no, redo_lsn)) {
          if (!fh->is_record(update_log.rid_)) {
            fh->insert_record(update_log.rid_, update_log.new_value_.data);
          } else {
            fh->update_record(update_log.rid_, update_log.new_value_.data,
                              nullptr);
          }
          fh->set_page_lsn(update_log.rid_.page_no, redo_lsn);
        }
        break;
      }
      default:
        break;
    }
    delete[] buffer;
  }
  std::cout << "[recovery] redo done\n";
}

/**
 * @description: 回滚未完成的事务
 */
void RecoveryManager::undo() {
  for (auto &[tid, lsn_queue] : undo_map_) {
    (void)tid;
    // 从新到旧undo
    while (!lsn_queue.empty()) {
      lsn_t lsn = lsn_queue.back();
      lsn_queue.pop_back();

      int log_len = lsn_len_[lsn];
      int log_off = lsn_offset_[lsn];
      char *buffer = new char[log_len];
      memset(buffer, 0, log_len);
      disk_manager_->read_log(buffer, log_len, log_off);
      LogType log_type = *reinterpret_cast<LogType *>(buffer);

      switch (log_type) {
        case LogType::begin: {
          break;
        }
        case LogType::INSERT: {
          // 插入的回滚 = 删掉
          InsertLogRecord insert_log;
          insert_log.deserialize(buffer);
          std::string tab_name(insert_log.table_name_,
                               insert_log.table_name_size_);
          auto it = sm_manager_->fhs_.find(tab_name);
          if (it != sm_manager_->fhs_.end()) {
            auto *fh = it->second.get();
            if (fh->file_hdr_.num_pages > insert_log.rid_.page_no) {
              fh->delete_record(insert_log.rid_, nullptr);
            }
          }
          break;
        }
        case LogType::DELETE: {
          // 删除的回滚 = 插回去
          DeleteLogRecord delete_log;
          delete_log.deserialize(buffer);
          std::string tab_name(delete_log.table_name_,
                               delete_log.table_name_size_);
          auto it = sm_manager_->fhs_.find(tab_name);
          if (it != sm_manager_->fhs_.end()) {
            auto *fh = it->second.get();
            ensure_page_exists(fh, delete_log.rid_.page_no);
            if (!fh->is_record(delete_log.rid_)) {
              fh->insert_record(delete_log.rid_, delete_log.delete_value_.data);
            }
          }
          break;
        }
        case LogType::UPDATE: {
          // update回滚 = 盖回old
          UpdateLogRecord update_log;
          update_log.deserialize(buffer);
          std::string tab_name(update_log.table_name_,
                               update_log.table_name_size_);
          auto it = sm_manager_->fhs_.find(tab_name);
          if (it != sm_manager_->fhs_.end()) {
            auto *fh = it->second.get();
            ensure_page_exists(fh, update_log.rid_.page_no);
            if (!fh->is_record(update_log.rid_)) {
              fh->insert_record(update_log.rid_, update_log.old_value_.data);
            } else {
              fh->update_record(update_log.rid_, update_log.old_value_.data,
                                nullptr);
            }
          }
          break;
        }
        default:
          break;
      }
      delete[] buffer;
    }
  }

  if (!redo_list_.empty()) {
    sm_manager_->rebuild_indexes_from_heap();
  }
  if (recovery_needed_) {
    // heap/index 都稳定后再推进 checkpoint；中途崩溃会在下次重新恢复。
    sm_manager_->set_check_point(nullptr);
  }
  std::cout << "[recovery] undo done, pages flushed\n";
}
