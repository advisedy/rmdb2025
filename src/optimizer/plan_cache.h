/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan
PSL v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY
KIND, EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE. See the
Mulan PSL v2 for more details. */

#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "optimizer/plan.h"

class SqlPlanCache {
 public:
  explicit SqlPlanCache(size_t max_entries = 256) : max_entries_(max_entries) {}

  std::optional<std::shared_ptr<Plan>> Get(const std::string &sql) {
    auto normalized = Normalize(sql);
    if (!normalized.cacheable) {
      return std::nullopt;
    }

    std::shared_ptr<Plan> cached_plan;
    size_t param_count = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = cache_.find(normalized.key);
      if (it == cache_.end()) {
        return std::nullopt;
      }
      cached_plan = it->second.plan;
      param_count = it->second.param_count;
    }

    if (normalized.literals.size() != param_count) {
      return std::nullopt;
    }

    auto plan = ClonePlan(cached_plan);
    if (plan == nullptr) {
      return std::nullopt;
    }
    if (!BindPlan(plan, normalized.literals)) {
      return std::nullopt;
    }
    return plan;
  }

  void Put(const std::string &sql, const std::shared_ptr<Plan> &plan) {
    if (!CanCachePlan(plan)) {
      return;
    }

    auto normalized = Normalize(sql);
    if (!normalized.cacheable) {
      return;
    }

    const size_t param_count = CountParams(plan);
    if (normalized.literals.size() != param_count) {
      return;
    }

    auto plan_copy = ClonePlan(plan);
    if (plan_copy == nullptr) {
      return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (cache_.size() >= max_entries_ && cache_.count(normalized.key) == 0) {
      cache_.erase(cache_.begin());
    }
    cache_[normalized.key] = Entry{std::move(plan_copy), param_count};
  }

  void Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_.clear();
  }

  static bool InvalidatesCache(const std::shared_ptr<Plan> &plan) {
    return std::dynamic_pointer_cast<DDLPlan>(plan) != nullptr ||
           std::dynamic_pointer_cast<SetKnobPlan>(plan) != nullptr;
  }

 private:
  enum class LiteralType { Int, Float, String };

  struct Literal {
    LiteralType type;
    std::string text;
  };

  struct NormalizedSql {
    bool cacheable = false;
    std::string key;
    std::vector<Literal> literals;
  };

  struct Entry {
    std::shared_ptr<Plan> plan;
    size_t param_count;
  };

  size_t max_entries_;
  std::mutex mutex_;
  std::unordered_map<std::string, Entry> cache_;

  static bool IsIdentStart(unsigned char c) {
    return std::isalpha(c) != 0;
  }

  static bool IsIdentBody(unsigned char c) {
    return std::isalnum(c) != 0 || c == '_';
  }

  static bool IsCacheableVerb(const std::string &verb) {
    static const std::vector<std::string> cacheable = {
        "SELECT",   "INSERT", "UPDATE", "DELETE", "BEGIN",
        "COMMIT",   "ABORT",  "ROLLBACK", "HELP",  "SHOW",
        "DESC"};
    return std::find(cacheable.begin(), cacheable.end(), verb) !=
           cacheable.end();
  }

  static std::string ToUpper(std::string s) {
    for (auto &c : s) {
      c = static_cast<char>(
          std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
  }

  static void AppendSpace(std::string &key) {
    if (!key.empty() && key.back() != ' ') {
      key.push_back(' ');
    }
  }

  static void AppendToken(std::string &key, const std::string &token) {
    if (key.empty()) {
      key.append(token);
      return;
    }
    if (key.back() == ' ') {
      key.append(token);
      return;
    }
    key.append(token);
  }

  static NormalizedSql Normalize(const std::string &sql) {
    NormalizedSql result;
    std::string first_word;
    bool skip_limit_literal = false;

    for (size_t i = 0; i < sql.size();) {
      unsigned char c = static_cast<unsigned char>(sql[i]);
      if (c == '\0') {
        break;
      }

      if (std::isspace(c) != 0) {
        AppendSpace(result.key);
        ++i;
        continue;
      }

      if (sql[i] == '\'') {
        size_t j = i + 1;
        while (j < sql.size() && sql[j] != '\'') {
          ++j;
        }
        std::string value =
            j < sql.size() ? sql.substr(i + 1, j - i - 1) : sql.substr(i + 1);
        AppendToken(result.key, "?s");
        result.literals.push_back({LiteralType::String, std::move(value)});
        i = (j < sql.size()) ? j + 1 : j;
        continue;
      }

      bool signed_number =
          (sql[i] == '+' || sql[i] == '-') && i + 1 < sql.size() &&
          std::isdigit(static_cast<unsigned char>(sql[i + 1])) != 0;
      if (std::isdigit(c) != 0 || signed_number) {
        size_t start = i;
        if (sql[i] == '+' || sql[i] == '-') {
          ++i;
        }
        while (i < sql.size() &&
               std::isdigit(static_cast<unsigned char>(sql[i])) != 0) {
          ++i;
        }
        bool is_float = false;
        if (i < sql.size() && sql[i] == '.') {
          is_float = true;
          ++i;
          while (i < sql.size() &&
                 std::isdigit(static_cast<unsigned char>(sql[i])) != 0) {
            ++i;
          }
        }

        std::string literal = sql.substr(start, i - start);
        if (skip_limit_literal) {
          AppendToken(result.key, literal);
          skip_limit_literal = false;
        } else {
          AppendToken(result.key, is_float ? "?f" : "?i");
          result.literals.push_back(
              {is_float ? LiteralType::Float : LiteralType::Int,
               std::move(literal)});
        }
        continue;
      }

      if (IsIdentStart(c)) {
        size_t start = i;
        ++i;
        while (i < sql.size() &&
               IsIdentBody(static_cast<unsigned char>(sql[i]))) {
          ++i;
        }
        std::string word = sql.substr(start, i - start);
        if (first_word.empty()) {
          first_word = ToUpper(word);
          result.cacheable = IsCacheableVerb(first_word);
        }
        if (ToUpper(word) == "LIMIT") {
          skip_limit_literal = true;
        }
        AppendToken(result.key, word);
        continue;
      }

      result.key.push_back(sql[i]);
      ++i;
    }

    while (!result.key.empty() && result.key.back() == ' ') {
      result.key.pop_back();
    }
    return result;
  }

  static bool CanCachePlan(const std::shared_ptr<Plan> &plan) {
    if (plan == nullptr) {
      return false;
    }
    if (std::dynamic_pointer_cast<DDLPlan>(plan) != nullptr) {
      return false;
    }
    if (std::dynamic_pointer_cast<SetKnobPlan>(plan) != nullptr) {
      return false;
    }
    return true;
  }

  static std::shared_ptr<Plan> ClonePlan(const std::shared_ptr<Plan> &plan) {
    if (plan == nullptr) {
      return nullptr;
    }
    if (auto x = std::dynamic_pointer_cast<ScanPlan>(plan)) {
      return std::make_shared<ScanPlan>(*x);
    }
    if (auto x = std::dynamic_pointer_cast<JoinPlan>(plan)) {
      auto clone = std::make_shared<JoinPlan>(*x);
      clone->left_ = ClonePlan(x->left_);
      clone->right_ = ClonePlan(x->right_);
      return clone;
    }
    if (auto x = std::dynamic_pointer_cast<ProjectionPlan>(plan)) {
      auto clone = std::make_shared<ProjectionPlan>(*x);
      clone->subplan_ = ClonePlan(x->subplan_);
      return clone;
    }
    if (auto x = std::dynamic_pointer_cast<AggregatePlan>(plan)) {
      auto clone = std::make_shared<AggregatePlan>(*x);
      clone->subplan_ = ClonePlan(x->subplan_);
      return clone;
    }
    if (auto x = std::dynamic_pointer_cast<SortPlan>(plan)) {
      auto clone = std::make_shared<SortPlan>(*x);
      clone->subplan_ = ClonePlan(x->subplan_);
      return clone;
    }
    if (auto x = std::dynamic_pointer_cast<DMLPlan>(plan)) {
      auto clone = std::make_shared<DMLPlan>(*x);
      clone->subplan_ = ClonePlan(x->subplan_);
      return clone;
    }
    if (auto x = std::dynamic_pointer_cast<DDLPlan>(plan)) {
      return std::make_shared<DDLPlan>(*x);
    }
    if (auto x = std::dynamic_pointer_cast<OtherPlan>(plan)) {
      return std::make_shared<OtherPlan>(*x);
    }
    if (auto x = std::dynamic_pointer_cast<SetKnobPlan>(plan)) {
      return std::make_shared<SetKnobPlan>(*x);
    }
    return nullptr;
  }

  static Value BuildValue(const Value &target, const Literal &literal) {
    Value value;
    value.type = target.type;
    value.param_idx = target.param_idx;
    value.raw = nullptr;

    switch (target.type) {
      case TYPE_INT: {
        value.set_int(static_cast<int>(std::strtol(literal.text.c_str(),
                                                   nullptr, 10)));
        break;
      }
      case TYPE_FLOAT: {
        value.set_float(static_cast<float>(
            std::strtod(literal.text.c_str(), nullptr)));
        break;
      }
      case TYPE_STRING: {
        value.set_str(literal.text);
        break;
      }
      default:
        break;
    }

    if (target.raw != nullptr) {
      value.init_raw(target.raw->size);
    }
    return value;
  }

  static bool BindValue(Value &value, const std::vector<Literal> &literals) {
    if (value.param_idx < 0) {
      return true;
    }
    size_t idx = static_cast<size_t>(value.param_idx);
    if (idx >= literals.size()) {
      return false;
    }
    value = BuildValue(value, literals[idx]);
    return true;
  }

  static bool BindConditions(std::vector<Condition> &conds,
                             const std::vector<Literal> &literals) {
    for (auto &cond : conds) {
      if (cond.is_rhs_val && !BindValue(cond.rhs_val, literals)) {
        return false;
      }
    }
    return true;
  }

  static bool BindSetClauses(std::vector<SetClause> &set_clauses,
                             const std::vector<Literal> &literals) {
    for (auto &set_clause : set_clauses) {
      if (!BindValue(set_clause.rhs, literals)) {
        return false;
      }
    }
    return true;
  }

  static bool BindPlan(const std::shared_ptr<Plan> &plan,
                       const std::vector<Literal> &literals) {
    if (plan == nullptr) {
      return true;
    }
    if (auto x = std::dynamic_pointer_cast<ScanPlan>(plan)) {
      return BindConditions(x->conds_, literals) &&
             BindConditions(x->fed_conds_, literals);
    }
    if (auto x = std::dynamic_pointer_cast<JoinPlan>(plan)) {
      return BindPlan(x->left_, literals) && BindPlan(x->right_, literals) &&
             BindConditions(x->conds_, literals);
    }
    if (auto x = std::dynamic_pointer_cast<ProjectionPlan>(plan)) {
      return BindPlan(x->subplan_, literals);
    }
    if (auto x = std::dynamic_pointer_cast<AggregatePlan>(plan)) {
      return BindPlan(x->subplan_, literals) &&
             BindConditions(x->havings_, literals);
    }
    if (auto x = std::dynamic_pointer_cast<SortPlan>(plan)) {
      return BindPlan(x->subplan_, literals);
    }
    if (auto x = std::dynamic_pointer_cast<DMLPlan>(plan)) {
      for (auto &value : x->values_) {
        if (!BindValue(value, literals)) {
          return false;
        }
      }
      return BindPlan(x->subplan_, literals) &&
             BindConditions(x->conds_, literals) &&
             BindSetClauses(x->set_clauses_, literals);
    }
    return true;
  }

  static size_t CountValueParams(const Value &value) {
    return value.param_idx < 0 ? 0 : static_cast<size_t>(value.param_idx + 1);
  }

  static size_t CountConditionParams(const std::vector<Condition> &conds) {
    size_t count = 0;
    for (const auto &cond : conds) {
      if (cond.is_rhs_val) {
        count = std::max(count, CountValueParams(cond.rhs_val));
      }
    }
    return count;
  }

  static size_t CountSetClauseParams(const std::vector<SetClause> &set_clauses) {
    size_t count = 0;
    for (const auto &set_clause : set_clauses) {
      count = std::max(count, CountValueParams(set_clause.rhs));
    }
    return count;
  }

  static size_t CountParams(const std::shared_ptr<Plan> &plan) {
    if (plan == nullptr) {
      return 0;
    }
    if (auto x = std::dynamic_pointer_cast<ScanPlan>(plan)) {
      return std::max(CountConditionParams(x->conds_),
                      CountConditionParams(x->fed_conds_));
    }
    if (auto x = std::dynamic_pointer_cast<JoinPlan>(plan)) {
      return std::max({CountParams(x->left_), CountParams(x->right_),
                       CountConditionParams(x->conds_)});
    }
    if (auto x = std::dynamic_pointer_cast<ProjectionPlan>(plan)) {
      return CountParams(x->subplan_);
    }
    if (auto x = std::dynamic_pointer_cast<AggregatePlan>(plan)) {
      return std::max(CountParams(x->subplan_),
                      CountConditionParams(x->havings_));
    }
    if (auto x = std::dynamic_pointer_cast<SortPlan>(plan)) {
      return CountParams(x->subplan_);
    }
    if (auto x = std::dynamic_pointer_cast<DMLPlan>(plan)) {
      size_t count = CountParams(x->subplan_);
      for (const auto &value : x->values_) {
        count = std::max(count, CountValueParams(value));
      }
      count = std::max(count, CountConditionParams(x->conds_));
      count = std::max(count, CountSetClauseParams(x->set_clauses_));
      return count;
    }
    return 0;
  }
};
