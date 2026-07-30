#pragma once

#include <cstring>
#include <vector>

#include "common/common.h"
#include "defs.h"
#include "execution/executor_cond_help.h"
#include "record/rm_defs.h"
#include "system/sm_meta.h"

/**
 * 扫描谓词加速（dingyu fliter 风格）：
 * - 构造时绑定列 offset/type/len 与常量 rhs
 * - 评估时 __builtin_prefetch 数据列，避免每行 findCol 字符串查找
 */
class ScanFilter {
 public:
  struct BoundCond {
    int lhs_offset;
    int lhs_len;
    ColType lhs_type;
    CompOp op;
    bool is_rhs_val;
    char *rhs_data;  // 指向 Condition 内 raw，不拥有
    ColType rhs_type;
    int rhs_offset;  // !is_rhs_val
    int rhs_len;
    ColType rhs_col_type;
  };

  ScanFilter() = default;

  static ColMeta find_col(const std::string &tab_name, const std::string &name,
                          const std::vector<ColMeta> &cols) {
    for (const auto &c : cols) {
      if (!name.empty() && c.name != name) continue;
      if (!tab_name.empty() && c.tab_name != tab_name) continue;
      return c;
    }
    ColMeta tmp;
    tmp.name = "other_one_one";
    tmp.offset = 0;
    tmp.len = 0;
    tmp.type = TYPE_INT;
    return tmp;
  }

  ScanFilter(const std::vector<Condition> &conds,
             const std::vector<ColMeta> &cols) {
    bound_.reserve(conds.size());
    for (const auto &cond : conds) {
      BoundCond b{};
      ColMeta c1 = find_col(cond.lhs_col.tab_name, cond.lhs_col.col_name, cols);
      b.lhs_offset = c1.offset;
      b.lhs_len = c1.len;
      b.lhs_type = c1.type;
      b.op = cond.op;
      b.is_rhs_val = cond.is_rhs_val;
      if (cond.is_rhs_val) {
        b.rhs_data = cond.rhs_val.raw ? cond.rhs_val.raw->data : nullptr;
        b.rhs_type = cond.rhs_val.type;
        b.rhs_offset = 0;
        b.rhs_len = 0;
        b.rhs_col_type = cond.rhs_val.type;
      } else {
        ColMeta c2 =
            find_col(cond.rhs_col.tab_name, cond.rhs_col.col_name, cols);
        b.rhs_data = nullptr;
        b.rhs_type = c2.type;
        b.rhs_offset = c2.offset;
        b.rhs_len = c2.len;
        b.rhs_col_type = c2.type;
      }
      bound_.push_back(b);
    }
  }

  bool empty() const { return bound_.empty(); }

  bool match_data(char *base) const {
    if (base == nullptr) return false;
    if (bound_.empty()) return true;
    for (const auto &b : bound_) {
      __builtin_prefetch(base + b.lhs_offset);
      char *lhs = base + b.lhs_offset;
      char *rhs;
      ColType rhs_tp;
      if (b.is_rhs_val) {
        rhs = b.rhs_data;
        rhs_tp = b.rhs_type;
        if (rhs == nullptr) return false;
      } else {
        __builtin_prefetch(base + b.rhs_offset);
        rhs = base + b.rhs_offset;
        rhs_tp = b.rhs_col_type;
      }
      int cmp = compare_typed(lhs, rhs, b.lhs_type, rhs_tp, b.lhs_len);
      if (!op_ok(cmp, b.op)) return false;
    }
    return true;
  }

  bool match(const RmRecord *record) const {
    if (record == nullptr) return false;
    return match_data(record->data);
  }

  bool match(const std::unique_ptr<RmRecord> &record) const {
    return match(record.get());
  }

 private:
  std::vector<BoundCond> bound_;

  static bool op_ok(int cmp, CompOp op) {
    switch (op) {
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
        return false;
    }
  }

  static int compare_typed(char *left, char *right, ColType lt, ColType rt,
                           int len) {
    if (lt == TYPE_INT && rt == TYPE_INT) {
      int a = *reinterpret_cast<int *>(left);
      int b = *reinterpret_cast<int *>(right);
      return (a > b) - (a < b);
    }
    if (lt == TYPE_FLOAT && rt == TYPE_FLOAT) {
      float a = *reinterpret_cast<float *>(left);
      float b = *reinterpret_cast<float *>(right);
      return (a > b) - (a < b);
    }
    if (lt == TYPE_INT && rt == TYPE_FLOAT) {
      float a = static_cast<float>(*reinterpret_cast<int *>(left));
      float b = *reinterpret_cast<float *>(right);
      return (a > b) - (a < b);
    }
    if (lt == TYPE_FLOAT && rt == TYPE_INT) {
      float a = *reinterpret_cast<float *>(left);
      float b = static_cast<float>(*reinterpret_cast<int *>(right));
      return (a > b) - (a < b);
    }
    // string / fallback
    return memcmp(left, right, len);
  }
};
