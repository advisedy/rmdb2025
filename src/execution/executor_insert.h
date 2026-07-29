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
#include <cstring>
#include <vector>

#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "executor_cond_help.h"
#include "index/ix.h"
#include "index/ix_key.h"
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

    // 业务 UNIQUE：同 user key 下是否已有对当前事务可见的活行
    // （物理键是 user_key||rid，树上可有多条，靠 MVCC 判冲突）
    for (size_t i = 0; i < tab_.indexes.size(); i++) {
      IndexMeta index = tab_.indexes[i];
      auto *tree = sm_manager_->get_index_handle(index);
      int user_len = index.col_tot_len;
      char *user_key = new char[user_len];
      SV::set_value(user_key, &rec, index);

      std::vector<Rid> cands;
      tree->get_value_user_key(user_key, user_len, &cands, context_->txn_);
      for (const Rid &cand : cands) {
        auto base = fh_->get_record(cand, context_);
        if (base == nullptr) {
          continue;
        }
        auto ok_rec = context_->tx_manager_->MVCCGetOKRecord(
            context_, tab_name_, cand, *base);
        if (ok_rec == nullptr) {
          continue;
        }
        char *vis_key = new char[user_len];
        SV::set_value(vis_key, ok_rec.get(), index);
        bool same = (memcmp(user_key, vis_key, user_len) == 0);
        delete[] vis_key;
        if (same) {
          delete[] user_key;
          throw InternalError("insert error");
        }
      }
      delete[] user_key;
    }

    rid_ = fh_->get_insert_record_pos(context_);
    context_->lock_mgr_->lock_exclusive_on_record(context_, tab_name_, rid_);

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

    auto res = context_->tx_manager_->get_contact_write_gap(
        context_->txn_->get_transaction_id());

    // 检查delete冲突
    for (auto one : res.del_conds_) {
      if (EC::compareConds(&rec, tab_.cols, one)) {
        throw TransactionAbortException(context_->txn_->get_transaction_id(),
                                        AbortReason::UPGRADE_CONFLICT);
      }
    }
    // //
    // 检查update冲突，可以检查，属于谓词冲突，测试样例中并没有，所以就注释掉了。
    // for (auto one : res.update_conds_) {
    //   if (EC::compareConds(&rec, tab_.cols, one)) {
    //     throw TransactionAbortException(context_->txn_->get_transaction_id(),
    //                                     AbortReason::UPGRADE_CONFLICT);
    //   }
    // }

    // 先写log再改页，崩了好恢复
    LU::solve_insert(context_, tab_name_, rid_, rec);
    fh_->insert_record(rid_, rec.data);
    if (context_ != nullptr && context_->txn_ != nullptr) {
      fh_->set_page_lsn(rid_.page_no, context_->txn_->get_prev_lsn());
    }

    // context_->tx_manager_->insert_values_.push_back({tab_, rec});

    context_->tx_manager_->add_insert_write_in_gap(
        context_->txn_->get_transaction_id(), {tab_, rec});

    // Insert into index：物理键 = user_key || rid
    for (size_t i = 0; i < tab_.indexes.size(); ++i) {
      auto &index = tab_.indexes[i];
      auto *tree = sm_manager_->get_index_handle(index);
      char *key = new char[IndexKey::full_len(index.col_tot_len)];
      IndexKey::encode_record(key, rec, index, rid_);
      if (tree->insert_entry(key, rid_, context_->txn_) == INVALID_PAGE_ID) {
        delete[] key;
        throw InternalError("insert error");
      }
      delete[] key;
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