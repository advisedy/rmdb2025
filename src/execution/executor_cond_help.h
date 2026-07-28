#pragma once

#include <optional>

#include "common/common.h"
#include "common/context.h"
#include "defs.h"
#include "errors.h"
#include "record/rm_defs.h"
// #include "system/sm_manager.h"
#include "storage/page.h"
#include "system/sm_meta.h"

class ExeCom {
 private:
  // static int compare_strings(const char *a, int len_a, const char *b,
  //                            int len_b) {
  //   int min_len = len_a < len_b ? len_a : len_b;
  //   int result = memcmp(a, b, min_len);
  //   if (result != 0) {
  //     return result;
  //   }
  //   if (len_a < len_b) {
  //     return -1;
  //   } else if (len_a > len_b) {
  //     return 1;
  //   } else {
  //     return 0;
  //   }
  // }

 public:
  // 目前的col_meta知道了，cond也知道了，来判断出来record是否可以
  static bool cmp_cond(const std::unique_ptr<RmRecord> &record,
                       ColMeta col_meta, ColMeta col_meta2,
                       const Condition &cond) {
    // RmRecord l_record = *record;
    // Condition r_cond = cond;
    // int l_offset = col_meta.offset;
    // return false;

    // 如果右边是一个val的话
    if (cond.is_rhs_val) {
      // 得到col_meta对应的值，然后进行比较
      char *lhs_data = record->data + col_meta.offset;
      char *rhs_data = cond.rhs_val.raw->data;

      Value l_v, r_v;
      // int data_size = col_meta.len;
      // int data_size2 = col_meta.len;
      ColType data_type = col_meta.type;
      // 解决int与float的比较问题
      if (cond.rhs_val.type != col_meta.type) {
        // data_size = sizeof(float);
        // data_type = ColType::TYPE_FLOAT;
        if (col_meta.type == ColType::TYPE_INT) {
          // 将record的value转化成float
          int a;
          memcpy(&a, lhs_data, sizeof(int));
          // int a = *reinterpret_cast<const int *>(lhs_data);
          l_v.set_float(a);
          l_v.init_raw(sizeof(float));
          lhs_data = l_v.raw->data;
        } else if (col_meta.type == ColType::TYPE_FLOAT) {
          // 将cond的value转化成float
          int b;
          memcpy(&b, rhs_data, sizeof(int));
          r_v.set_float(b);
          r_v.init_raw(sizeof(float));
          rhs_data = r_v.raw->data;
        }
      }

      // if (col_meta.type == ColType::TYPE_STRING) {
      //   data_size = strlen(lhs_data);
      //   data_size2 = strlen(rhs_data);
      // }

      //   char *lhs_data = record->data + col_meta.offset;
      //   char *rhs_data = cond.rhs_val.raw->data;
      //   std::cout << "81283123asda2***\n";
      int cmp = compare(lhs_data, rhs_data, data_type, col_meta.len);
      switch (cond.op) {
        case OP_EQ:
          return cmp == 0;
        case OP_NE:
          return cmp != 0;
        case OP_LT:
          return cmp < 0;
        case OP_GT:
          return cmp > 0;
        case OP_LE:
          return cmp <= 0;
        case OP_GE:
          return cmp >= 0;
        default:
          throw InternalError("Unexpected op type!");
      }
    } else {
      // 如果右边是一个col的话
      // TODO
      // 得到col_meta对应的值，和cond对应的列，然后找到cond对应的列的值，然后进行比较

      char *lhs_data = record->data + col_meta.offset;
      char *rhs_data = record->data + col_meta2.offset;
      int data_size = col_meta.len;
      int data_size2 = col_meta.len;
      ColType data_type = col_meta.type;
      Value l_v, r_v;

      // 解决int与float的比较问题
      if (col_meta2.type != col_meta.type) {
        data_size = sizeof(float);
        data_type = ColType::TYPE_FLOAT;
        if (col_meta.type == ColType::TYPE_INT) {
          // 将左侧的value转化成float
          int a;
          memcpy(&a, lhs_data, sizeof(int));
          l_v.set_float(a);
          l_v.init_raw(sizeof(float));
          lhs_data = l_v.raw->data;
        } else if (col_meta.type == ColType::TYPE_FLOAT) {
          // 将右侧的value转化成float
          int b;
          memcpy(&b, rhs_data, sizeof(int));
          r_v.set_float(b);
          r_v.init_raw(sizeof(float));
          rhs_data = r_v.raw->data;
        }
      }

      // if (col_meta.type == ColType::TYPE_STRING) {
      //   data_size = strlen(lhs_data);
      //   data_size2 = strlen(rhs_data);
      // }
      //   if (lhs_data == nullptr) {
      //     std::cout << "L" << std::endl;
      //   }
      //   if (rhs_data == nullptr) {
      //     std::cout << "R\n";
      //   }
      int cmp = compare(lhs_data, rhs_data, data_type, col_meta.len);
      switch (cond.op) {
        case OP_EQ:
          return cmp == 0;
        case OP_NE:
          return cmp != 0;
        case OP_LT:
          return cmp < 0;
        case OP_GT:
          return cmp > 0;
        case OP_LE:
          return cmp <= 0;
        case OP_GE:
          return cmp >= 0;
        default:
          throw InternalError("Unexpected op type!");
      }
    }

    return false;
  }
  // 目前的col_meta知道了，cond也知道了，来判断出来record是否可以
  static bool cmp_cond(const RmRecord *record, ColMeta col_meta,
                       ColMeta col_meta2, const Condition &cond) {
    // RmRecord l_record = *record;
    // Condition r_cond = cond;
    // int l_offset = col_meta.offset;
    // return false;

    // 如果右边是一个val的话
    if (cond.is_rhs_val) {
      // 得到col_meta对应的值，然后进行比较
      char *lhs_data = record->data + col_meta.offset;
      char *rhs_data = cond.rhs_val.raw->data;

      Value l_v, r_v;
      // int data_size = col_meta.len;
      // int data_size2 = col_meta.len;
      ColType data_type = col_meta.type;
      // 解决int与float的比较问题
      if (cond.rhs_val.type != col_meta.type) {
        // data_size = sizeof(float);
        // data_type = ColType::TYPE_FLOAT;
        if (col_meta.type == ColType::TYPE_INT) {
          // 将record的value转化成float
          int a;
          memcpy(&a, lhs_data, sizeof(int));
          // int a = *reinterpret_cast<const int *>(lhs_data);
          l_v.set_float(a);
          l_v.init_raw(sizeof(float));
          lhs_data = l_v.raw->data;
        } else if (col_meta.type == ColType::TYPE_FLOAT) {
          // 将cond的value转化成float
          int b;
          memcpy(&b, rhs_data, sizeof(int));
          r_v.set_float(b);
          r_v.init_raw(sizeof(float));
          rhs_data = r_v.raw->data;
        }
      }

      // if (col_meta.type == ColType::TYPE_STRING) {
      //   data_size = strlen(lhs_data);
      //   data_size2 = strlen(rhs_data);
      // }

      //   char *lhs_data = record->data + col_meta.offset;
      //   char *rhs_data = cond.rhs_val.raw->data;
      //   std::cout << "81283123asda2***\n";
      int cmp = compare(lhs_data, rhs_data, data_type, col_meta.len);
      switch (cond.op) {
        case OP_EQ:
          return cmp == 0;
        case OP_NE:
          return cmp != 0;
        case OP_LT:
          return cmp < 0;
        case OP_GT:
          return cmp > 0;
        case OP_LE:
          return cmp <= 0;
        case OP_GE:
          return cmp >= 0;
        default:
          throw InternalError("Unexpected op type!");
      }
    } else {
      // 如果右边是一个col的话
      // TODO
      // 得到col_meta对应的值，和cond对应的列，然后找到cond对应的列的值，然后进行比较

      char *lhs_data = record->data + col_meta.offset;
      char *rhs_data = record->data + col_meta2.offset;
      int data_size = col_meta.len;
      int data_size2 = col_meta.len;
      ColType data_type = col_meta.type;
      Value l_v, r_v;

      // 解决int与float的比较问题
      if (col_meta2.type != col_meta.type) {
        data_size = sizeof(float);
        data_type = ColType::TYPE_FLOAT;
        if (col_meta.type == ColType::TYPE_INT) {
          // 将左侧的value转化成float
          int a;
          memcpy(&a, lhs_data, sizeof(int));
          l_v.set_float(a);
          l_v.init_raw(sizeof(float));
          lhs_data = l_v.raw->data;
        } else if (col_meta.type == ColType::TYPE_FLOAT) {
          // 将右侧的value转化成float
          int b;
          memcpy(&b, rhs_data, sizeof(int));
          r_v.set_float(b);
          r_v.init_raw(sizeof(float));
          rhs_data = r_v.raw->data;
        }
      }

      // if (col_meta.type == ColType::TYPE_STRING) {
      //   data_size = strlen(lhs_data);
      //   data_size2 = strlen(rhs_data);
      // }
      //   if (lhs_data == nullptr) {
      //     std::cout << "L" << std::endl;
      //   }
      //   if (rhs_data == nullptr) {
      //     std::cout << "R\n";
      //   }
      int cmp = compare(lhs_data, rhs_data, data_type, col_meta.len);
      switch (cond.op) {
        case OP_EQ:
          return cmp == 0;
        case OP_NE:
          return cmp != 0;
        case OP_LT:
          return cmp < 0;
        case OP_GT:
          return cmp > 0;
        case OP_LE:
          return cmp <= 0;
        case OP_GE:
          return cmp >= 0;
        default:
          throw InternalError("Unexpected op type!");
      }
    }

    return false;
  }
  static ColMeta findCol(const std::string &tab_name, const std::string &name,
                         const std::vector<ColMeta> &cols) {
    for (size_t i = 0; i < cols.size(); i++) {
      if (cols[i].name != name && !name.empty()) {
        continue;
      }
      if (cols[i].tab_name != tab_name && !tab_name.empty()) {
        continue;
      }
      return cols[i];
    }
    ColMeta tmp;
    tmp.name = "other_one_one";
    return tmp;
  }

 public:
  // a>b返回1，=返回0，<返回-1
  static int compare(const char *a, const char *b, ColType col_type,
                     int col_len) {
    switch (col_type) {
      case TYPE_INT: {
        // const int ai = *reinterpret_cast<const int *>(a);
        // const int bi = *reinterpret_cast<const int *>(b);
        int ai, bi;
        memcpy(&ai, a, sizeof(int));
        memcpy(&bi, b, sizeof(int));
        // std::cout << ai << " " << bi << " " << (ai > bi) - (ai < bi)
        //           << std::endl;
        return (ai > bi) - (ai < bi);
      }
      case TYPE_FLOAT: {
        // const float af = *reinterpret_cast<const float *>(a);
        // const float bf = *reinterpret_cast<const float *>(b);
        float af, bf;
        memcpy(&af, a, sizeof(float));
        memcpy(&bf, b, sizeof(float));
        // std::cout << af << " " << bf << " " << (af > bf) - (af < bf)
        //           << std::endl;
        return (af > bf) - (af < bf);
      }
      case TYPE_STRING:
        // std::cout << "WHAT!?" << std::endl;
        // return memcmp(a, b, col_len);
        return memcmp(a, b, col_len);

      default:
        throw InternalError("Unexpected data type!");
    }
  }

  // 默认a和b的类型一样，进行比较
  static int compare_value(const Value &a, const Value &b) {
    if (a.type != b.type) {
      throw InternalError("compare_value a type != b type");
    }
    return compare(a.raw->data, b.raw->data, a.str_val.size(), a.type);
  }

  // 判断是否满足单个谓词条件
  static bool compare_value_cond(const Value &l_rec, const Value &r_rec,
                                 const Condition &cond) {
    if (l_rec.type != r_rec.type) {
      throw IncompatibleTypeError(coltype2str(l_rec.type),
                                  coltype2str(r_rec.type));
    }
    // if (l_rec.type == TYPE_INT) {
    //   memcpy(l_rec.raw->data, &l_rec.int_val, sizeof(int));
    // }

    int cmp = compare_value(l_rec, r_rec);
    switch (cond.op) {
      case OP_EQ:
        return cmp == 0;
      case OP_NE:
        return cmp != 0;
      case OP_LT:
        return cmp < 0;
      case OP_GT:
        return cmp > 0;
      case OP_LE:
        return cmp <= 0;
      case OP_GE:
        return cmp >= 0;
      default:
        throw InternalError("Unexpected op type！");
    }
  }

  static int compare(const char *a, const char *b, int col_len,
                     ColType col_type) {
    switch (col_type) {
      case TYPE_INT: {
        // const int ai = *reinterpret_cast<const int *>(a);
        // const int bi = *reinterpret_cast<const int *>(b);
        int ai, bi;
        memcpy(&ai, a, sizeof(int));
        memcpy(&bi, b, sizeof(int));
        // std::cout << ai << " " << bi << " " << (ai > bi) - (ai < bi)
        //           << std::endl;
        return (ai > bi) - (ai < bi);
      }
      case TYPE_FLOAT: {
        // const float af = *reinterpret_cast<const float *>(a);
        // const float bf = *reinterpret_cast<const float *>(b);
        float af, bf;
        memcpy(&af, a, sizeof(float));
        memcpy(&bf, b, sizeof(float));
        // std::cout << af << " " << bf << " " << (af > bf) - (af < bf)
        //           << std::endl;
        return (af > bf) - (af < bf);
      }
      case TYPE_STRING:
        // std::cout << "WHAT!?" << std::endl;
        // return memcmp(a, b, col_len);
        return memcmp(a, b, col_len);

      default:
        throw InternalError("Unexpected data type!");
    }
  }
  // 传递record，cols，conds去判断这个record是否可以
  // 传递的是当前的record，还有当前record都拥有的cols，还有conds
  static bool compareConds(const std::unique_ptr<RmRecord> &record,
                           const std::vector<ColMeta> &cols,
                           std::vector<Condition> &conds) {
    if (record == nullptr) {
      return false;
    }
    for (size_t i = 0; i < conds.size(); i++) {
      Condition &cond = conds[i];

      // cond的左边的列
      ColMeta c1 = findCol(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
      if (cond.is_rhs_val) {
        if (!cmp_cond(record, c1, {}, cond)) {
          return false;
        }
      } else {
        ColMeta c2 =
            findCol(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
        if (!cmp_cond(record, c1, c2, cond)) {
          return false;
        }
      }
    }
    return true;
  }

  // 传递record，cols，conds去判断这个record是否可以
  // 传递的是当前的record，还有当前record都拥有的cols，还有conds
  static bool compareConds(const std::unique_ptr<RmRecord> &record,
                           const std::vector<ColMeta> &cols, Condition cond) {
    // for (size_t i = 0; i < conds.size(); i++) {
    // Condition &cond = conds[i];

    // cond的左边的列
    ColMeta c1 = findCol(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
    if (c1.name == "other_one_one") {
      return false;
    }
    if (cond.is_rhs_val) {
      if (!cmp_cond(record, c1, {}, cond)) {
        return false;
      }
    } else {
      ColMeta c2 = findCol(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
      if (!cmp_cond(record, c1, c2, cond)) {
        return false;
      }
    }
    // }
    return true;
  }

  // 传递record，cols，conds去判断这个record是否可以
  // 传递的是当前的record，还有当前record都拥有的cols，还有conds
  static bool compareConds(const RmRecord *record,
                           const std::vector<ColMeta> &cols,
                           std::vector<Condition> &conds) {
    for (size_t i = 0; i < conds.size(); i++) {
      Condition &cond = conds[i];

      // cond的左边的列
      ColMeta c1 = findCol(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
      if (cond.is_rhs_val) {
        if (!cmp_cond(record, c1, {}, cond)) {
          return false;
        }
      } else {
        ColMeta c2 =
            findCol(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
        if (!cmp_cond(record, c1, c2, cond)) {
          return false;
        }
      }
    }
    return true;
  }

  // 传递record，cols，conds去判断这个record是否可以
  // 传递的是当前的record，还有当前record都拥有的cols，还有conds
  static bool compareConds(const RmRecord *record,
                           const std::vector<ColMeta> &cols, Condition cond) {
    // for (size_t i = 0; i < conds.size(); i++) {
    // Condition &cond = conds[i];

    // cond的左边的列
    ColMeta c1 = findCol(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
    if (c1.name == "other_one_one") {
      return false;
    }
    if (cond.is_rhs_val) {
      if (!cmp_cond(record, c1, {}, cond)) {
        return false;
      }
    } else {
      ColMeta c2 = findCol(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
      if (!cmp_cond(record, c1, c2, cond)) {
        return false;
      }
    }
    // }
    return true;
  }

  // rd1是l，rd2是r,cols需要包括两个record拼起来之后的cols，里面的offset需要处理好
  static bool compareConds2(const std::unique_ptr<RmRecord> &rd1,
                            const std::unique_ptr<RmRecord> &rd2,
                            const std::vector<ColMeta> &cols,
                            std::vector<Condition> conds) {
    // return true;
    if (rd1 == nullptr && rd2 == nullptr) {
      return false;
    }
    for (size_t i = 0; i < conds.size(); i++) {
      Condition &cond = conds[i];

      ColMeta c1 = findCol(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
      assert(c1.name != "other_one_one");
      int len = 0;
      if (rd1 && rd1->size) len += rd1->size;
      if (rd2 && rd2->size) len += rd2->size;
      auto record = std::make_unique<RmRecord>(len);

      if (rd1 && rd1->size) {
        memcpy(record->data, rd1->data, rd1->size);
      }
      if (rd2 && rd2->size) {
        memcpy(record->data + rd1->size, rd2->data, rd2->size);
      }

      if (cond.is_rhs_val) {
        if (!cmp_cond(record, c1, {}, cond)) {
          return false;
        }
      } else {
        ColMeta c2 =
            findCol(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
        assert(c2.name != "other_one_one");
        if (!cmp_cond(record, c1, c2, cond)) {
          return false;
        }
      }
    }

    return true;
  }
};

using EC = ExeCom;

class SetValue {
  static constexpr int mmin_int = INT32_MIN;

  static constexpr int mmax_int = INT32_MAX;

  static constexpr float mmin_float = __FLT_MIN__;
  static constexpr float mmax_float = __FLT_MAX__;

  static constexpr int mmin_c = 0;
  static constexpr int mmax_c = 255;

 public:
  static void set_min(char *key, int pos, const std::vector<Condition> &conds,
                      const std::vector<ColMeta> &cols) {
    int off = 0;
    for (int i = 0; i < pos; i++) {
      const auto &cond = conds[i];
      assert(cond.is_rhs_val);
      assert(cond.rhs_val.raw != nullptr);
      memcpy(key + off, cond.rhs_val.raw->data, cond.rhs_val.raw->size);
      off += cond.rhs_val.raw->size;
    }
    for (int i = pos; i < cols.size(); i++) {
      const auto &col = cols[i];
      if (col.type == TYPE_INT) {
        memcpy(key + off, &mmin_int, sizeof(int));
      } else if (col.type == TYPE_FLOAT) {
        memcpy(key + off, &mmin_float, sizeof(float));
      } else if (col.type == TYPE_STRING) {
        memset(key + off, mmin_c, col.len);
      }
      off += col.len;
    }
  }

  static void set_max(char *&key, int pos, const std::vector<Condition> &conds,
                      const std::vector<ColMeta> &cols) {
    int off = 0;
    for (int i = 0; i < pos; i++) {
      const auto &cond = conds[i];
      memcpy(key + off, cond.rhs_val.raw->data, cond.rhs_val.raw->size);
      off += cond.rhs_val.raw->size;
    }
    for (int i = pos; i < cols.size(); i++) {
      const auto &col = cols[i];
      if (col.type == TYPE_INT) {
        memcpy(key + off, &mmax_int, sizeof(int));
      } else if (col.type == TYPE_FLOAT) {
        memcpy(key + off, &mmax_float, sizeof(float));
      } else if (col.type == TYPE_STRING) {
        memset(key + off, mmax_c, col.len);
      }
      off += col.len;
    }
  }

  static void set_value(char *key, const RmRecord *record,
                        const IndexMeta &index) {
    int off = 0;

    for (auto &col : index.cols) {
      memcpy(key + off, record->data + col.offset, col.len);
      off += col.len;
    }
  }

  static void set_value(char *key, const char *record, const IndexMeta &index) {
    int off = 0;

    for (auto &col : index.cols) {
      memcpy(key + off, record + col.offset, col.len);
      off += col.len;
    }
  }
};

using SV = SetValue;

class LogUpdate {
 public:
  /**
   * 将这个InsertLog填入事务里的writeset里，方便进行回溯。
   * WriteRecord只是用来进行操作的恢复。
   *
   * 而别的wal日志（什么begin的，commit的，abotr的)只是单纯的记录作用，给人看的而已，用于数据恢复。
   * 对于要实现MVCC这种并发操作，没有什么作用。
   * @param context_
   * @param tab_name_
   * @param rid_
   * @param rec
   */
  static void solve_insert(Context *context_, std::string tab_name_, Rid rid_,
                           RmRecord rec) {
    if (context_ != nullptr && context_->txn_ != nullptr) {
      // if (context_->txn_->get_txn_mode()) {
      auto *write_record =
          new WriteRecord(WType::INSERT_TUPLE, tab_name_, rid_, rec);
      context_->txn_->append_write_record(write_record);
      // }
      // wal日志
      InsertLogRecord *insert_log = new InsertLogRecord(
          context_->txn_->get_transaction_id(), rec, rid_, tab_name_);
      insert_log->prev_lsn_ = context_->txn_->get_prev_lsn();
      lsn_t lsn = context_->log_mgr_->add_log_to_buffer(insert_log);
      context_->txn_->set_prev_lsn(lsn);
      delete insert_log;
    }
  }
  static void solve_delete(Context *context_, const std::string &tab_name_,
                           Rid &rid, RmRecord &record) {
    if (context_ != nullptr && context_->txn_ != nullptr) {
      // if (context_->txn_->get_txn_mode()) {
      auto *write_record =
          new WriteRecord(WType::DELETE_TUPLE, tab_name_, rid, record);
      context_->txn_->append_write_record(write_record);
      // }
      DeleteLogRecord *delete_log = new DeleteLogRecord(
          context_->txn_->get_transaction_id(), record, rid, tab_name_);
      delete_log->prev_lsn_ = context_->txn_->get_prev_lsn();
      lsn_t lsn = context_->log_mgr_->add_log_to_buffer(delete_log);
      context_->txn_->set_prev_lsn(lsn);
      delete delete_log;
    }
  }
  static void solve_update(Context *context_, const std::string &tab_name_,
                           Rid &rid, RmRecord &record, RmRecord &new_record) {
    if (context_ != nullptr && context_->txn_ != nullptr) {
      // if (context_->txn_->get_txn_mode()) {
      auto *write_record = new WriteRecord(WType::UPDATE_TUPLE, tab_name_, rid,
                                           record, new_record);
      context_->txn_->append_write_record(write_record);
      // }
      UpdateLogRecord *update_log =
          new UpdateLogRecord(context_->txn_->get_transaction_id(), record,
                              new_record, rid, tab_name_);

      update_log->prev_lsn_ = context_->txn_->get_prev_lsn();
      lsn_t lsn = context_->log_mgr_->add_log_to_buffer(update_log);
      context_->txn_->set_prev_lsn(lsn);
      delete update_log;
    }
  }
};

using LU = LogUpdate;

class GetValue {
 public:
  static Value get_value(const std::unique_ptr<RmRecord> &record, size_t offset,
                         ColType col_type) {
    const char *buf = record->data + offset;
    Value val;
    switch (col_type) {
      case TYPE_INT: {
        int a = *reinterpret_cast<const int *>(buf);
        val.set_int(a);
        val.init_raw(sizeof(int));
        return val;
      }
      case TYPE_FLOAT: {
        float a = *reinterpret_cast<const float *>(buf);
        val.set_float(a);
        val.init_raw(sizeof(float));
        return val;
      }
      case TYPE_STRING: {
        std::string a(buf, strnlen(buf, 512));  // 假设最大字符串长度为256
        val.set_str(a);
        val.init_raw(a.size());
        return val;
      }
      default:
        throw InternalError("GV::get_value : type error");
    }
    throw InternalError("GV::get_value : type error");
    return val;
  }

  static Value get_value(const RmRecord &record, size_t offset,
                         ColType col_type) {
    const char *buf = record.data + offset;
    Value val;
    switch (col_type) {
      case TYPE_INT: {
        int a = *reinterpret_cast<const int *>(buf);
        val.set_int(a);
        val.init_raw(sizeof(int));
        return val;
      }
      case TYPE_FLOAT: {
        float a = *reinterpret_cast<const float *>(buf);
        val.set_float(a);
        val.init_raw(sizeof(float));
        return val;
      }
      case TYPE_STRING: {
        std::string a(buf, strnlen(buf, 512));  // 假设最大字符串长度为256
        val.set_str(a);
        val.init_raw(a.size());
        return val;
      }
      default:
        throw InternalError("GV::get_value : type error");
    }
    throw InternalError("GV::get_value : type error");
    return val;
  }
};

using GV = GetValue;

class AboutValue {
 public:
  static inline void add(Value &a, const Value &b) {
    switch (a.type) {
      case TYPE_INT: {
        const int ai = a.int_val;
        const int bi = b.int_val;
        const int res = ai + bi;
        a.set_int(res);
        a.raw = nullptr;
        a.init_raw(sizeof(int));
        break;
      }
      case TYPE_FLOAT: {
        const float ai = a.float_val;
        const float bi = b.float_val;
        const float res = ai + bi;
        a.set_float(res);
        a.raw = nullptr;
        a.init_raw(sizeof(float));
        break;
      }
      case TYPE_STRING:
      default:
        throw InternalError("Unexpected data type to add!");
    }
  }
};

using AV = AboutValue;

// class Other {

//  public:
//   void SetRecFromValues(const std::vector<Value> values)
// };

//////////////////////////////////////////////////////////////////////
/// 以下是一些函数
///
///
///
///

// class SmManager;

// std::optional<PageId> get_pageId(SmManager *sm_manager, const std::string
// &tab_name, const Rid &rid) {
//   auto it = sm_manager->fhs_.find(tab_name);
//   if (it == sm_manager->fhs_.end()) {
//     return std::nullopt;
//   }
//   auto &file_handle = it->second;
//
//   return PageId{file_handle->GetFd(), rid.page_no};
// }
