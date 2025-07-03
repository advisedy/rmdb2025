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

  // 把record的值赋给key
  void set_value(char *key, RmRecord *record, IndexMeta &index) {
    int off = 0;
    for (auto &col : index.cols) {
      memcpy(key + off, record->data + col.offset, col.len);
      off += col.len;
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
        auto ix_manager = sm_manager_->get_ix_manager();
        auto ix_name = ix_manager->get_index_name(tab_name_, index.cols);
        auto *tree = sm_manager_->ihs_.at(ix_name).get();

        int len = index.col_tot_len;
        char *key = new char[len];
        int off = 0;
        for (size_t i = 0; i < index.col_num; i++) {
          memcpy(key + off, new_record->data + index.cols[i].offset,
                 index.cols[i].len);
          off += index.cols[i].len;
        }
        Rid new_rid;
        bool res = tree->have_key(key, new_rid, context_->txn_);
        if (res && (new_rid != rid)) {
          delete[] key;
          throw InternalError("update error");
        }
        delete[] key;
      }

      for (auto &index : tab_.indexes) {
        auto ix_manager = sm_manager_->get_ix_manager();
        auto ix_name = ix_manager->get_index_name(tab_name_, index.cols);
        auto *tree = sm_manager_->ihs_.at(ix_name).get();
        int len = index.col_tot_len;
        char *key = new char[len];
        char *new_key = new char[len];
        set_value(key, record.get(), index);
        set_value(new_key, new_record.get(), index);
        tree->delete_entry(key, context_->txn_);
        tree->insert_entry(new_key, rid, context_->txn_);
        delete[] key;
        delete[] new_key;
      }

      fh_->update_record(rid, new_record->data, context_);
      // auto write_record =
      //     new WriteRecord(WType::UPDATE_TUPLE, tab_name_, rid, *record);
      // context_->txn_->append_write_record(write_record);
    }
    return nullptr;
  }

  Rid &rid() override { return _abstract_rid; }
};