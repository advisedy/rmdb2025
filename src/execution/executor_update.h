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

class UpdateExecutor : public AbstractExecutor {
 private:
  TabMeta tab_;
  std::vector<Condition> conds_;
  RmFileHandle *fh_;
  std::vector<Rid> rids_;
  std::string tab_name_;
  std::vector<SetClause> set_clauses_;
  SmManager *sm_manager_;

  void apply(RmRecord *record) {
    for (auto &one : set_clauses_) {
      const ColMeta *col_meta = nullptr;
      for (auto &col : tab_.cols) {
        if (col.name == one.lhs.col_name) {
          col_meta = &col;
          break;
        }
      }
      assert(col_meta != nullptr);

      // 7.28新添加的，用于实现update自己的命令
      if (one.is_update_self_ > 0) {
        Value val;
        if (col_meta->type == ColType::TYPE_INT) {
          int sum = 0;
          memcpy(&sum, record->data + col_meta->offset, col_meta->len);
          switch (one.is_update_self_) {
            case 1: {
              sum += one.rhs.int_val;
              break;
            }
            case 2: {
              sum -= one.rhs.int_val;
              break;
            }
            case 3: {
              sum *= one.rhs.int_val;
              break;
            }
            case 4: {
              sum /= one.rhs.int_val;
              break;
            }
            default: {
              assert(0);
            }
          }

          Value val;
          val.set_int(sum);
          val.init_raw(sizeof(int));
          memcpy(record->data + col_meta->offset, val.raw->data, col_meta->len);
        } else if (col_meta->type == ColType::TYPE_FLOAT) {
          float sum = 0;
          memcpy(&sum, record->data + col_meta->offset, col_meta->len);
          if (one.rhs.type == ColType::TYPE_INT) {
            switch (one.is_update_self_) {
              case 1: {
                sum += one.rhs.int_val;
                break;
              }
              case 2: {
                sum -= one.rhs.int_val;
                break;
              }
              case 3: {
                sum *= one.rhs.int_val;
                break;
              }
              case 4: {
                sum /= one.rhs.int_val;
                break;
              }
              default: {
                assert(0);
              }
            }
          } else {
            switch (one.is_update_self_) {
              case 1: {
                sum += one.rhs.float_val;
                break;
              }
              case 2: {
                sum -= one.rhs.float_val;
                break;
              }
              case 3: {
                sum *= one.rhs.float_val;
                break;
              }
              case 4: {
                sum = sum / one.rhs.float_val;
                break;
              }
              default: {
                assert(0);
              }
            }
          }

          Value val;
          val.set_float(sum);
          val.init_raw(sizeof(float));
          memcpy(record->data + col_meta->offset, val.raw->data, col_meta->len);
        } else {
          // 说明update自己的时候是string类型的，应该不太可能
          assert(0);
        }
        continue;
      }

      if (one.rhs.type != col_meta->type) {
        // 如果当前列是float，但是one的rhs是int类型
        Value val;
        val.set_float(one.rhs.int_val);
        val.init_raw(sizeof(float));
        memcpy(record->data + col_meta->offset, val.raw->data, col_meta->len);
      } else {
        memcpy(record->data + col_meta->offset, one.rhs.raw->data,
               col_meta->len);
      }
    }
  }

 public:
  UpdateExecutor(SmManager *sm_manager, const std::string &tab_name,
                 std::vector<SetClause> set_clauses,
                 std::vector<Condition> conds, std::vector<Rid> rids,
                 Context *context) {
    sm_manager_ = sm_manager;
    tab_name_ = tab_name;
    set_clauses_ = set_clauses;
    tab_ = sm_manager_->db_.get_table(tab_name);
    fh_ = sm_manager_->fhs_.at(tab_name).get();
    conds_ = conds;
    rids_ = rids;
    context_ = context;

    // // X 锁
    // if (tab_.indexes.empty() && context_ != nullptr) {
    //   context_->lock_mgr_->lock_exclusive_on_table(context_->txn_,
    //                                                fh_->GetFd());
    // }
  }
  std::unique_ptr<RmRecord> Next() override {
    for (auto &rid : rids_) {
      auto record = fh_->get_record(rid, context_);
      auto new_record = std::make_unique<RmRecord>(record->size);
      new_record->SetData(record->data);
      apply(new_record.get());

      // 检测key是否已经存在
      for (size_t i = 0; i < tab_.indexes.size(); i++) {
        IndexMeta index = tab_.indexes[i];
        auto *tree = sm_manager_->get_index_handle(index);
        int len = index.col_tot_len;
        char *key = new char[len];
        SV::set_value(key, new_record.get(), index);
        Rid new_rid;
        // bool res = tree->have_key(key, new_rid, nullptr);
        bool res = tree->have_key(key, new_rid, context_->txn_);

        if (!res) {
          continue;
        }
        auto ok_rec = context_->tx_manager_->MVCCGetOKRecord(
            context_, tab_name_, new_rid, *record);
        if (ok_rec == nullptr) {
          continue;
        }
        char *key2 = new char[len];
        SV::set_value(key2, ok_rec->data, index);
        if ((memcmp(key, key2, index.col_tot_len) == 0) && (new_rid != rid)) {
          delete[] key;
          delete[] key2;
          throw InternalError("update error");
        }

        // if (tree->have_key(key, new_rid, nullptr)) {
        // delete[] key;
        // throw InternalError("insert error");
        // }
        // if (tree->have_key(key, new_rid, context_->txn_)) {
        //   delete[] key;
        //   throw InternalError("insert error");
        // }
        delete[] key;
        delete[] key2;
        continue;

        if (res && (new_rid != rid)) {
          delete[] key;
          throw InternalError("update error");
        }
        delete[] key;
      }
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

      auto tx_manager = context_->tx_manager_;

      if (tx_manager->MVCCCheckConfilct(context_, rid, tab_name_)) {
        throw TransactionAbortException{context_->txn_->get_transaction_id(),
                                        AbortReason::UPGRADE_CONFLICT};
      }

      // 如果没有版本链（就代表这个记录是已经被持久化写到数据库的
      // 或者是这个版本链的第一个undolink不是自己搞的

      // auto version_link_opt =
      //     context_->tx_manager_->GetVersionLink(tab_name_, rid);
      // if ((version_link_opt.has_value() &&
      //      version_link_opt->prev_.prev_txn_ !=
      //          context_->txn_->get_transaction_id() &&
      //      version_link_opt->in_progress_) ||
      //     (!version_link_opt.has_value())) {
      //   // 检查 delete 冲突
      //   for (int i = 0; i < context_->tx_manager_->del_conds_.size(); i++) {
      //     if (EC::compareConds(new_record.get(), tab_.cols,
      //                          context_->tx_manager_->del_conds_[i])) {
      //       throw TransactionAbortException(
      //           context_->txn_->get_transaction_id(),
      //           AbortReason::UPGRADE_CONFLICT);
      //     }
      //   }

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

      // auto res = context_->tx_manager_->get_contact_write_gap(
      //     context_->txn_->get_transaction_id());
      //
      // // 检查delete冲突
      // for (auto one : res.del_conds_) {
      //   if (EC::compareConds(record, tab_.cols, one)) {
      //     throw
      //     TransactionAbortException(context_->txn_->get_transaction_id(),
      //                                     AbortReason::UPGRADE_CONFLICT);
      //   }
      // }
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
      // 先写log再改页
      LU::solve_update(context_, tab_name_, rid, *record, *new_record);
      fh_->update_record(rid, new_record->data, context_);
      if (context_ != nullptr && context_->txn_ != nullptr) {
        fh_->set_page_lsn(rid.page_no, context_->txn_->get_prev_lsn());
      }
      // context_->lock_mgr_->unlock(context_, tab_name_, rid);

      for (auto one : conds_) {
        //   context_->tx_manager_->update_conds_.push_back(one);
        tx_manager->add_update_write_in_gap(
            context_->txn_->get_transaction_id(), one);
      }

      for (auto &index : tab_.indexes) {
        auto *tree = sm_manager_->get_index_handle(index);
        int len = index.col_tot_len;
        // char *key = new char[len];
        char *new_key = new char[len];
        // SV::set_value(key, record.get(), index);
        SV::set_value(new_key, new_record.get(), index);
        // tree->delete_entry(key, nullptr);
        tree->insert_entry(new_key, rid, context_->txn_);
        // delete[] key;
        delete[] new_key;
      }

      tx_manager->MVCCCreateUndoLog(context_, rid, false, {}, *new_record,
                                    tab_name_, false, *record);
    }
    return nullptr;
  }

  Rid &rid() override { return _abstract_rid; }
};