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

#include <deque>
#include <unordered_map>
#include <vector>

#include "log_manager.h"
#include "storage/disk_manager.h"
#include "system/sm_manager.h"

class RecoveryManager {
 public:
  RecoveryManager(DiskManager *disk_manager,
                  BufferPoolManager *buffer_pool_manager,
                  SmManager *sm_manager) {
    disk_manager_ = disk_manager;
    buffer_pool_manager_ = buffer_pool_manager;
    sm_manager_ = sm_manager;
  }

  // analyze阶段，扫log，拿到需要redo的和需要undo的事务
  void analyze();
  // 重做log里的操作
  void redo();
  // 回滚没做完的事务
  void undo();

 private:
  // page_no要是比当前文件页数还大，就先把页建出来
  void ensure_page_exists(RmFileHandle *fh, int page_no);
  void redo_indexes_insert(const std::string &tab_name, const Rid &rid,
                           char *record_data);
  void redo_indexes_delete(const std::string &tab_name, const Rid &rid,
                           char *record_data);
  // 恢复完把脏页刷下去
  void flush_all_table_pages();

  DiskManager *disk_manager_;
  BufferPoolManager *buffer_pool_manager_;
  SmManager *sm_manager_;

  // 还没commit/abort的事务 -> 它对应的lsn列表
  std::unordered_map<txn_id_t, std::deque<lsn_t>> undo_map_;
  // 需要redo的dml的lsn
  std::vector<lsn_t> redo_list_;
  // lsn -> 在log文件里的offset / 长度
  std::unordered_map<lsn_t, int> lsn_offset_;
  std::unordered_map<lsn_t, int> lsn_len_;
};
