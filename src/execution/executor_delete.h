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
#include "transaction/concurrency/lock_manager.h"

class DeleteExecutor : public AbstractExecutor {
 private:
  TabMeta tab_;                   // 表的元数据
  std::vector<Condition> conds_;  // delete的条件
  RmFileHandle *fh_;              // 表的数据文件句柄
  std::vector<Rid> rids_;         // 需要删除的记录的位置
  std::string tab_name_;          // 表名称
  SmManager *sm_manager_;

 public:
  DeleteExecutor(SmManager *sm_manager, const std::string &tab_name,
                 std::vector<Condition> conds, std::vector<Rid> rids,
                 Context *context) {
    sm_manager_ = sm_manager;
    tab_name_ = tab_name;
    tab_ = sm_manager_->db_.get_table(tab_name);
    fh_ = sm_manager_->fhs_.at(tab_name).get();
    conds_ = conds;
    rids_ = rids;
    context_ = context;
  }

  std::unique_ptr<RmRecord> Next() override {
    for (auto &rid : rids_) {
      auto record = fh_->get_record(rid, context_);



      // fh_->  delete_record(rid, context_);

      // if (context_ != nullptr && context_->txn_ != nullptr) {
      //   if (context_->txn_->get_txn_mode()) {
      //     auto *write_record =
      //         new WriteRecord(WType::DELETE_TUPLE, tab_name_, rid, *record);
      //     context_->txn_->append_write_record(write_record);
      //   }
      //   DeleteLogRecord *delete_log = new DeleteLogRecord(
      //       context_->txn_->get_transaction_id(), *record, rid, tab_name_);
      //   delete_log->prev_lsn_ = context_->txn_->get_prev_lsn();
      //   context_->txn_->set_prev_lsn(
      //       context_->log_mgr_->add_log_to_buffer(delete_log));
      //   delete delete_log;
      // }

      // auto queue =
      //     context_->lock_mgr_->get_lock_queue(context_, tab_name_, rid);
      // auto &checktor = context_->lock_mgr_->deadlock_detector_;
      // for (auto one : queue) {
      //   if (!one.granted_) continue;
      //   if (context_->txn_->get_transaction_id() == one.txn_id_) {
      //     continue;
      //   }
      //   if
      //   (checktor.would_cause_deadlock(context_->txn_->get_transaction_id(),
      //                                     one.txn_id_)) {
      //     throw
      //     TransactionAbortException(context_->txn_->get_transaction_id(),
      //                                     AbortReason::DEADLOCK_PREVENTION);
      //   }
      //   checktor.add_wait_edge(context_->txn_->get_transaction_id(),
      //                          one.txn_id_);
      // }

      if (context_->tx_manager_->MVCCCheckConfilct(context_, rid, tab_name_)) {
        throw TransactionAbortException{context_->txn_->get_transaction_id(),
                                        AbortReason::UPGRADE_CONFLICT};
      }

      // // 检查dml之间的冲突
      // auto version_link_opt =
      //     context_->tx_manager_->GetVersionLink(tab_name_, rid);
      // if ((version_link_opt.has_value() &&
      //      version_link_opt->prev_.prev_txn_ !=
      //          context_->txn_->get_transaction_id()) ||
      //     (!version_link_opt.has_value())) {
      //   // 检查insert冲突
      //   // 当前删除的条件中，不会影响之前insert的每一个值，那么就没有问题
      //   for (int i = 0; i < context_->tx_manager_->insert_values_.size();
      //   i++) {
      //     auto &[table, record] = context_->tx_manager_->insert_values_[i];
      //     if (table.name != tab_name_) continue;
      //     for (auto one_cond : conds_) {
      //       if (EC::compareConds(&record, table.cols, one_cond)) {
      //         throw TransactionAbortException(
      //             context_->txn_->get_transaction_id(),
      //             AbortReason::UPGRADE_CONFLICT);
      //       }
      //     }
      //   }
      // }

      auto res = context_->tx_manager_->get_contact_write_gap(
          context_->txn_->get_transaction_id());
      // // 检查insert冲突
      // for (auto &[table, record] : res.insert_values_) {
      //   for (auto one_cond : conds_) {
      //     if (EC::compareConds(&record, table.cols, one_cond)) {
      //       throw TransactionAbortException(
      //           context_->txn_->get_transaction_id(),
      //           AbortReason::UPGRADE_CONFLICT);
      //     }
      //   }
      // }

      context_->lock_mgr_->lock_exclusive_on_record(context_, tab_name_, rid);
      fh_->  delete_record(rid, context_);

      LU::solve_delete(context_, tab_name_, rid, *record);
      // context_->lock_mgr_->unlock(context_, tab_name_, rid);

      for (size_t i = 0; i < tab_.indexes.size(); i++) {
        IndexMeta index = tab_.indexes[i];
        auto *tree = sm_manager_->get_index_handle(index);
        int len = index.col_tot_len;
        char *key = new char[len];
        SV::set_value(key, record.get(), index);
        // tree->delete_entry(key, context_->txn_);
        tree->delete_entry(key, context_->txn_);

        delete[] key;
      }

      for (auto one : conds_) {
        // context_->tx_manager_->del_conds_.push_back(one);
        context_->tx_manager_->add_del_write_in_gap(
            context_->txn_->get_transaction_id(), one);
      }
      context_->tx_manager_->MVCCCreateUndoLog(context_, rid, true, {}, *record,
                                               tab_name_);
    }

    return nullptr;
  }

  Rid &rid() override { return _abstract_rid; }
};
