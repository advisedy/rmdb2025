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

#include <cstring>
#include <linux/limits.h>

#include "concurrency/lock_manager.h"
#include "execution/executor_cond_help.h"
#include "index/ix_key.h"
#include "record/rm_file_handle.h"
#include "system/sm_manager.h"
#include "transaction/transaction.h"

std::unordered_map<txn_id_t, Transaction *> TransactionManager::txn_map = {};
std::unordered_map<txn_id_t, Transaction *> TransactionManager::txn_map_alive_ =
    {};
std::unordered_map<txn_id_t, WriteInGap>
    TransactionManager::txn_map_write_in_gap_ = {};

/**
 * @description: 事务的开始方法
 * @return {Transaction*} 开始事务的指针
 * @param {Transaction*} txn
 * 事务指针，空指针代表需要创建新事务，否则开始已有事务
 * @param {LogManager*} log_manager 日志管理器指针
 */
Transaction *TransactionManager::begin(Transaction *txn,
                                       LogManager *log_manager) {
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

  timestamp_t read_ts = txn->get_start_ts();
  txn->read_ts_.store(read_ts);
  running_txns_.AddTxn(txn->get_read_ts());
  //
  {
    std::unique_lock lock(txn_map_mutex_);
    txn_map[txn->get_transaction_id()] = txn;
  }
  //
  {
    std::unique_lock lock(txn_map_alive_mutex_);
    txn_map_alive_[txn->get_transaction_id()] = txn;
  }
  //
  {
    std::unique_lock lock(txn_map_write_in_gap_mutex_);
    WriteInGap one{txn->get_read_ts()};
    txn_map_write_in_gap_[txn->get_transaction_id()] = one;
  }

  BeginLogRecord *begin_record = new BeginLogRecord(txn->get_transaction_id());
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
void TransactionManager::commit(Transaction *txn, LogManager *log_manager) {
  // Todo:
  // 1. 如果存在未提交的写操作，提交所有的写操作
  // 2. 释放所有锁
  // 3. 释放事务相关资源，eg.锁集
  // 4. 把事务日志刷入磁盘中
  // 5. 更新事务状态
  // 如果需要支持MVCC请在上述过程中添加代码
  std::unique_lock<std::mutex> lock(latch_);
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
  auto write_set_ptr = txn->get_write_set();
  if (write_set_ptr != nullptr) {
    Context *context = new Context(lock_manager_, log_manager, txn);
    context->tx_manager_ = this;

    for (auto write_record : *write_set_ptr) {
      Rid &rid = write_record->GetRid();
      TabMeta &table = sm_manager_->db_.get_table(write_record->GetTableName());
      if (MVCCCheckConfilct(context, rid, table.name)) {
        throw TransactionAbortException{context->txn_->get_transaction_id(),
                                        AbortReason::UPGRADE_CONFLICT};
      }
      auto res = context->tx_manager_->get_contact_write_gap(
          context->txn_->get_transaction_id());

      if (write_record->GetWriteType() == WType::INSERT_TUPLE) {
        // 检查delete冲突
        for (auto one : res.del_conds_) {
          if (EC::compareConds(&write_record->GetRecord(), table.cols, one)) {
            throw TransactionAbortException(context->txn_->get_transaction_id(),
                                            AbortReason::UPGRADE_CONFLICT);
          }
        }
      }
      if (write_record->GetWriteType() == WType::DELETE_TUPLE) {
      }
    }
  }

  last_commit_ts_ = next_timestamp_++;
  txn->commit_ts_.store(last_commit_ts_);
  // txn->commit_ts_.store(txn->get_start_ts());
  // last_commit_ts_ = txn->get_commit_ts();
  running_txns_.UpdateCommitTs(txn->commit_ts_);
  running_txns_.RemoveTxn(txn->read_ts_);

  if (write_set_ptr != nullptr) {
    Context *context = new Context(lock_manager_, log_manager, txn);
    context->tx_manager_ = this;

    for (auto write_record : *write_set_ptr) {
      Rid &rid = write_record->GetRid();
      TabMeta &table = sm_manager_->db_.get_table(write_record->GetTableName());
      auto &file_handle = sm_manager_->fhs_[table.name];

      // if (write_record->GetWriteType() == WType::INSERT_TUPLE) {
      //   file_handle->insert_record(write_record->GetRecord().data, context);
      // }
      // if (write_record->GetWriteType() == WType::UPDATE_TUPLE) {
      //   file_handle->update_record(rid, write_record->GetNewRecord().data,
      //                              context);
      // }
      // if (write_record->GetWriteType() == WType::DELETE_TUPLE) {
      //   // file_handle->delete_record(rid, context);
      // }

      RmRecord rec = *file_handle->get_record(rid, context);
      bool is_delete = false;
      if (write_record->GetWriteType() != WType::DELETE_TUPLE) {
        // continue;
        is_delete = false;
      } else {
        is_delete = true;
        // file_handle->delete_record(rid, context);
      }

      /**
       * 要更新一个commit的log
       * 里面的数据不应该放的是新的，应该是一个和上一次的log一样的rec。
       * 所以接下里要先获取之前的log，复制一下他的rec
       */

      auto link = MVCCGetUndoLink(context, table.name, rid);
      // 如果没有link，说明这个数据并没有修改（插入，update，删除)，那么就也不需要更新一个commit的log了。
      if (!link.has_value()) {
        continue;
      }
      auto log = GetUndoLog(link.value());
      assert(log.has_value());

      rec = *log->tuple_test_;
      MVCCCreateCommitUndoLog(context, rid, is_delete, {}, rec, table.name,
                              context->txn_->get_commit_ts());
    }
  }

  auto lock_set_ptr = txn->get_lock_set();
  if (lock_set_ptr != nullptr) {
    for (auto one : *txn->get_lock_set()) {
      lock_manager_->unlock(txn, one);
    }
  }

  // 清空
  txn->get_write_set()->clear();
  txn->get_lock_set()->clear();
  txn->get_index_deleted_page_set()->clear();
  txn->get_index_latch_page_set()->clear();

  CommitLogRecord *commit_record =
      new CommitLogRecord(txn->get_transaction_id());
  commit_record->prev_lsn_ = txn->get_prev_lsn();
  lsn_t lsn = log_manager->add_log_to_buffer(commit_record);
  txn->set_prev_lsn(lsn);
  delete commit_record;
  // TODO 这两个的顺序是一定要先刷盘然后再setstate吗?
  log_manager->flush_log_to_disk();
  txn->set_state(TransactionState::COMMITTED);
  // txn_state_map_[txn->get_read_ts()] = true;

  // //
  // {
  //   std::shared_lock lock1(txn_map_alive_mutex_);
  //   if (txn_map_alive_.size() <= 1) {
  //     // 如果事务表中只剩下当前事务，说明是最后一个事务，清理所有删除条件
  //     del_conds_.clear();
  //   }
  // }
  //

  {
    std::unique_lock lock1(txn_map_write_in_gap_mutex_);
    txn_map_write_in_gap_[txn->get_transaction_id()].r_ = txn->get_commit_ts();
  }
  {
    std::unique_lock lock1(txn_map_alive_mutex_);
    if (txn_map_alive_.size() <= 1) {
      // 如果事务表中只剩下当前事务，说明是最后一个事务，清理所有删除条件
      del_conds_.clear();
      insert_values_.clear();
      update_conds_.clear();
    }
    txn_map_alive_.erase(txn->get_transaction_id());
    if (txn_map_alive_.empty()) {
      GarbageCollection();
    }
  }
}

/**
 * @description: 事务的终止（回滚）方法
 * @param {Transaction *} txn 需要回滚的事务
 * @param {LogManager} *log_manager 日志管理器指针
 */
void TransactionManager::abort(Transaction *txn, LogManager *log_manager) {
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
    std::deque<WriteRecord *> write_que = *write_set_ptr;
    Context *context = new Context(lock_manager_, log_manager, txn);
    for (auto it = write_que.rbegin(); it != write_que.rend(); it++) {
      WriteRecord *write_record = (*it);
      Rid &rid = write_record->GetRid();
      RmRecord &record = write_record->GetRecord();
      TabMeta &table = sm_manager_->db_.get_table(write_record->GetTableName());
      auto &file_handle = sm_manager_->fhs_[table.name];
      switch (write_record->GetWriteType()) {
        case WType::INSERT_TUPLE: {
          file_handle->delete_record(rid, context);

          for (auto index : table.indexes) {
            std::string ix_name =
                sm_manager_->get_ix_manager()->get_index_name(index);
            char *key = new char[IndexKey::full_len(index.col_tot_len)];
            IndexKey::encode_record(key, record, index, rid);
            auto &tree = sm_manager_->ihs_[ix_name];
            tree->delete_entry(key, txn);
            delete[] key;
          }

          // TODO 生成删除日志
          DeleteLogRecord *delete_record = new DeleteLogRecord(
              txn->get_transaction_id(), record, rid, table.name);
          delete_record->prev_lsn_ = txn->get_prev_lsn();
          lsn_t lsn = log_manager->add_log_to_buffer(delete_record);
          txn->set_prev_lsn(lsn);

          break;
        }
        case WType::DELETE_TUPLE: {
          // file_handle->insert_record(rid, record.data);

          // for (auto index : table.indexes) {
          //   std::string ix_name =
          //       sm_manager_->get_ix_manager()->get_index_name(index);
          //   char *key = new char[index.col_tot_len];
          //   SV::set_value(key, &record, index);
          //   auto &tree = sm_manager_->ihs_[ix_name];
          //   // tree->insert_entry(key, rid, txn);
          //   delete[] key;
          // }

          // TODO 生成插入日志
          InsertLogRecord *insert_record = new InsertLogRecord(
              txn->get_transaction_id(), record, rid, table.name);
          insert_record->prev_lsn_ = txn->get_prev_lsn();
          lsn_t lsn = log_manager->add_log_to_buffer(insert_record);
          txn->set_prev_lsn(lsn);
          break;
        }
        case WType::UPDATE_TUPLE: {
          // auto new_record = file_handle->get_record(rid, context);

          // 8.1
          auto &new_record = write_record->GetNewRecord();
          file_handle->update_record(rid, record.data, context);

          // update 时若改了索引列会多插 new_user||rid；abort 时删掉新全键
          for (auto index : table.indexes) {
            std::string ix_name =
                sm_manager_->get_ix_manager()->get_index_name(index);
            char *old_user = new char[index.col_tot_len];
            char *new_user = new char[index.col_tot_len];
            SV::set_value(old_user, &record, index);
            SV::set_value(new_user, &new_record, index);
            if (memcmp(old_user, new_user, index.col_tot_len) != 0) {
              char *full = new char[IndexKey::full_len(index.col_tot_len)];
              IndexKey::encode_record(full, new_record, index, rid);
              auto &tree = sm_manager_->ihs_[ix_name];
              tree->delete_entry(full, txn);
              delete[] full;
            }
            delete[] old_user;
            delete[] new_user;
          }

          // TODO 生成个update日志
          UpdateLogRecord *update_record = new UpdateLogRecord(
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

  txn->is_abort_ = true;

  for (auto &one : txn->undo_logs_) {
    one.ts_ = INVALID_TS;
  }

  // TODO：这里没有在map里面把事务删除，这会影响到查询可见性事务函数
  // 但是一个事务的commitid一直为-1，也代表着需要回滚

  AbortLogRecord *abort_record = new AbortLogRecord(txn->get_transaction_id());
  abort_record->prev_lsn_ = txn->get_prev_lsn();
  lsn_t lsn = log_manager->add_log_to_buffer(abort_record);
  txn->set_prev_lsn(lsn);
  delete abort_record;
  log_manager->flush_log_to_disk();
  txn->set_state(TransactionState::ABORTED);

  //
  // {
  //   std::unique_lock lock1(txn_map_alive_mutex_);
  //   txn_map_alive_.erase(txn->get_transaction_id());
  //   if (txn_map_alive_.empty()) {
  //     GarbageCollection();
  //   }
  // }

  {
    std::unique_lock lock1(txn_map_write_in_gap_mutex_);
    // txn_map_write_in_gap_[txn->get_transaction_id()].r_ =
    // txn->get_commit_ts();
    txn_map_write_in_gap_.erase(txn->get_transaction_id());
  }

  {
    std::unique_lock lock1(txn_map_alive_mutex_);
    if (txn_map_alive_.size() <= 1) {
      // 如果事务表中只剩下当前事务，说明是最后一个事务，清理所有删除条件
      del_conds_.clear();
      insert_values_.clear();
      update_conds_.clear();
    }
    txn_map_alive_.erase(txn->get_transaction_id());
    if (txn_map_alive_.empty()) {
      GarbageCollection();
    }
  }
}

auto TransactionManager::MVCCCreateUndoLog(
    Context *context, const Rid &rid, bool is_deleted,
    const std::vector<bool> &modified_fields, const RmRecord &record,
    std::string tab_name, bool is_insert, const RmRecord &old_rec) -> UndoLink {
  //
  std::unique_lock lock1(version_info_mutex_);

  UndoLog log;
  log.is_deleted_ = is_deleted;
  log.is_insert_ = is_insert;
  log.ts_ = context->txn_->get_read_ts();
  log.tuple_test_ = new RmRecord(record);
  log.tuple_test_->has_value = record.has_value;
  if (old_rec.allocated_) {
    log.old_rec = new RmRecord(old_rec);
  } else {
    log.old_rec = nullptr;
  }
  // if (record.has_value) {
  //   log.tuple_test_ = new RmRecord(record);
  // }
  // else {
  //   // log.tuple_test_ = nullptr;
  //   log.tuple_test_ = new RmRecord(record);
  //   log.tuple_test_->has_value = false;
  // }

  log.tuple_.clear();
  if (sm_manager_ == nullptr) {
    // std::cout << "sm_manager nullptr\n";
    assert(0);
  }
  // if (record.has_value) {
  const TabMeta &table = sm_manager_->db_.get_table(tab_name);
  for (const auto &col : table.cols) {
    Value val = GV::get_value(record, col.offset, col.type);
    log.tuple_.push_back(val);
  }
  // }

  if (modified_fields.empty()) {
    log.modified_fields_.clear();
    log.modified_fields_.resize(log.tuple_.size(), true);
  } else {
    log.modified_fields_ = modified_fields;
  }

  /**
   * 接下来要获取到之前的link，把log的link给赋值，然后log就初始化成功了。
   * 在之后就是更新这个UndoLink，在version_info里和page_version_info里都要更新好
   */
  auto link_opt = MVCCGetUndoLink(context, tab_name, rid);

  // 调试用
  // 2025.7.27
  // 接下来先测试这个版本链是否管用，然后完善这个GetOkRecord函数。
  // 然后在dml语句里面添加undolog的内容，然后进行不含有commit的测试.
  //  if (link_opt.has_value()) {
  //    std::cout << "link_：txid prev_log_idx_ " << link_opt.value().prev_txn_
  //    << ' ' << link_opt.value().prev_log_idx_ <<
  //        std::endl;
  //  }
  //  else {
  //    std::cout << "link_: no\n";
  //  }

  // 如果之前没有他的link，我们可以通过他的vaild来判断出来
  // 所以是nullopt的情况我们可以无视
  if (link_opt.has_value()) {
    // 说明之前有他的link
    log.prev_version_ = link_opt.value();
  }
  // 以上内容，log已经初始化完毕。

  // 把undolog加入到事务里面
  UndoLink link = context->txn_->AppendUndoLog(log);
  // 更新版本链
  VersionUndoLink ver_link{link, true};
  UpdateVersionLink(tab_name, rid, ver_link);
  return link;
}

auto TransactionManager::MVCCCreateCommitUndoLog(
    Context *context, const Rid &rid, bool is_deleted,
    const std::vector<bool> &modified_fields, const RmRecord &record,
    std::string tab_name, timestamp_t timesta) -> UndoLink {
  //
  std::unique_lock lock1(version_info_mutex_);

  UndoLog log;
  log.is_deleted_ = is_deleted;
  // log.ts_ = context->txn_->get_read_ts();
  log.ts_ = timesta;
  log.tuple_test_ = new RmRecord(record);
  log.tuple_test_->has_value = record.has_value;
  log.is_commit_ = true;
  log.tuple_.clear();
  if (sm_manager_ == nullptr) {
    // std::cout << "sm_manager nullptr\n";
    assert(0);
  }
  const TabMeta &table = sm_manager_->db_.get_table(tab_name);
  for (const auto &col : table.cols) {
    // if (record.has_value) {
    Value val = GV::get_value(record, col.offset, col.type);
    log.tuple_.push_back(val);
    // }
    // else {
    // log.tuple_.push_back({});
    // }
  }

  if (modified_fields.empty()) {
    log.modified_fields_.clear();
    log.modified_fields_.resize(log.tuple_.size(), true);
  } else {
    log.modified_fields_ = modified_fields;
  }

  /**
   * 接下来要获取到之前的link，把log的link给赋值，然后log就初始化成功了。
   * 在之后就是更新这个UndoLink，在version_info里和page_version_info里都要更新好
   */
  auto link_opt = MVCCGetUndoLink(context, tab_name, rid);

  // 如果之前没有他的link，我们可以通过他的vaild来判断出来
  // 所以是nullopt的情况我们可以无视
  if (link_opt.has_value()) {
    // 说明之前有他的link
    log.prev_version_ = link_opt.value();
  }
  // 以上内容，log已经初始化完毕。

  // 把undolog加入到事务里面
  UndoLink link = context->txn_->AppendUndoLog(log);
  // 更新版本链
  VersionUndoLink ver_link{link, false};
  UpdateVersionLink(tab_name, rid, ver_link);
  return link;
}

auto TransactionManager::MVCCGetUndoLink(Context *context,
                                         const std::string &tab_name,
                                         const Rid &rid)
    -> std::optional<UndoLink> {
  // 7.27 晚上存疑，有bug，到这里不对劲
  // 找到了bug，sb了，因为解锁的时候没有用lock，而是用的mutex.
  // TODO:有一个存疑的地方，就是这个sm_manager里并没有解决并发问题，所以似乎有bug?如果失败了的话，就把key从pageId改成一个别的吧。

  // std::unique_lock lock(version_info_mutex_);
  auto pageid_opt = get_pageId(tab_name, rid);
  assert(pageid_opt.has_value());
  auto pageid = pageid_opt.value();
  auto it = version_info_.find(pageid);
  if (it == version_info_.end()) {
    return std::nullopt;
  }
  auto page_version_info = it->second;
  // std::unique_lock page_lock(page_version_info->mutex_);
  // lock.unlock();

  auto it2 = page_version_info->prev_version_.find({tab_name, rid});
  if (it2 == page_version_info->prev_version_.end()) {
    return std::nullopt;
  }
  return it2->second.prev_;
}

/**
* 1. ​删除版本处理​
cpp
运行
复制
// 在可见性检查中增加删除判断
if (log->create_ts <= tx->read_ts) {
    // 检查是否被删除
    if (log->delete_ts == 0 || log->delete_ts > tx->read_ts) {
        return rec; // 未被删除或删除在快照后
    }
}
2. ​初始版本处理​
cpp
运行
复制
// 版本链回溯到头时的处理
Record* GetInitialRecord(RecordID id) {
    // 从单独存储的初始版本区读取
    return initial_version_table_.Get(id);
}
 * @param context
 * @param rid
 * @return
 */
auto TransactionManager::MVCCGetOKRecord(Context *context,
                                         const std::string &tab_name,
                                         const Rid &rid, RmRecord record)
    -> std::unique_ptr<RmRecord> {
  // return std::make_unique<RmRecord>(record);

  auto version_link_opt = GetVersionLink(tab_name, rid);
  if (!version_link_opt.has_value()) {
    return std::make_unique<RmRecord>(record);
  }
  VersionUndoLink version_link = version_link_opt.value();
  // if (!version_link.in_progress_) {
  //   return std::make_unique<RmRecord>(record);
  // }

  UndoLink link = version_link.prev_;

  // RmRecord old_rec = record;
  UndoLog log;
  // TODO: 这个通过flag判断可能有问题.
  //  bool flag = false;
  //  bool flag_abort = false;
  while (link.IsValid()) {
    auto logopt = GetUndoLog(link);

    if (!logopt.has_value()) {
      // std::cout << "LOG_OPT no value\n";
      break;
    }
    log = logopt.value();

    record = *log.tuple_test_;
    // 就代表着已经回滚过了，那么肯定就是不可见的
    if (log.ts_ == INVALID_TS) {
      // record = *log.tuple_test_;
      link = log.prev_version_;
      continue;
    }
    // flag = true;

    // 代表这个事务是自己搞的，那么就是可见
    if (link.prev_txn_ == context->txn_->get_transaction_id()) {
      if (log.is_deleted_) {
        return nullptr;
      }
      if (record.has_value) {
        return std::make_unique<RmRecord>(record);
      } else {
        return nullptr;
      }
    }

    // 如果这个事务的提交时间戳比自己读操作要早，并且合法

    if (log.is_commit_ && log.ts_ <= context->txn_->get_read_ts()) {
      if (log.is_deleted_) {
        return nullptr;
      }
      if (record.has_value) {
        return std::make_unique<RmRecord>(record);
      } else {
        return nullptr;
      }
    }

    link = log.prev_version_;
  }

  // 走到这里，说明Undolog里面的都不符合，那么就根据第一次的undolog的类型来判断
  // 如果是insert类型，那么说明应该返回空，否则就返回当前有的
  if (log.is_insert_) {
    return nullptr;
  }
  if (log.old_rec == nullptr) {
    return nullptr;
  }
  return std::make_unique<RmRecord>(*log.old_rec);

  // if (old_rec.has_value) {
  //   return std::make_unique<RmRecord>(old_rec);
  // } else {
  //   return nullptr;
  // }

  /**
   * 这里突然发现了一个问题，就是这个事务的历史记录貌似并不存在刷盘的操作，也就是说数据库关闭了之后，这些历史记录就都没了。
   * 所以之前的想法是，我们的历史记录里的数据存的是之前的旧数据，那么如果数据库一直都不关闭的话，那么每一个record起码都会有一个自己
   * 的记录，但是现在如果有这个关闭数据库的行为的话，那么就会有可能有的record的历史记录不存在了。
   *
   */
  // if (!flag) {
  //   return std::make_unique<RmRecord>(record);
  // }

  // if (context->txn_->is_abort_.load() == true) {
  // return std::make_unique<RmRecord>(record);
  // }
  // if (record.has_commit_) {
  // return std::make_unique<RmRecord>(record);
  // }
  // 先暂且返回一个nullptr吧
  // return nullptr;
}

// 对这个bool类型的返回值有一点疑惑，目前的实现中返回的都是true，以后有问题再改吧.
bool TransactionManager::UpdateVersionLink(
    const std::string &tab_name, Rid rid,
    std::optional<VersionUndoLink> prev_version,
    std::function<bool(std::optional<VersionUndoLink>)> &&check) {
  // if (!prev_version.has_value()) {
  //   std::shared_lock lock(version_info_mutex_);
  //   //TODO:有一个存疑的地方，就是这个sm_manager里并没有解决并发问题，所以似乎有bug?如果失败了的话，就把key从pageId改成一个别的吧。
  //
  //   auto pageid_opt = get_pageId(tab_name, rid);
  //   assert(pageid_opt.has_value());
  //   PageId pageid = pageid_opt.value();
  //   version_info_.insert({pageid, {}});
  // }

  // std::unique_lock lock(version_info_mutex_);
  auto pageid_opt = get_pageId(tab_name, rid);
  assert(pageid_opt.has_value());
  auto pageid = pageid_opt.value();
  auto version_it = version_info_.find(pageid);
  if (version_it == version_info_.end()) {
    // 代表这个page之前没有创建过版本历史
    // 首先需要取消之前的读锁，上一个写锁
    //  lock.unlock(); {
    //  std::unique_lock lock2(version_info_mutex_);
    version_it =
        version_info_.insert({pageid, std::make_shared<PageVersionInfo>()})
            .first;
    // }
    // lock.lock();
  }

  // 找到对应的page的版本历史之后
  // 我们解锁version_info的读锁，然后给page_info上一个写锁
  std::unique_lock page_lock(version_it->second->mutex_);
  // lock.unlock();
  auto &page_versions = version_it->second->prev_version_;

  // 说实在的调用这个函数，这个VersionUndoLink应该都是有value的。
  // 先上一个assert，以后有问题再说
  assert(prev_version.has_value());
  VersionUndoLink version = prev_version.value();
  page_versions[{tab_name, rid}] =
      version;  // 这里直接用[]访问了，毕竟没有的话也要创建一个出来

  return true;
}

auto TransactionManager::GetUndoLog(UndoLink link) -> std::optional<UndoLog> {
  /**
   * 7.29
   * 我焯，我为了解决写入删除冲突，需要保留
   */

  std::unique_lock lock(txn_map_mutex_);
  auto it = txn_map.find(link.prev_txn_);
  // assert(it!=txn_map.end());
  if (it == txn_map.end()) {
    return std::nullopt;
  }
  auto &tx = it->second;
  // assert(link.prev_log_idx_<tx->GetUndoLogNum());
  if (link.prev_log_idx_ >= tx->GetUndoLogNum()) {
    return std::nullopt;
  }
  return tx->GetUndoLog(link.prev_log_idx_);
}

std::optional<VersionUndoLink> TransactionManager::GetVersionLink(
    const std::string &tab_name, Rid rid) {
  // TODO:有一个存疑的地方，就是这个sm_manager里并没有解决并发问题，所以似乎有bug?如果失败了的话，就把key从pageId改成一个别的吧。

  std::unique_lock lock(version_info_mutex_);
  auto pageid_opt = get_pageId(tab_name, rid);
  assert(pageid_opt.has_value());
  auto pageid = pageid_opt.value();
  auto it = version_info_.find(pageid);
  if (it == version_info_.end()) {
    return std::nullopt;
  }
  auto page_version_info = it->second;
  std::unique_lock page_lock(page_version_info->mutex_);
  // lock.unlock();

  auto it2 = page_version_info->prev_version_.find({tab_name, rid});
  if (it2 == page_version_info->prev_version_.end()) {
    return std::nullopt;
  }
  return it2->second;
}

// 事务A尝试更新一条元组时，发现该元组的最新时间戳属于另一个未提交的事务B。
/**
 * 首先是如果版本链不存在，那么肯定就是没有冲突
 * 然后去找到版本链的第一个undolog，如果事务id是自己，那么不会冲突。
 * 如果不是自己的话，就比较一下时间戳，如果对方事务开始的时间比自己的晚，
 *
 *
 * @param context
 * @param rid
 * @param tab_name
 * @return 如果存在冲突返回true，不存在冲突返回false
 */
auto TransactionManager::MVCCCheckConfilct(Context *context, const Rid &rid,
                                           const std::string &tab_name)
    -> bool {
  // return false;

  auto version_link_opt = GetVersionLink(tab_name, rid);
  if (!version_link_opt.has_value()) {
    return false;
  }
  auto version_link = version_link_opt.value();

  // new
  {
    UndoLink link = version_link.prev_;
    if (!link.IsValid()) {
      return false;
    }
    while (link.IsValid()) {
      auto log_opt = GetUndoLog(link);
      if (!log_opt.has_value()) {
        return false;
      }
      UndoLog log = log_opt.value();
      // 就代表着已经回滚过了，那么肯定就是不可见的
      if (log.ts_ == INVALID_TS) {
        link = log.prev_version_;
        continue;
      }

      if (link.prev_txn_ == context->txn_->get_transaction_id()) {
        return false;
      }

      if (log.is_commit_) {
        if (log.ts_ >= context->txn_->get_read_ts()) {
          return true;
        }
        return false;

      } else {
        // 到这里，说明没有提交，而且最新的时间戳不是自己
        return true;
      }
      break;
    }
    return false;
  }

  if (version_link.in_progress_) {
    // 代表还没有提交
    UndoLink link = version_link.prev_;
    // 如果link不合法的话，应该就是没有冲突吧。
    if (link.prev_txn_ == INVALID_TXN_ID) {
      return false;
    }
    // 如果最新更改的事务ID是自己，那么就没有冲突.
    // 如果最新更改的事务ID不是自己，那么就有冲突.
    return link.prev_txn_ != context->txn_->get_transaction_id();
  }

  // 说明已经提交过了，那么接下来就是
  //(2) 事务A尝试更新一条元组时，发现该元组的最新时间戳属于另一个已提交的
  // 事务B，且该事务B的提交时间戳大于事务A的读时间戳。
  UndoLink link = version_link.prev_;
  if (!link.IsValid()) {
    return false;
  }
  // 如果是自己弄得，那么没有冲突
  if (link.prev_txn_ == context->txn_->get_transaction_id()) {
    return false;
  }

  auto log_opt = GetUndoLog(link);
  if (!log_opt.has_value()) {
    return false;
  }

  // 如果日志的最新的时间戳是晚于当前事务的读时间戳，那么就是冲突
  UndoLog log = log_opt.value();
  if (log.ts_ > context->txn_->get_read_ts()) {
    return true;
  }
  return false;
}

timestamp_t TransactionManager::GetWatermark() {
  return running_txns_.GetWatermark();
}

void TransactionManager::GarbageCollection() {
  return;
  // 获取当前系统中所有正在运行的事务的最小读时间戳
  auto watermark = GetWatermark();

  // 获取小于水印的已提交事务的撤销日志
  std::vector<txn_id_t> to_remove_txns;

  // {
  // std::shared_lock<std::shared_mutex> log_guard(undo_logs_mutex_);
  // for (const auto &[txn_id, logs]: txn_undo_logs_map) {
  // if (!logs.empty() && logs[0].ts_ < watermark) {
  // to_remove_txns.push_back(txn_id);
  // }
  // }
  // }
  {
    std::shared_lock lock(txn_map_mutex_);
    for (auto [id, tx] : txn_map) {
      if (!tx->undo_logs_.empty() && tx->GetUndoLog(0).ts_ < watermark) {
        to_remove_txns.push_back(id);
      }
    }
  }

  // 移除这些日志
  if (!to_remove_txns.empty()) {
    // std::unique_lock<std::shared_mutex> log_guard(undo_logs_mutex_);
    std::shared_lock lock(txn_map_mutex_);
    for (txn_id_t txn_id : to_remove_txns) {
      // txn_undo_logs_map.erase(txn_id);
      auto &tx = txn_map.find(txn_id)->second;
      tx->undo_logs_.clear();
    }
  }

  // 清理相关的版本链接
  std::shared_lock<std::shared_mutex> version_guard(version_info_mutex_);
  std::vector<std::pair<Key1, std::vector<Key2>>> to_remove_slots;

  for (const auto &[page_key, page_info] : version_info_) {
    std::shared_lock<std::shared_mutex> page_guard(page_info->mutex_);
    std::vector<Key2> slots_to_remove;

    for (const auto &[slot_key, version_link] : page_info->prev_version_) {
      if (!version_link.in_progress_ &&
          std::find(to_remove_txns.begin(), to_remove_txns.end(),
                    version_link.prev_.prev_txn_) != to_remove_txns.end()) {
        slots_to_remove.push_back({page_key.tab_name_, slot_key.rid});
      }
    }

    if (!slots_to_remove.empty()) {
      to_remove_slots.emplace_back(page_key, std::move(slots_to_remove));
    }
  }

  version_guard.unlock();

  // 移除相关的版本链接
  for (const auto &[page_key, slots] : to_remove_slots) {
    auto page_it = version_info_.find(page_key);
    if (page_it != version_info_.end()) {
      std::unique_lock<std::shared_mutex> page_guard(page_it->second->mutex_);
      for (auto slot_key : slots) {
        // Key2 slot_key{slot_no, page_key.tab_name};
        page_it->second->prev_version_.erase(slot_key);
      }
    }
  }
}
