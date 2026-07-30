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

#include <cassert>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "defs.h"
// #include "gmock/gmock.h"
#include "parser/ast.h"
#include "record/rm_defs.h"

struct TabCol {
  std::string tab_name;
  std::string col_name;
  std::string other_name;
  friend bool operator<(const TabCol &x, const TabCol &y) {
    return std::make_pair(x.tab_name, x.col_name) <
           std::make_pair(y.tab_name, y.col_name);
  }
};

struct Value {
  ColType type;  // type of value
  union {
    int int_val;      // int value
    float float_val;  // float value
  };
  std::string str_val;  // string value
  int cnt = 1;
  std::shared_ptr<RmRecord> raw;  // raw record buffer
  int param_idx = -1;             // SQL literal position for plan cache binding

  void set_int(int int_val_) {
    type = TYPE_INT;
    int_val = int_val_;
  }

  void init_int(int int_val_) {
    set_int(int_val_);
    init_raw(sizeof(int));
  }

  void set_float(float float_val_) {
    type = TYPE_FLOAT;
    float_val = float_val_;
  }

  void init_float(float float_val_) {
    set_float(float_val_);
    init_raw(sizeof(float));
  }

  void set_str(std::string str_val_) {
    type = TYPE_STRING;
    str_val = std::move(str_val_);
  }

  void init_str(std::string str_val_) {
    set_str(str_val_);
    init_raw(str_val_.size());
  }

  // 将val的值写到rmrecord里
  void init_raw(int len) {
    assert(raw == nullptr);
    raw = std::make_shared<RmRecord>(len);
    if (type == TYPE_INT) {
      assert(len == sizeof(int));
      *(int *)(raw->data) = int_val;
    } else if (type == TYPE_FLOAT) {
      assert(len == sizeof(float));
      *(float *)(raw->data) = float_val;
    } else if (type == TYPE_STRING) {
      if (len < (int)str_val.size()) {
        throw StringOverflowError();
      }
      memset(raw->data, 0, len);
      memcpy(raw->data, str_val.c_str(), str_val.size());
    }
  }

  bool operator==(const Value &other) const {
    if (type != other.type) return false;
    switch (type) {
      case TYPE_INT:
        return int_val == other.int_val;
      case TYPE_FLOAT:
        return float_val == other.float_val;
      case TYPE_STRING:
        return str_val == other.str_val;
      default:
        return false;
    }
  }

  bool operator!=(const Value &other) const {
    if (type != other.type) return true;
    switch (type) {
      case TYPE_INT:
        return int_val != other.int_val;
      case TYPE_FLOAT:
        return float_val != other.float_val;
      case TYPE_STRING:
        return str_val != other.str_val;
      default:
        return true;
    }
  }

  bool operator<(const Value &other) const {
    // if (type != other.type) return false;
    assert(type == other.type);
    switch (type) {
      case TYPE_INT:
        return int_val < other.int_val;
      case TYPE_FLOAT:
        return float_val < other.float_val;
      case TYPE_STRING:
        return str_val < other.str_val;
      default:
        assert(0);
    }
  }

  bool operator>(const Value &other) const {
    assert(type == other.type);
    // if (type != other.type) return true;
    switch (type) {
      case TYPE_INT:
        return int_val > other.int_val;
      case TYPE_FLOAT:
        return float_val > other.float_val;
      case TYPE_STRING:
        return str_val > other.str_val;
      default:
        assert(0);
    }
  }

  void cadd(const Value &other) {
    assert(type == other.type);
    assert(type != TYPE_STRING);
    if (type == TYPE_INT) {
      int_val += other.int_val;
    } else if (type == TYPE_FLOAT) {
      float_val += other.float_val;
    }
  }

  void cmax(const Value &other) {
    assert(type == other.type);
    assert(type != TYPE_STRING);
    if (type == TYPE_INT) {
      int_val = std::max(int_val, other.int_val);
    } else if (type == TYPE_FLOAT) {
      float_val = std::max(float_val, other.float_val);
    }
  }

  void cmin(const Value &other) {
    assert(type == other.type);
    assert(type != TYPE_STRING);
    if (type == TYPE_INT) {
      int_val = std::min(int_val, other.int_val);
    } else if (type == TYPE_FLOAT) {
      float_val = std::min(float_val, other.float_val);
    }
  }
};

enum CompOp { OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE };

struct Condition {
  TabCol lhs_col;   // left-hand side column
  CompOp op;        // comparison operator
  bool is_rhs_val;  // true if right-hand side is a value (not a column)
  TabCol rhs_col;   // right-hand side column
  Value rhs_val;    // right-hand side value
  ast::AggType agg_type;
};

struct SetClause {
  TabCol lhs;
  Value rhs;
  int is_update_self_{0};
};

/*
struct Condition {
    TabCol lhs_col;   // 左侧比较列
    CompOp op;        // 比较操作符
    bool is_rhs_val;  // 右侧是否为值（true）或列（false）
    TabCol rhs_col;   // 右侧比较列（当is_rhs_val=false时使用）
    Value rhs_val;    // 右侧值（当is_rhs_val=true时使用）
};


*/
