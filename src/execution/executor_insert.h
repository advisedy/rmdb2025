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
#include "transaction/transaction_manager.h"

class InsertExecutor : public AbstractExecutor {
 private:
  TabMeta tab_;                // 表的元数据
  std::vector<Value> values_;  // 需要插入的数据
  RmFileHandle *fh_;           // 表的数据文件句柄
  std::string tab_name_;       // 表名称
  Rid rid_;  // 插入的位置，由于系统默认插入时不指定位置，因此当前rid_在插入后才赋值
  SmManager *sm_manager_;

 public:
  InsertExecutor(SmManager *sm_manager, const std::string &tab_name,
                 std::vector<Value> values, Context *context) {
    sm_manager_ = sm_manager;
    tab_ = sm_manager_->db_.get_table(tab_name);
    values_ = values;
    tab_name_ = tab_name;
    if (values.size() != tab_.cols.size()) {
      throw InvalidValueCountError();
    }
    fh_ = sm_manager_->fhs_.at(tab_name).get();
    context_ = context;

    // // X 锁
    // if (tab_.indexes.empty() && context_ != nullptr) {
    //   context_->lock_mgr_->lock_exclusive_on_table(context_->txn_,
    //                                                fh_->GetFd());
    // }
  };

  std::unique_ptr<RmRecord> Next() override {
    // Make record buffer
    RmRecord rec(fh_->get_file_hdr().record_size);
    for (size_t i = 0; i < values_.size(); i++) {
      auto &col = tab_.cols[i];
      auto &val = values_[i];
      if (col.type != val.type) {
        if (col.type == TYPE_STRING || val.type == TYPE_STRING) {
          throw IncompatibleTypeError(coltype2str(col.type),
                                      coltype2str(val.type));
        }
        if (col.type == TYPE_FLOAT && val.type == TYPE_INT) {
        } else {
          throw IncompatibleTypeError(coltype2str(col.type),
                                      coltype2str(val.type));
        }
      }

      if (col.type != val.type) {
        // val是整数，要把他转换成小数类型
        Value tem;

        tem.set_float(val.int_val);
        tem.init_raw(sizeof(float));
        memcpy(rec.data + col.offset, tem.raw->data, col.len);
      } else {
        val.init_raw(col.len);
        memcpy(rec.data + col.offset, val.raw->data, col.len);
      }
    }

    // 检测key是否已经存在
    for (size_t i = 0; i < tab_.indexes.size(); i++) {
      IndexMeta index = tab_.indexes[i];
      auto *tree = sm_manager_->get_index_handle(index);
      int len = index.col_tot_len;
      char *key = new char[len];
      SV::set_value(key, &rec, index);

      Rid new_rid;
      bool res = tree->have_key(key, new_rid, nullptr);
      if (!res) {
        continue;
      }
      auto ok_rec = context_->tx_manager_->MVCCGetOKRecord(context_, tab_name_,
                                                           new_rid, rec);
      if (ok_rec == nullptr) {
        continue;
      }
      char *key2 = new char[len];
      SV::set_value(key2, ok_rec->data, index);
      if (memcmp(key, key2, index.col_tot_len) == 0) {
        delete[] key;
        delete[] key2;
        throw InternalError("insert error");
      }

      // if (tree->have_key(key, new_rid, nullptr)) {
      // delete[] key;
      // throw InternalError("insert error");
      // }
      // if (tree->have_key(key, new_rid, context_->txn_)) {
      //   delete[] key;
      //   throw InternalError("insert error");
      // }
      delete[] key2;
      delete[] key;
    }

    rid_ = fh_->get_insert_record_pos(context_);

    // auto queue = context_->lock_mgr_->get_lock_queue(context_, tab_name_,
    // rid_); auto &checktor = context_->lock_mgr_->deadlock_detector_; for
    // (auto one : queue) {
    //   if (!one.granted_) continue;
    //   if (context_->txn_->get_transaction_id() == one.txn_id_) {
    //     continue;
    //   }
    //   if (checktor.would_cause_deadlock(context_->txn_->get_transaction_id(),
    //                                     one.txn_id_)) {
    //     throw TransactionAbortException(context_->txn_->get_transaction_id(),
    //                                     AbortReason::DEADLOCK_PREVENTION);
    //   }
    //   checktor.add_wait_edge(context_->txn_->get_transaction_id(),
    //   one.txn_id_);
    // }

    auto &tx_manager = context_->tx_manager_;

    // 检查冲突
    if (tx_manager->MVCCCheckConfilct(context_, rid_, tab_name_)) {
      throw TransactionAbortException{context_->txn_->get_transaction_id(),
                                      AbortReason::UPGRADE_CONFLICT};
    }

    // // 检查dml之间的冲突
    // auto version_link_opt =
    //     context_->tx_manager_->GetVersionLink(tab_name_, rid_);
    // if ((version_link_opt.has_value() &&
    //      version_link_opt->prev_.prev_txn_ !=
    //          context_->txn_->get_transaction_id()) ||
    //     (!version_link_opt.has_value())) {
    //   for (int i = 0; i < context_->tx_manager_->del_conds_.size(); i++) {
    //     if (EC::compareConds(&rec, tab_.cols,
    //                          context_->tx_manager_->del_conds_[i])) {
    //       throw
    //       TransactionAbortException(context_->txn_->get_transaction_id(),
    //                                       AbortReason::UPGRADE_CONFLICT);
    //     }
    //   }

    //   for (int i = 0; i < context_->tx_manager_->update_conds_.size(); i++) {
    //     if (EC::compareConds(&rec, tab_.cols,
    //                          context_->tx_manager_->update_conds_[i])) {
    //       throw
    //       TransactionAbortException(context_->txn_->get_transaction_id(),
    //                                       AbortReason::UPGRADE_CONFLICT);
    //     }
    //   }
    // }

    auto res = context_->tx_manager_->get_contact_write_gap(
        context_->txn_->get_transaction_id());

    // 检查delete冲突
    for (auto one : res.del_conds_) {
      if (EC::compareConds(&rec, tab_.cols, one)) {
        throw TransactionAbortException(context_->txn_->get_transaction_id(),
                                        AbortReason::UPGRADE_CONFLICT);
      }
    }
    // // 检查update冲突
    // for (auto one : res.update_conds_) {
    //   if (EC::compareConds(&rec, tab_.cols, one)) {
    //     throw TransactionAbortException(context_->txn_->get_transaction_id(),
    //                                     AbortReason::UPGRADE_CONFLICT);
    //   }
    // }
    context_->lock_mgr_->lock_exclusive_on_record(context_, tab_name_, rid_);

    fh_->insert_record(rid_, rec.data);
    LU::solve_insert(context_, tab_name_, rid_, rec);

    // context_->tx_manager_->insert_values_.push_back({tab_, rec});

    context_->tx_manager_->add_insert_write_in_gap(
        context_->txn_->get_transaction_id(), {tab_, rec});
    // context_->lock_mgr_->lock_exclusive_on_record(context_, tab_name_, rid_);

    // Insert into index
    for (size_t i = 0; i < tab_.indexes.size(); ++i) {
      auto &index = tab_.indexes[i];
      auto *tree = sm_manager_->get_index_handle(index);
      int len = index.col_tot_len;
      char *key = new char[len];
      SV::set_value(key, &rec, index);
      tree->insert_entry(key, rid_, context_->txn_);
    }
    // Insert into record file

    rec.has_value = true;
    tx_manager->MVCCCreateUndoLog(context_, rid_, false, {}, rec, tab_name_,
                                  true);

    return nullptr;
  }
  Rid &rid() override { return rid_; }

  std::string getType() override { return "InsertExecutor"; };
};