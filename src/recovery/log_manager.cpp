/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "log_manager.h"

#include <cstring>

/**
 * @description: 添加日志记录到日志缓冲区中，并返回日志记录号
 * @param {LogRecord*} log_record 要写入缓冲区的日志记录
 * @return {lsn_t} 返回该日志的日志记录号
 */
lsn_t LogManager::add_log_to_buffer(LogRecord *log_record) {
  std::scoped_lock lock{latch_};
  int size = log_record->log_tot_len_;
  // 一条log不能比buffer还大
  if (size <= 0 || size > LOG_BUFFER_SIZE) {
    throw InternalError("LogManager::add_log_to_buffer Error");
  }

  // buffer满了就先刷盘
  if (log_buffer_.is_full(size)) {
    flush_log_to_disk_without_lock();
  }

  // 分配lsn，序列化进buffer
  log_record->lsn_ = global_lsn_.fetch_add(1);
  log_record->serialize(log_buffer_.buffer_ + log_buffer_.offset_);
  log_buffer_.offset_ += size;
  return log_record->lsn_;
}

/**
 * @description:
 * 把日志缓冲区的内容刷到磁盘中，由于目前只设置了一个缓冲区，因此需要阻塞其他日志操作
 */
void LogManager::flush_log_to_disk() {
  std::scoped_lock lock{latch_};
  flush_log_to_disk_without_lock();
}

// 内部用：调用方已经持有latch_
void LogManager::flush_log_to_disk_without_lock() {
  if (log_buffer_.offset_ == 0) {
    return;
  }
  disk_manager_->write_log(log_buffer_.buffer_, log_buffer_.offset_);
  // global_lsn_是下一条要分配的，所以已经落盘的最后一条是global_lsn_-1
  persist_lsn_ = global_lsn_.load() - 1;
  log_buffer_.offset_ = 0;
}

/**
 * @description: 打开数据库的时候扫一遍已有的db.log，把global_lsn_接到最后
 */
void LogManager::init_global_lsn_from_disk() {
  std::scoped_lock lock{latch_};
  int file_size = disk_manager_->get_file_size(LOG_FILE_NAME);
  // 没有日志文件，或者是空的
  if (file_size <= 0) {
    global_lsn_.store(0);
    persist_lsn_ = INVALID_LSN;
    return;
  }

  lsn_t max_lsn = INVALID_LSN;
  int file_offset = 0;
  char *buffer = new char[LOG_BUFFER_SIZE];

  while (file_offset < file_size) {
    memset(buffer, 0, LOG_BUFFER_SIZE);
    int read_bytes =
        disk_manager_->read_log(buffer, LOG_BUFFER_SIZE, file_offset);
    if (read_bytes <= 0) {
      break;
    }

    int buffer_offset = 0;
    while (buffer_offset + LOG_HEADER_SIZE <= read_bytes) {
      uint32_t log_tot_len = *reinterpret_cast<uint32_t *>(
          buffer + buffer_offset + OFFSET_LOG_TOT_LEN);
      // 半条log，或者长度不对，直接停
      if (log_tot_len < (uint32_t)LOG_HEADER_SIZE ||
          buffer_offset + (int)log_tot_len > read_bytes) {
        break;
      }
      lsn_t lsn =
          *reinterpret_cast<lsn_t *>(buffer + buffer_offset + OFFSET_LSN);
      if (lsn > max_lsn) {
        max_lsn = lsn;
      }
      buffer_offset += (int)log_tot_len;
      file_offset += (int)log_tot_len;
    }

    // 这一轮一个log都没解析出来，别死循环
    if (buffer_offset == 0) {
      break;
    }
    if (read_bytes < LOG_BUFFER_SIZE) {
      break;
    }
  }

  delete[] buffer;
  // 下一条从max+1开始
  if (max_lsn == INVALID_LSN) {
    global_lsn_.store(0);
  } else {
    global_lsn_.store(max_lsn + 1);
  }
  persist_lsn_ = max_lsn;
}
