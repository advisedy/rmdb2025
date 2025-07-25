/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "transaction_manager.h"

#include "execution/executor_cond_help.h"
#include "record/rm_file_handle.h"
#include "system/sm_manager.h"

std::unordered_map<txn_id_t, Transaction*> TransactionManager::txn_map = {};

/**
 * @description: 事务的开始方法
 * @return {Transaction*} 开始事务的指针
 * @param {Transaction*} txn
 * 事务指针，空指针代表需要创建新事务，否则开始已有事务
 * @param {LogManager*} log_manager 日志管理器指针
 */
Transaction* TransactionManager::begin(Transaction* txn,
                                       LogManager* log_manager) {
  // Todo:
  // 1. 判断传入事务参数是否为空指针
  // 2. 如果为空指针，创建新事务
  // 3. 把开始事务加入到全局事务表中
  // 4. 返回当前事务指针
  // 如果需要支持MVCC请在上述过程中添加代码
  std::unique_lock<std::mutex> lock(latch_);
  if (txn == nullptr) {
    txn = new Transaction(next_txn_id_++);

  }

  txn->set_state(TransactionState::DEFAULT);
  txn->set_start_ts(next_timestamp_++);

  txn->read_ts_.store(last_commit_ts_);
  running_txns_.AddTxn(txn->get_read_ts());

  txn_map[txn->get_transaction_id()] = txn;


  BeginLogRecord* begin_record = new BeginLogRecord(txn->get_transaction_id());
  begin_record->prev_lsn_ = txn->get_prev_lsn();
  lsn_t lsn = log_manager->add_log_to_buffer(begin_record);
  txn->set_prev_lsn(lsn);
  delete begin_record;

  return txn;
}

/**
 * @description: 事务的提交方法
 * @param {Transaction*} txn 需要提交的事务
 * @param {LogManager*} log_manager 日志管理器指针
 */
void TransactionManager::commit(Transaction* txn, LogManager* log_manager) {
  // Todo:
  // 1. 如果存在未提交的写操作，提交所有的写操作
  // 2. 释放所有锁
  // 3. 释放事务相关资源，eg.锁集
  // 4. 把事务日志刷入磁盘中
  // 5. 更新事务状态
  // 如果需要支持MVCC请在上述过程中添加代码
  std::unique_lock<std::mutex> lock(latch_);

  auto lock_set_ptr = txn->get_lock_set();
  if (lock_set_ptr != nullptr) {
    for (auto one : *txn->get_lock_set()) {
      lock_manager_->unlock(txn, one);
    }
  }

  // // 获取提交时间戳 注意还不能增加 因为还不稳定
  // auto &&commit_ts = last_commit_ts_.load() + 1;
  // // 为所有元组时间戳设置为提交时间戳
  // for (auto &[table_oid, rids] : txn->get_write_set()) {
  //   auto &&table_heap = catalog_->GetTable(table_oid)->table_;
  //   for (auto &rid : rids) {
  //     auto &&tuple_meta = table_heap->GetTupleMeta(rid);
  //     tuple_meta.ts_ = commit_ts;
  //     table_heap->UpdateTupleMeta(tuple_meta, rid);
  //   }
  // }

  //清空
  txn->get_write_set()->clear();
  txn->get_lock_set()->clear();
  txn->get_index_deleted_page_set()->clear();
  txn->get_index_latch_page_set()->clear();

  running_txns_.UpdateCommitTs(txn->commit_ts_);
  running_txns_.RemoveTxn(txn->read_ts_);

  CommitLogRecord* commit_record =
      new CommitLogRecord(txn->get_transaction_id());
  commit_record->prev_lsn_ = txn->get_prev_lsn();
  lsn_t lsn = log_manager->add_log_to_buffer(commit_record);
  txn->set_prev_lsn(lsn);
  delete commit_record;
  // TODO 这两个的顺序是一定要先刷盘然后再setstate吗?
  log_manager->flush_log_to_disk();
  txn->set_state(TransactionState::COMMITTED);
}

/**
 * @description: 事务的终止（回滚）方法
 * @param {Transaction *} txn 需要回滚的事务
 * @param {LogManager} *log_manager 日志管理器指针
 */
void TransactionManager::abort(Transaction* txn, LogManager* log_manager) {
  // Todo:
  // 1. 回滚所有写操作
  // 2. 释放所有锁
  // 3. 清空事务相关资源，eg.锁集
  // 4. 把事务日志刷入磁盘中
  // 5. 更新事务状态
  // 如果需要支持MVCC请在上述过程中添加代码
  std::unique_lock<std::mutex> lock(latch_);
  auto write_set_ptr = txn->get_write_set();

  if (write_set_ptr != nullptr) {
    // 开始回滚
    std::deque<WriteRecord*> write_que = *write_set_ptr;
    Context* context = new Context(lock_manager_, log_manager, txn);
    for (auto it = write_que.rbegin(); it != write_que.rend(); it++) {
      WriteRecord* write_record = (*it);
      Rid& rid = write_record->GetRid();
      RmRecord& record = write_record->GetRecord();
      TabMeta& table = sm_manager_->db_.get_table(write_record->GetTableName());
      auto& file_handle = sm_manager_->fhs_[table.name];
      switch (write_record->GetWriteType()) {
        case WType::INSERT_TUPLE: {
          file_handle->delete_record(rid, context);

          for (auto index : table.indexes) {
            std::string ix_name =
                sm_manager_->get_ix_manager()->get_index_name(index);
            char* key = new char[index.col_tot_len];
            SV::set_value(key, &record, index);
            auto& tree = sm_manager_->ihs_[ix_name];
            tree->delete_entry(key, txn);
            delete[] key;
          }

          // TODO 生成删除日志
          DeleteLogRecord* delete_record = new DeleteLogRecord(
              txn->get_transaction_id(), record, rid, table.name);
          delete_record->prev_lsn_ = txn->get_prev_lsn();
          lsn_t lsn = log_manager->add_log_to_buffer(delete_record);
          txn->set_prev_lsn(lsn);

          break;
        }
        case WType::DELETE_TUPLE: {
          file_handle->insert_record(rid, record.data);

          for (auto index : table.indexes) {
            std::string ix_name =
                sm_manager_->get_ix_manager()->get_index_name(index);
            char* key = new char[index.col_tot_len];
            SV::set_value(key, &record, index);
            auto& tree = sm_manager_->ihs_[ix_name];
            tree->insert_entry(key, rid, txn);
            delete[] key;
          }

          // TODO 生成插入日志
          InsertLogRecord* insert_record = new InsertLogRecord(
              txn->get_transaction_id(), record, rid, table.name);
          insert_record->prev_lsn_ = txn->get_prev_lsn();
          lsn_t lsn = log_manager->add_log_to_buffer(insert_record);
          txn->set_prev_lsn(lsn);
          break;
        }
        case WType::UPDATE_TUPLE: {
          // auto new_record = file_handle->get_record(rid, context);
          auto& new_record = write_record->GetNewRecord();
          file_handle->update_record(rid, record.data, context);
          for (auto index : table.indexes) {
            std::string ix_name =
                sm_manager_->get_ix_manager()->get_index_name(index);
            char* key = new char[index.col_tot_len];
            char* new_key = new char[index.col_tot_len];
            SV::set_value(key, &record, index);
            SV::set_value(new_key, &new_record, index);
            auto& tree = sm_manager_->ihs_[ix_name];
            tree->delete_entry(new_key, txn);
            tree->insert_entry(key, rid, txn);
            delete[] key;
            delete[] new_key;
          }

          // TODO 生成个update日志
          UpdateLogRecord* update_record = new UpdateLogRecord(
              txn->get_transaction_id(), new_record, record, rid, table.name);
          update_record->prev_lsn_ = txn->get_prev_lsn();
          lsn_t lsn = log_manager->add_log_to_buffer(update_record);
          txn->set_prev_lsn(lsn);
          break;
        }
        default:
          // 不可能到这
          assert(0);
      }
    }
  }

  // 释放所有的锁
  auto lock_set_ptr = txn->get_lock_set();
  if (lock_set_ptr != nullptr) {
    for (auto one : *txn->get_lock_set()) {
      lock_manager_->unlock(txn, one);
    }
  }
  // 清空相关资源
  txn->get_write_set()->clear();
  txn->get_lock_set()->clear();
  txn->get_index_deleted_page_set()->clear();
  txn->get_index_latch_page_set()->clear();
  // 刷盘 更新状态

  AbortLogRecord* abort_record = new AbortLogRecord(txn->get_transaction_id());
  abort_record->prev_lsn_ = txn->get_prev_lsn();
  lsn_t lsn = log_manager->add_log_to_buffer(abort_record);
  txn->set_prev_lsn(lsn);
  delete abort_record;
  log_manager->flush_log_to_disk();
  txn->set_state(TransactionState::ABORTED);
}