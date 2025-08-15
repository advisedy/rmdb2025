#pragma once

#include <cassert>
#include <unordered_map>

#include "common/common.h"
#include "errors.h"
#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "executor_cond_help.h"
#include "index/ix.h"
#include "parser/ast.h"
#include "system/sm.h"

struct AggregateKey {
  std::vector<Value> group_bys;
};

struct AggregateValue {
  std::vector<Value> values;
  std::vector<Value> having_values;
};

struct AggregateKeyHash {
  std::size_t operator()(const AggregateKey &key) const {
    std::size_t hash = 0;
    for (const auto &value : key.group_bys) {
      switch (value.type) {
        case TYPE_INT: {
          hash ^= std::hash<int>()(value.int_val);
          break;
        }
        case TYPE_FLOAT: {
          hash ^= std::hash<float>()(value.float_val);
          break;
        }
        case TYPE_STRING: {
          hash ^= std::hash<std::string>()(value.str_val);
          break;
        }
      }
    }
    return hash;
  }
};

struct AggregateKeyEqual {
  bool operator()(const AggregateKey &lhs, const AggregateKey &rhs) const {
    return lhs.group_bys == rhs.group_bys;
  }
};

using AggType = ast::AggType;

class AggregateHashTable {
 public:
  AggregateHashTable(const std::vector<AggType> &agg_types,
                     const std::vector<Condition> &having_conds)
      : agg_types_(agg_types), having_conds_(having_conds) {}

  auto generateInitialAggregateValue(const AggregateValue &input)
      -> AggregateValue {
    std::vector<Value> values;
    std::vector<Value> having_values;
    for (std::size_t i = 0; i < agg_types_.size(); ++i) {
      switch (agg_types_[i]) {
        case AggType::COUNT: {
          Value v;
          v.set_int(1);
          v.init_raw(sizeof(int));
          values.emplace_back(v);
          break;
        }
        case AggType::MAX:
        case AggType::MIN:
        case AggType::SUM:
        case AggType::AVG:
          // 直接初始化为输入值
          values.emplace_back(input.values[i]);
          break;
        case AggType::NO:
          // 占位
          values.emplace_back();
          break;
        default:
          throw InternalError("Unexpected aggregate type！");
      }
    }

    for (std::size_t i = 0; i < having_conds_.size(); ++i) {
      switch (having_conds_[i].agg_type) {
        case AggType::COUNT: {
          Value v;
          v.init_int(1);
          having_values.emplace_back(v);
          break;
        }
        case AggType::MAX:
        case AggType::MIN:
        case AggType::SUM:
        case AggType::AVG:
          // 直接初始化为输入值
          having_values.emplace_back(input.having_values[i]);
          break;
        case AggType::NO:
        default:
          throw InternalError("Unexpected aggregate type！");
      }
    }

    return {values, having_values};
  }

  void combineAggregateValues(AggregateValue *result,
                              const AggregateValue &input) {
    for (std::size_t i = 0; i < agg_types_.size(); i++) {
      switch (agg_types_[i]) {
        case AggType::COUNT:
          //  写的有bug 暂不知道原因
          //  我是sb啊!没有加1都看不出来吗????!!!!
          {
            int val = result->values[i].int_val + 1;
            result->values[i].set_int(val);
            result->values[i].raw = nullptr;
            result->values[i].init_raw(sizeof(int));
            break;
          }
        case AggType::MAX: {
          auto &lhs = result->values[i];
          auto &rhs = input.values[i];
          if (EC::compare_value(lhs, rhs) < 0) {
            lhs = rhs;
          }
          break;
        }
        case AggType::MIN: {
          auto &lhs = result->values[i];
          const auto &rhs = input.values[i];
          if (EC::compare_value(lhs, rhs) > 0) {
            lhs = rhs;
          }
          break;
        }
        case AggType::SUM: {
          auto &lhs = result->values[i];
          const auto &rhs = input.values[i];
          AV::add(lhs, rhs);
          break;
        }
        case AggType::AVG: {
          auto &lhs = result->values[i];
          const auto &rhs = input.values[i];
          lhs.cnt++;
          AV::add(lhs, rhs);
          break;
        }
        case AggType::NO:
          break;
      }
    }

    for (std::size_t i = 0; i < having_conds_.size(); i++) {
      switch (having_conds_[i].agg_type) {
        case AggType::COUNT: {
          int val = result->having_values[i].int_val + 1;
          result->having_values[i].set_int(val);
          result->having_values[i].raw = nullptr;
          result->having_values[i].init_raw(sizeof(int));
          break;
        }
        case AggType::MAX: {
          auto &lhs = result->having_values[i];
          auto &rhs = input.having_values[i];
          if (EC::compare_value(lhs, rhs) < 0) {
            lhs = rhs;
          }
          break;
        }
        case AggType::MIN: {
          auto &lhs = result->having_values[i];
          const auto &rhs = input.having_values[i];
          if (EC::compare_value(lhs, rhs) > 0) {
            lhs = rhs;
          }
          break;
        }
        case AggType::SUM: {
          auto &lhs = result->having_values[i];
          const auto &rhs = input.having_values[i];
          AV::add(lhs, rhs);
          break;
        }
        case AggType::AVG: {
          auto &lhs = result->values[i];
          const auto &rhs = input.values[i];
          lhs.cnt++;
          AV::add(lhs, rhs);
          break;
        }
        case AggType::NO:
        default:
          throw InternalError("Unexpected aggregate type!");
      }
    }
  }

  void insertCombine(const AggregateKey &agg_key,
                     const AggregateValue &agg_val) {
    if (hash_table_.count(agg_key) == 0) {
      hash_table_.emplace(agg_key, generateInitialAggregateValue(agg_val));
    } else {
      combineAggregateValues(&hash_table_[agg_key], agg_val);
    }
  }

  void clear() { hash_table_.clear(); }

 public:
  std::unordered_map<AggregateKey, AggregateValue, AggregateKeyHash,
                     AggregateKeyEqual>
      hash_table_;
  const std::vector<AggType> &agg_types_;
  const std::vector<Condition> &having_conds_;
};

class AggregateHashTableCount {
 public:
  AggregateHashTableCount() = default;

  // void insert(const AggregateKey &agg_key) {
  //   if (hash_table_.count(agg_key) == 0) {
  //     hash_table_.emplace(agg_key, 1);
  //   } else {
  //     // combineAggregateValues(&hash_table_[agg_key]);
  //     hash_table_[agg_key] += 1;
  //   }
  // }
  void add() { hash_table_[0] += 1; }

  void clear() { hash_table_.clear(); }

 public:
  // std::unordered_map<AggregateKey, int, AggregateKeyHash, AggregateKeyEqual>
  // hash_table_;
  std::unordered_map<int, int> hash_table_;
};

class AggregateHashTableOne {
 public:
  AggregateHashTableOne() = default;

  // void insert(const AggregateKey &agg_key, const Value &one) {
  //   if (hash_table_.count(agg_key) == 0) {
  //     hash_table_.emplace(agg_key, one);
  //   } else {
  //     // combineAggregateValues(&hash_table_[agg_key]);
  //     // hash_table_[agg_key] += one;
  //     if (is_max_) hash_table_[agg_key].cmax(one);
  //     if (is_min_) hash_table_[agg_key].cmin(one);
  //     if (is_sum_) hash_table_[agg_key].cadd(one);
  //   }
  // }

  void add(const Value &one) {
    if (fl) {
      if (is_max_) hash_table_[0].cmax(one);
      if (is_min_) hash_table_[0].cmin(one);
      if (is_sum_) hash_table_[0].cadd(one);
    } else {
      hash_table_.emplace(0, one);
      fl = 1;
    }
    return;
    // if (hash_table_.count(0) == 0) {
    //   hash_table_.emplace(0, one);
    // } else {
    //   // combineAggregateValues(&hash_table_[agg_key]);
    //   // hash_table_[agg_key] += one;
    //   if (is_max_) hash_table_[0].cmax(one);
    //   if (is_min_) hash_table_[0].cmin(one);
    //   if (is_sum_) hash_table_[0].cadd(one);
    // }
  }

  void clear() {
    hash_table_.clear();
    is_max_ = false;
    is_min_ = false;
    is_sum_ = false;
    fl = 0;
  }

 public:
  // std::unordered_map<AggregateKey, Value, AggregateKeyHash,
  // AggregateKeyEqual>
  //     hash_table_;
  std::unordered_map<int, Value> hash_table_;
  bool is_max_{false};
  bool is_min_{false};
  bool is_sum_{false};
  bool fl = 0;
};

class AggregateExecutor : public AbstractExecutor {
 private:
  std::string tab_name_;              // 表的名称
  std::vector<Condition> conds_;      // scan的条件
  RmFileHandle *fh_;                  // 表的数据文件句柄
  std::vector<ColMeta> cols_;         // scan后生成的记录的字段
  size_t len_;                        // scan后生成的每条记录的长度
  std::vector<Condition> fed_conds_;  // 同conds_，两个字段相同
  Rid rid_;
  std::unique_ptr<RecScan> scan_;  // table_iterator
  SmManager *sm_manager_;
  std::unique_ptr<RmRecord> rm_record_{nullptr};
  std::unique_ptr<AbstractExecutor> prev_;
  std::vector<ColMeta> sel_cols_;
  std::vector<ColMeta> having_cols_;
  std::vector<AggType> agg_types_;
  std::vector<Condition> having_conds_;
  std::vector<ColMeta> group_bys_;

  AggregateHashTable ht_;
  AggregateHashTableCount ht_cnt_;
  AggregateHashTableOne ht_one_;
  // Value ht_one_;
  std::unordered_map<AggregateKey, AggregateValue, AggregateKeyHash,
                     AggregateKeyEqual>::iterator it_;

  // std::unordered_map<AggregateKey, int, AggregateKeyHash,
  //                    AggregateKeyEqual>::iterator cnt_it_;
  std::unordered_map<int, int>::iterator cnt_it_;
  std::unordered_map<int, Value>::iterator one_it_;
  bool has_group_col_{false};
  bool is_empty_table_{false};
  bool is_all_count{true};
  bool is_all_max{true};
  bool is_all_min{true};
  bool is_all_sum{true};
  bool is_one{false};

  void pre_work_all() {
    is_all_count = true;
    is_all_max = true;
    is_all_min = true;
    is_all_sum = true;
    for (std::size_t i = 0; i < sel_cols_.size(); ++i) {
      if ((agg_types_[i] != AggType::NO) && (agg_types_[i] != AggType::COUNT)) {
        is_all_count = false;
      }
      if ((agg_types_[i] != AggType::NO) && (agg_types_[i] != AggType::SUM)) {
        is_all_sum = false;
      }
      if ((agg_types_[i] != AggType::NO) && (agg_types_[i] != AggType::MAX)) {
        is_all_max = false;
      }
      if ((agg_types_[i] != AggType::NO) && (agg_types_[i] != AggType::MIN)) {
        is_all_min = false;
      }
    }
    for (auto &having_cond : having_conds_) {
      if ((having_cond.agg_type != AggType::NO) &&
          (having_cond.agg_type != AggType::COUNT)) {
        is_all_count = false;
      }
      if ((having_cond.agg_type != AggType::NO) &&
          (having_cond.agg_type != AggType::SUM)) {
        is_all_sum = false;
      }
      if ((having_cond.agg_type != AggType::NO) &&
          (having_cond.agg_type != AggType::MAX)) {
        is_all_max = false;
      }
      if ((having_cond.agg_type != AggType::NO) &&
          (having_cond.agg_type != AggType::MIN)) {
        is_all_min = false;
      }
    }
    if (is_all_max || is_all_min || is_all_sum)
      is_one = true;
    else
      is_one = false;

    //针对于数据一致性作优化，因为时间不是太充足了。
    //我们只去优化没有having，没有group by，select的col只有一个的那些查询
    if ((!having_conds_.empty()) || (has_group_col_) ||
        (sel_cols_.size() > 1)) {
      is_one = false;
      is_all_count = false;
    }

    if (is_one) {
      if (is_all_max) ht_one_.is_max_ = true;
      if (is_all_sum) ht_one_.is_sum_ = true;
      if (is_all_min) ht_one_.is_min_ = true;
    }
  }

 public:
  AggregateExecutor(std::unique_ptr<AbstractExecutor> prev,
                    const std::vector<TabCol> &sel_cols,
                    std::vector<AggType> agg_types,
                    const std::vector<TabCol> &group_bys,
                    std::vector<Condition> having_conds, Context *context)
      : prev_(std::move(prev)),
        agg_types_(std::move(agg_types)),
        having_conds_(std::move(having_conds)),
        ht_(agg_types_, having_conds_) {
    // seq 的所有列
    cols_ = prev_->cols();

    // 用来判断是否全部都是count的，如果是的话，我们可以进行优化
    is_all_count = true;

    // 记得先清 0
    len_ = 0;
    for (std::size_t i = 0; i < sel_cols.size(); ++i) {
      auto &sel_col = sel_cols[i];

      has_group_col_ |= (agg_types_[i] == AggType::NO);
      if (agg_types_[i] == AggType::COUNT && sel_col.tab_name.empty() &&
          sel_col.col_name.empty()) {
        // 占位
        sel_cols_.emplace_back();
        sel_cols_.back().type = TYPE_INT;
        sel_cols_.back().len = sizeof(int);

        sel_cols_.back().offset = sizeof(int);
      } else {
        sel_cols_.emplace_back(*get_col(cols_, sel_col));
        // count 输出整数，需要改变列类型和偏移量
        if (agg_types_[i] == AggType::COUNT &&
            sel_cols_.back().type != TYPE_INT) {
          sel_cols_.back().type = TYPE_INT;
          sel_cols_.back().len = sizeof(int);
        }

        if (agg_types_[i] == AggType::AVG &&
            sel_cols_.back().type != TYPE_FLOAT) {
          sel_cols_.back().use_last_type = true;
          sel_cols_.back().last_type = sel_cols_.back().type;
          sel_cols_.back().type = TYPE_FLOAT;
          sel_cols_.back().len = sizeof(float);
        }
      }
      len_ += sel_cols_.back().len;
    }

    for (auto &having_cond : having_conds_) {
      if (having_cond.agg_type == AggType::COUNT &&
          having_cond.lhs_col.tab_name.empty() &&
          having_cond.lhs_col.col_name.empty()) {
        having_cols_.emplace_back();
        having_cols_.back().type = TYPE_INT;
        having_cols_.back().len = sizeof(int);
      } else {
        having_cols_.emplace_back(*get_col(cols_, having_cond.lhs_col));
        if (having_cond.agg_type == AggType::COUNT &&
            having_cols_.back().type != TYPE_INT) {
          having_cols_.back().type = TYPE_INT;
          having_cols_.back().len = sizeof(int);
        }
        if (having_cond.agg_type == AggType::AVG &&
            having_cols_.back().type != TYPE_FLOAT) {
          having_cols_.back().type = TYPE_FLOAT;
          having_cols_.back().len = sizeof(float);
        }
      }
    }

    for (auto &group_by : group_bys) {
      group_bys_.emplace_back(*get_col(cols_, group_by));
    }

    context_ = context;
    ht_.clear();
    ht_cnt_.clear();
    ht_one_.clear();
    pre_work_all();
  }

  void beginTuple() override {
    // 用来判断是否全部都是count的，如果是的话，我们可以进行优化
    ht_cnt_.clear();
    ht_one_.clear();
    pre_work_all();
    is_empty_table_ = false;

    // is_all_count = false;
    // 如果全部都是count的话，我们可以优化一下，hash_table里面存的是变
    // 量，直接+1去记录数量就好了，不需要再弄成Value那种

    if (is_all_count) {
      // std::cout << "全是count\n";
      // std::vector<Value> keys(0);
      // keys.clear();
      prev_->beginTuple();
      while (!prev_->is_end()) {
        rm_record_ = prev_->Next();

        // ht_cnt_.insert({keys});
        ht_cnt_.add();

        prev_->nextTuple();
      }

      int offset = 0;
      for (auto &sel_col : sel_cols_) {
        sel_col.offset = offset;
        offset += sel_col.len;
      }
      // std::cout << "here\n";
      cnt_it_ = ht_cnt_.hash_table_.begin();

      cnt_it_ = ht_cnt_.hash_table_.begin();
      if (cnt_it_ == ht_cnt_.hash_table_.end()) {
        if (!group_bys_.empty()) {
          return;
        }
        is_empty_table_ = true;
      }

      while (cnt_it_ != ht_cnt_.hash_table_.end()) {
        bool is_ok = true;
        for (auto &cond : having_conds_) {
          Value val;
          val.init_int(cnt_it_->second);
          if ((!EC::compare_value_cond(val, cond.rhs_val, cond))) {
            is_ok = false;
            break;
          }
        }
        if (is_ok) {
          break;
        }
        ++cnt_it_;
      }

      return;
    }

    if (is_one) {
      std::vector<Value> keys(0);
      prev_->beginTuple();
      while (!prev_->is_end()) {
        keys.clear();
        rm_record_ = prev_->Next();

        // 获取 select 里面的聚合值
        // 这里面的大小是1
        for (std::size_t i = 0; i < agg_types_.size(); ++i) {
          switch (agg_types_[i]) {
            case AggType::MAX:
            case AggType::MIN:
            case AggType::SUM: {
              Value v;
              if (sel_cols_[i].type == TYPE_INT) {
                const int a = *reinterpret_cast<const int *>(
                    rm_record_->data + sel_cols_[i].offset);
                v.set_int(a);
              } else if (sel_cols_[i].type == TYPE_FLOAT) {
                const float a = *reinterpret_cast<const float *>(
                    rm_record_->data + sel_cols_[i].offset);
                v.set_float(a);
              } else {
                assert(0);
              }
              ht_one_.add(v);
              break;
            }
            case AggType::NO:
              break;
            default:
              throw InternalError("Unexpected aggregate type！");
          }
        }

        prev_->nextTuple();
      }

      int offset = 0;
      for (auto &sel_col : sel_cols_) {
        sel_col.offset = offset;
        offset += sel_col.len;
      }
      // std::cout << "here\n";

      one_it_ = ht_one_.hash_table_.begin();
      if (one_it_ == ht_one_.hash_table_.end()) {
        if (!group_bys_.empty()) {
          return;
        }
        is_empty_table_ = true;
      }

      while (one_it_ != ht_one_.hash_table_.end()) {
        bool is_ok = true;
        if (is_ok) {
          break;
        }
        ++one_it_;
      }

      return;
    }
    ht_.clear();
    is_empty_table_ = false;
    prev_->beginTuple();

    std::vector<Value> keys(group_bys_.size());
    std::vector<Value> values(agg_types_.size());
    std::vector<Value> having_values(having_conds_.size());

    while (!prev_->is_end()) {
      keys.clear();
      values.clear();
      having_values.clear();

      rm_record_ = prev_->Next();
      for (auto &group_by : group_bys_) {
        keys.emplace_back();
        if (group_by.type == TYPE_INT) {
          const int a = *reinterpret_cast<const int *>(rm_record_->data +
                                                       group_by.offset);
          keys.back().set_int(a);
        } else if (group_by.type == TYPE_FLOAT) {
          const float a = *reinterpret_cast<const float *>(rm_record_->data +
                                                           group_by.offset);
          keys.back().set_float(a);
        } else if (group_by.type == TYPE_STRING) {
          std::string s(rm_record_->data + group_by.offset, group_by.len);
          keys.back().set_str(s);
        } else {
          throw InternalError("Unexpected data type！");
        }

        keys.back().init_raw(group_by.len);
      }

      // 获取 select 里面的聚合值
      for (std::size_t i = 0; i < agg_types_.size(); ++i) {
        switch (agg_types_[i]) {
          case AggType::COUNT: {
            Value v;
            v.set_int(1);
            v.init_raw(sizeof(int));
            values.emplace_back(v);
            break;
          }
          case AggType::AVG: {
            Value v;
            // 这里开了一个lasttype去专门记录一下type是否有没有转换过
            // 如果转换过，就代表我们的AVG遇到了int类型的东西
            // 思路很丑，但是能AC就是好思路

            // 另外，虽然sizeof(int)和sizeof(float)的大小一样，
            // 但是如果用强制转换的话还是会出现问题，所以我们需要分类讨论一下
            if (!sel_cols_[i].use_last_type) {
              //   Value v;
              if (sel_cols_[i].type == TYPE_INT) {
                const int a = *reinterpret_cast<const int *>(
                    rm_record_->data + sel_cols_[i].offset);
                v.set_int(a);
              } else if (sel_cols_[i].type == TYPE_FLOAT) {
                const float a = *reinterpret_cast<const float *>(
                    rm_record_->data + sel_cols_[i].offset);
                v.set_float(a);
              } else if (sel_cols_[i].type == TYPE_STRING) {
                std::string s(rm_record_->data + sel_cols_[i].offset,
                              sel_cols_[i].len);
                v.set_str(s);
              }
            } else {
              // 需要特殊处理，此刻之前的类型一定是int
              int a = *reinterpret_cast<int *>(rm_record_->data +
                                               sel_cols_[i].offset);
              float aa = a;
              v.set_float(aa);
            }
            v.init_raw(sel_cols_[i].len);
            values.emplace_back(v);
            break;
          }
          case AggType::MAX:
          case AggType::MIN:
          case AggType::SUM: {
            Value v;
            if (sel_cols_[i].type == TYPE_INT) {
              const int a = *reinterpret_cast<const int *>(rm_record_->data +
                                                           sel_cols_[i].offset);
              v.set_int(a);
            } else if (sel_cols_[i].type == TYPE_FLOAT) {
              const float a = *reinterpret_cast<const float *>(
                  rm_record_->data + sel_cols_[i].offset);
              v.set_float(a);
            } else if (sel_cols_[i].type == TYPE_STRING) {
              std::string s(rm_record_->data + sel_cols_[i].offset,
                            sel_cols_[i].len);
              v.set_str(s);
            }
            v.init_raw(sel_cols_[i].len);
            values.emplace_back(v);
            break;
          }
          case AggType::NO:
            values.emplace_back();
            break;
          default:
            throw InternalError("Unexpected aggregate type！");
        }
      }

      // 获取 having 里面的聚合值
      for (std::size_t i = 0; i < having_conds_.size(); ++i) {
        switch (having_conds_[i].agg_type) {
          case AggType::COUNT: {
            Value v;
            v.set_int(1);
            v.init_raw(sizeof(int));
            having_values.emplace_back(v);
            break;
          }
          case AggType::AVG:
          case AggType::MAX:
          case AggType::MIN:
          case AggType::SUM: {
            Value v;
            if (having_cols_[i].type == TYPE_INT) {
              const int a = *reinterpret_cast<const int *>(
                  rm_record_->data + having_cols_[i].offset);
              v.set_int(a);
            } else if (having_cols_[i].type == TYPE_FLOAT) {
              const float a = *reinterpret_cast<const float *>(
                  rm_record_->data + having_cols_[i].offset);
              v.set_float(a);
            } else if (having_cols_[i].type == TYPE_STRING) {
              std::string s(rm_record_->data + having_cols_[i].offset,
                            having_cols_[i].len);
              v.set_str(s);
            }
            v.init_raw(having_cols_[i].len);
            having_values.emplace_back(v);
            break;
          }
          case AggType::NO:
          default:
            throw InternalError("Unexpected aggregate type！");
        }
      }

      ht_.insertCombine({keys}, {values, having_values});
      prev_->nextTuple();
    }

    int offset = 0;
    for (auto &sel_col : sel_cols_) {
      sel_col.offset = offset;
      offset += sel_col.len;
    }

    it_ = ht_.hash_table_.begin();
    if (it_ == ht_.hash_table_.end()) {
      if (!group_bys_.empty()) {
        return;
      }
      is_empty_table_ = true;
    }

    while (it_ != ht_.hash_table_.end()) {
      std::size_t i = 0;
      for (; i < it_->second.having_values.size(); ++i) {
        if (!EC::compare_value_cond(it_->second.having_values[i],
                                    having_conds_[i].rhs_val,
                                    having_conds_[i])) {
          break;
        }
      }
      if (i == having_conds_.size()) {
        break;
      }
      ++it_;
    }
  }

  void nextTuple() override {
    if (is_empty_table_) {
      is_empty_table_ = false;
      return;
    }
    if (is_end()) {
      return;
    }
    if (is_all_count) {
      ++cnt_it_;
      while (cnt_it_ != ht_cnt_.hash_table_.end()) {
        bool is_ok = true;
        if (is_ok) {
          break;
        }
        ++cnt_it_;
      }
      return;
    }

    if (is_one) {
      ++one_it_;
      while (one_it_ != ht_one_.hash_table_.end()) {
        bool is_ok = true;
        if (is_ok) {
          break;
        }
        ++one_it_;
      }
      return;
    }

    ++it_;
    while (it_ != ht_.hash_table_.end()) {
      std::size_t i = 0;
      for (; i < it_->second.having_values.size(); ++i) {
        if (!EC::compare_value_cond(it_->second.having_values[i],
                                    having_conds_[i].rhs_val,
                                    having_conds_[i])) {
          break;
        }
      }
      if (i == having_conds_.size()) {
        break;
      }
      ++it_;
    }
  }
  // select ol_o_id, COUNT(ol_o_id) as count_ol_o_id from order_line group by
  // ol_o_id;
  std::unique_ptr<RmRecord> Next() override {
    auto record = std::make_unique<RmRecord>(len_);

    // count 输出 0，其他输出空
    if (is_empty_table_) {
      int offset = 0;
      for (std::size_t i = 0; i < agg_types_.size(); ++i) {
        switch (agg_types_[i]) {
          case AggType::COUNT: {
            int zero = 0;
            memcpy(record->data + offset, &zero, sizeof(int));
            offset += sizeof(int);
            break;
          }
          case AggType::AVG:
          case AggType::MAX:
          case AggType::MIN:
          case AggType::SUM: {
            // 为了输出空改为字符串类型，原来 len 不变
            sel_cols_[i].type = TYPE_STRING;
            std::string s;
            memcpy(record->data + offset, s.c_str(), sel_cols_[i].len);
            offset += sel_cols_[i].len;
            break;
          }
          case AggType::NO:
          default:
            throw InternalError("Unexpected aggregate type！");
        }
      }
      return std::move(record);
    }

    if (is_all_count) {
      std::cout << "hece next\n";
      int offset = 0;

      for (std::size_t i = 0; i < agg_types_.size(); ++i) {
        // 这里面只会有NO和COUNT两种类型
        if (agg_types_[i] == AggType::NO) {
          continue;
        }
        assert(agg_types_[i] == AggType::COUNT);
        Value value;
        value.init_int(cnt_it_->second);
        memcpy(record->data + offset, &value.int_val, sel_cols_[i].len);
        offset += sel_cols_[i].len;
      }

      return std::move(record);
    }

    if (is_one) {
      // std::cout << "use is_one\n";
      int offset = 0;
      for (std::size_t i = 0; i < agg_types_.size(); ++i) {
        if (agg_types_[i] == AggType::NO) {
          continue;
        }
        auto &value = one_it_->second;
        value.init_raw(sel_cols_[i].len);
        memcpy(record->data + offset, value.raw->data, sel_cols_[i].len);
        offset += sel_cols_[i].len;
      }

      return std::move(record);
    }

    int offset = 0;

    // 先生成左 key 右 value 的形式，具体列顺序由投影算子执行

    // 8.16 0:55 才发现这个bug一直都没有修复
    // 投影算子并没有进行修改，而是直接执行了我焯，竟然一直都没有报过错吗我嘞个豆
    if (has_group_col_) {
      for (std::size_t i = 0; i < group_bys_.size(); ++i) {
        auto &key = it_->first.group_bys[i];
        memcpy(record->data + offset, key.raw->data, group_bys_[i].len);
        offset += group_bys_[i].len;
      }
    }

    for (std::size_t i = 0; i < agg_types_.size(); ++i) {
      // 要注意，如果出现了非聚合的列，那么一定要出现在group by里
      if (agg_types_[i] == AggType::NO) {
        continue;
      }
      auto &value = it_->second.values[i];
      if (agg_types_[i] == AggType::COUNT) {
        memcpy(record->data + offset, &value.int_val, sel_cols_[i].len);
      } else if (agg_types_[i] == AggType::AVG) {
        // 这里只考虑了求平均值的列一定会是float类型的，后续处理BUG
        // 处理了，需要处理列还会有int的类型的情况，一个测试点里有涉及这个
        float tot_val = value.float_val * 1.0 / value.cnt;

        memcpy(record->data + offset, &tot_val, sizeof(float));

      } else {
        memcpy(record->data + offset, value.raw->data, sel_cols_[i].len);
      }
      offset += sel_cols_[i].len;
    }

    return std::move(record);
  }

  Rid &rid() override { return rid_; }

  bool is_end() const {
    if (is_empty_table_) {
      return false;
    }
    if (is_all_count) {
      return cnt_it_ == ht_cnt_.hash_table_.end();
    }
    if (is_one) {
      return one_it_ == ht_one_.hash_table_.end();
    }
    return it_ == ht_.hash_table_.end();
  }

  const std::vector<ColMeta> &cols() const override { return sel_cols_; }

  size_t tupleLen() const override { return len_; }

  std::string getType() override { return "AggregateExecutor"; }

  std::string dfs() override { return prev_->getType(); }

  bool is_error() override { return false; }
};
