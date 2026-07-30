/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "analyze.h"

/**
 * @description: 分析器，进行语义分析和查询重写，需要检查不符合语义规定的部分
 * @param {shared_ptr<ast::TreeNode>} parse parser生成的结果集
 * @return {shared_ptr<Query>} Query
 */
std::shared_ptr<Query> Analyze::do_analyze(
    std::shared_ptr<ast::TreeNode> parse) {
  next_param_idx_ = 0;
  std::shared_ptr<Query> query = std::make_shared<Query>();
  if (auto x = std::dynamic_pointer_cast<ast::SelectStmt>(parse)) {
    // 处理表名
    query->tables = std::move(x->tabs);

    for (auto &table : query->tables) {
      if (table.find("$$SEMI_JOIN_FLAG$$") == 0) {
        table = table.substr(18);
        std::string tb1, tb2;
        tb1 = *query->tables.begin();
        tb2 = table;

        // query->semi_join_tables = {tb1, tb2};
        query->is_semi_join = true;

        break;
      }
    }

    for (auto &table : query->tables) {
      if (table.find("$$ANTI_JOIN_FLAG$$") == 0) {
        table = table.substr(18);
        query->is_anti_join = true;
        break;
      }
    }

    // std::cout << __LINE__ << std::endl;
    /** TODO: 检查表是否存在 */
    for (auto &table : query->tables) {
      if (!sm_manager_->db_.is_table(table)) {
        throw TableNotFoundError(table);
      }
    }

    if (query->is_semi_join) {
      for (auto &sv_sel_col : x->cols) {
        TabCol sel_col = {.tab_name = sv_sel_col->col->tab_name,
                          .col_name = sv_sel_col->col->col_name};
        if (sel_col.tab_name == "") {
          if (sm_manager_->db_.get_table(query->tables[0])
                  .is_col(sel_col.col_name)) {
            sel_col.tab_name = query->tables[0];
          } else {
            sel_col.tab_name = query->tables[1];
          }
        }
        std::cout << "tabName: " << sel_col.tab_name
                  << " colName: " << sel_col.col_name << std::endl;
        query->cols.push_back(sel_col);
      }
    }

    if (query->is_anti_join) {
      for (auto &sv_sel_col : x->cols) {
        TabCol sel_col = {.tab_name = sv_sel_col->col->tab_name,
                          .col_name = sv_sel_col->col->col_name};
        if (sel_col.tab_name == "") {
          if (sm_manager_->db_.get_table(query->tables[0])
                  .is_col(sel_col.col_name)) {
            sel_col.tab_name = query->tables[0];
          } else {
            throw InternalError("ANTI JOIN");
          }
        }
        std::cout << " ANTI: tabName: " << sel_col.tab_name
                  << " colName: " << sel_col.col_name << std::endl;
        query->cols.push_back(sel_col);
      }
    }

    // 处理target list，再target list中添加上表名，例如 a.id
    if (query->cols.empty()) {
      for (auto &sv_sel_col : x->cols) {
        TabCol sel_col = {.tab_name = sv_sel_col->col->tab_name,
                          .col_name = sv_sel_col->col->col_name};
        query->cols.push_back(sel_col);
        ast::AggType type = sv_sel_col->atype;
        std::string other_name = sv_sel_col->other_name;
        query->aggs.push_back(type);
        if (type == ast::AggType::NO || (!other_name.empty())) {
          query->other_names.push_back(other_name);
        } else {
          switch (type) {
            case ast::AggType::COUNT:
              if (sv_sel_col->col->col_name.empty()) {
                query->other_names.emplace_back("COUNT(*)");
              } else {
                query->other_names.emplace_back(
                    "COUNT(" + sv_sel_col->col->col_name + ")");
              }
              break;
            case ast::AggType::AVG:
              query->other_names.emplace_back("AVG(" +
                                              sv_sel_col->col->col_name + ")");
              break;
            case ast::AggType::MAX:
              query->other_names.emplace_back("MAX(" +
                                              sv_sel_col->col->col_name + ")");
              break;
            case ast::AggType::MIN:
              query->other_names.emplace_back("MIN(" +
                                              sv_sel_col->col->col_name + ")");
              break;
            case ast::AggType::SUM:
              query->other_names.emplace_back("SUM(" +
                                              sv_sel_col->col->col_name + ")");
              break;
            default:
              break;
          }
          // std::cout << "AGG_DO_ANLYASE" << std::endl;
        }
        query->cols.back().other_name = query->other_names.back();
      }
    }

    std::vector<ColMeta> all_cols;
    get_all_cols(query->tables, all_cols);

    // if ((!query->cols.empty()) && query->cols[0].col_name.empty()) {
    //   int l = 0;
    //   for (auto &col : all_cols) {
    //     TabCol sel_col = {.tab_name = col.tab_name, .col_name = col.name};
    //     if (l < query->cols.size()) {
    //       query->cols[l].col_name = sel_col.col_name;
    //       query->cols[l++].tab_name = sel_col.other_name;
    //     } else {
    //       query->cols.push_back(sel_col);
    //     }
    //   }
    // }

    if (query->cols.empty()) {
      // select all columns
      for (auto &col : all_cols) {
        TabCol sel_col = {.tab_name = col.tab_name, .col_name = col.name};
        query->cols.push_back(sel_col);
      }
    } else {
      // infer table name from column name
      for (auto &sel_col : query->cols) {
        sel_col = check_column(all_cols, sel_col);  // 列元数据校验
      }
    }
    // 处理where条件
    get_clause(x->conds, query->conds);

    // 处理 group by 条件
    for (auto &group_by : x->group_bys) {
      TabCol one;
      one.col_name = group_by->col_name;
      one.tab_name = group_by->tab_name;
      query->group_bys.push_back(std::move(one));
    }
    // 填充表名和列校验
    for (auto &tab_col : query->group_bys) {
      tab_col = check_column(all_cols, tab_col);
    }

    // 没有 group，不能出现 AGG_COL，必须都是聚合函数
    if (query->group_bys.empty()) {
      if (!x->havings.empty()) {
        throw InternalError("没有 GROUP BY 子句但是有 HAVING 子句！");
      }
      bool has_col = false;
      bool has_agg = false;
      for (auto &agg_type : query->aggs) {
        has_col |= agg_type == ast::AggType::NO;
        has_agg |= agg_type != ast::AggType::NO;
        if (has_col && has_agg) {
          throw InternalError(
              "没有 GROUP BY 子句且有聚合函数，但包含非聚合值！");
        }
      }
    } else {
      // SELECT 列表中不能出现没有在 GROUP BY 子句中的非聚集列
      // select id , score from grade group by course;
      for (std::size_t i = 0; i < query->cols.size(); ++i) {
        if (query->aggs[i] == ast::AggType::NO) {
          auto &&pos = std::find_if(
              query->group_bys.begin(), query->group_bys.end(),
              [&](TabCol &tab_col) {
                return tab_col.tab_name == query->cols[i].tab_name &&
                       tab_col.col_name == query->cols[i].col_name;
              });
          if (pos == query->group_bys.end()) {
            throw InternalError(
                "SELECT 列表中不能出现没有在 GROUP BY 子句中的非聚集列！");
          }
        }
      }
    }
    get_having_clause(x->havings, query->havings);
    check_having_clause(query->tables, query->havings);
    check_clause(query->tables, query->conds);
  } else if (auto x = std::dynamic_pointer_cast<ast::UpdateStmt>(parse)) {
    /** TODO: */

    /*

    struct UpdateStmt : public TreeNode {
        std::string tab_name;
        std::vector<std::shared_ptr<SetClause>> set_clauses;
        std::vector<std::shared_ptr<BinaryExpr>> conds;

        UpdateStmt(std::string tab_name_,
                   std::vector<std::shared_ptr<SetClause>> set_clauses_,
                   std::vector<std::shared_ptr<BinaryExpr>> conds_) :
                tab_name(std::move(tab_name_)),
    set_clauses(std::move(set_clauses_)), conds(std::move(conds_)) {}
    };

    */
    // std::cout << "update stmt\n";

    // TODO: 为什么修改了这些就够了 plan和这些的关系是啥
    for (auto &set : x->set_clauses) {
      SetClause one;

      one.lhs.col_name = set->col_name;
      one.rhs = convert_sv_value(set->val);
      // 7.28更新 用于update自己而新添加的变量
      one.is_update_self_ = set->is_update_self_;

      query->set_clauses.push_back(one);
    }

    auto &tab_meta = sm_manager_->db_.get_table(x->tab_name);
    for (auto &set : query->set_clauses) {
      auto &&col_meta = tab_meta.get_col(set.lhs.col_name);
      int len = col_meta->len;
      if (col_meta->type != set.rhs.type) {
        if (col_meta->type == ColType::TYPE_STRING ||
            set.rhs.type == ColType::TYPE_STRING) {
          throw IncompatibleTypeError(coltype2str(col_meta->type),
                                      coltype2str(set.rhs.type));
        }
      }
      set.rhs.init_raw(len);
    }
    query->tables.push_back(x->tab_name);
    get_clause(x->conds, query->conds);
    check_clause(query->tables, query->conds);

  } else if (auto x = std::dynamic_pointer_cast<ast::DeleteStmt>(parse)) {
    // 处理where条件
    get_clause(x->conds, query->conds);
    check_clause({x->tab_name}, query->conds);
  } else if (auto x = std::dynamic_pointer_cast<ast::InsertStmt>(parse)) {
    // 处理insert 的values值
    for (auto &sv_val : x->vals) {
      query->values.push_back(convert_sv_value(sv_val));
    }
  } else {
    // do nothing
  }
  query->parse = std::move(parse);
  return query;
}

TabCol Analyze::check_column(const std::vector<ColMeta> &all_cols,
                             TabCol target) {
  if (target.tab_name.empty()) {
    // Table name not specified, infer table name from column name
    std::string tab_name;
    for (auto &col : all_cols) {
      if (col.name == target.col_name) {
        if (!tab_name.empty()) {
          throw AmbiguousColumnError(target.col_name);
        }
        tab_name = col.tab_name;
      }
    }
    if (tab_name.empty() && (!target.col_name.empty())) {
      throw ColumnNotFoundError(target.col_name);
    }
    // if (!tab_name.empty()) {
    target.tab_name = tab_name;
    // }
  } else {
    /** TODO:
     * Make sure target column exists */
  }
  return target;
}

void Analyze::get_all_cols(const std::vector<std::string> &tab_names,
                           std::vector<ColMeta> &all_cols) {
  for (auto &sel_tab_name : tab_names) {
    // 这里db_不能写成get_db(), 注意要传指针
    const auto &sel_tab_cols = sm_manager_->db_.get_table(sel_tab_name).cols;
    all_cols.insert(all_cols.end(), sel_tab_cols.begin(), sel_tab_cols.end());
  }
}

void Analyze::get_clause(
    const std::vector<std::shared_ptr<ast::BinaryExpr>> &sv_conds,
    std::vector<Condition> &conds) {
  conds.clear();
  for (auto &expr : sv_conds) {
    Condition cond;
    cond.lhs_col = {.tab_name = expr->lhs->tab_name,
                    .col_name = expr->lhs->col_name};
    cond.op = convert_sv_comp_op(expr->op);
    if (auto rhs_val = std::dynamic_pointer_cast<ast::Value>(expr->rhs)) {
      cond.is_rhs_val = true;
      cond.rhs_val = convert_sv_value(rhs_val);
    } else if (auto rhs_col = std::dynamic_pointer_cast<ast::Col>(expr->rhs)) {
      cond.is_rhs_val = false;
      cond.rhs_col = {.tab_name = rhs_col->tab_name,
                      .col_name = rhs_col->col_name};
    }
    conds.push_back(cond);
  }
}

void Analyze::get_having_clause(
    const std::vector<std::shared_ptr<ast::HavingExpr>> &sv_conds,
    std::vector<Condition> &conds) {
  conds.clear();
  for (auto &expr : sv_conds) {
    Condition cond;
    // having 语句左侧必须是聚合函数
    if (expr->lhs->atype == ast::AggType::NO) {
      throw InternalError("Having 语句左侧必须是聚合函数！");
    }
    cond.agg_type = expr->lhs->atype;
    // 如果是 having count(*) > 1 这里为空
    cond.lhs_col = {.tab_name = expr->lhs->col->tab_name,
                    .col_name = expr->lhs->col->col_name};
    cond.op = convert_sv_comp_op(expr->op);
    if (auto rhs_val = std::dynamic_pointer_cast<ast::Value>(expr->rhs)) {
      cond.is_rhs_val = true;
      cond.rhs_val = convert_sv_value(rhs_val);
    } else if (auto rhs_col = std::dynamic_pointer_cast<ast::Col>(expr->rhs)) {
      // 右边一定是数值
      throw InternalError("Having 语句右侧应该为数值！");
      // cond.is_rhs_val = false;
      // cond.rhs_col = {.tab_name = rhs_col->tab_name, .col_name =
      // rhs_col->col_name};
    }
    conds.emplace_back(cond);
  }
}
#include <cmath>

void Analyze::check_having_clause(const std::vector<std::string> &tab_names,
                                  std::vector<Condition> &conds) {
  // auto all_cols = get_all_cols(tab_names);
  std::vector<ColMeta> all_cols;
  get_all_cols(tab_names, all_cols);
  // Get raw values in where clause
  for (auto &cond : conds) {
    if (cond.agg_type == ast::AggType::COUNT && cond.lhs_col.tab_name.empty() &&
        cond.lhs_col.col_name.empty()) {
      if (cond.rhs_val.type == TYPE_INT) {
        cond.rhs_val.init_raw(sizeof(int));
      } else if (cond.rhs_val.type == TYPE_FLOAT) {
        // 一个检测一个浮点数是否是3.000这种类型的函数
        auto check_float = [](float a) -> int {
          float a1 = ceil(a), a2 = floor(a);
          const float eps = 1e-3;
          if (fabs(a - a1) < eps || fabs(a - a2) < eps) {
            if (fabs(a - a1) < eps) {
              return a1;
            }
            if (fabs(a - a2) < eps) {
              return a2;
            }
            assert(0);
          }
          return -1;
        };

        float tmp = cond.rhs_val.float_val;
        int final_val = check_float(tmp);
        if (final_val != -1) {
          // 说明就是3.0这样的
          cond.rhs_val.set_int(final_val);
          cond.rhs_val.raw = nullptr;
          cond.rhs_val.init_raw(sizeof(int));
        } else {
          // 说明就是2.5这样的类型，直接向上取整，然后op带上等号
          final_val = ceil(tmp);

          cond.rhs_val.set_int(final_val);
          cond.rhs_val.raw = nullptr;
          cond.rhs_val.init_raw(sizeof(int));

          cond.op = OP_EQ;
        }

      } else {
        throw InternalError("COUNT TYPE ERROR : STR");
      }
      continue;
    }

    // Infer table name from column name
    cond.lhs_col = check_column(all_cols, cond.lhs_col);
    if (!cond.is_rhs_val) {
      cond.rhs_col = check_column(all_cols, cond.rhs_col);
    }
    TabMeta &lhs_tab = sm_manager_->db_.get_table(cond.lhs_col.tab_name);
    auto lhs_col = lhs_tab.get_col(cond.lhs_col.col_name);
    ColType lhs_type = lhs_col->type;
    ColType rhs_type;
    if (cond.is_rhs_val) {
      cond.rhs_val.init_raw(lhs_col->len);
      rhs_type = cond.rhs_val.type;
    } else {
      TabMeta &rhs_tab = sm_manager_->db_.get_table(cond.rhs_col.tab_name);
      auto rhs_col = rhs_tab.get_col(cond.rhs_col.col_name);
      rhs_type = rhs_col->type;
    }
    if (lhs_type != rhs_type) {
      if (lhs_type == ColType::TYPE_STRING ||
          rhs_type == ColType::TYPE_STRING) {
        throw IncompatibleTypeError(coltype2str(lhs_type),
                                    coltype2str(rhs_type));
      } else {
        if (!cond.is_rhs_val) {
          continue;
        }
        if (lhs_type == ColType::TYPE_FLOAT && rhs_type == ColType::TYPE_INT) {
          // 将右式的类型改成float
          int tmp = cond.rhs_val.int_val;
          cond.rhs_val.set_float(tmp);
          cond.rhs_val.raw = nullptr;
          cond.rhs_val.init_raw(sizeof(float));
        }
      }
    }
  }
}
void Analyze::check_clause(const std::vector<std::string> &tab_names,
                           std::vector<Condition> &conds) {
  // auto all_cols = get_all_cols(tab_names);
  std::vector<ColMeta> all_cols;
  get_all_cols(tab_names, all_cols);
  // Get raw values in where clause
  for (auto &cond : conds) {
    // Infer table name from column name
    cond.lhs_col = check_column(all_cols, cond.lhs_col);
    if (!cond.is_rhs_val) {
      cond.rhs_col = check_column(all_cols, cond.rhs_col);
    }
    TabMeta &lhs_tab = sm_manager_->db_.get_table(cond.lhs_col.tab_name);
    auto lhs_col = lhs_tab.get_col(cond.lhs_col.col_name);
    ColType lhs_type = lhs_col->type;
    ColType rhs_type;
    if (cond.is_rhs_val) {
      cond.rhs_val.init_raw(lhs_col->len);
      rhs_type = cond.rhs_val.type;
    } else {
      TabMeta &rhs_tab = sm_manager_->db_.get_table(cond.rhs_col.tab_name);
      auto rhs_col = rhs_tab.get_col(cond.rhs_col.col_name);
      rhs_type = rhs_col->type;
    }
    if (lhs_type != rhs_type) {
      if (lhs_type == ColType::TYPE_STRING ||
          rhs_type == ColType::TYPE_STRING) {
        throw IncompatibleTypeError(coltype2str(lhs_type),
                                    coltype2str(rhs_type));
      } else {
        if (!cond.is_rhs_val) {
          continue;
        }
        if (lhs_type == ColType::TYPE_FLOAT && rhs_type == ColType::TYPE_INT) {
          // 将右式的类型改成float
          int tmp = cond.rhs_val.int_val;
          cond.rhs_val.set_float(tmp);
          cond.rhs_val.raw = nullptr;
          cond.rhs_val.init_raw(sizeof(float));
        }
      }
    }
  }
}
Value Analyze::convert_sv_value(const std::shared_ptr<ast::Value> &sv_val) {
  Value val;
  val.param_idx = next_param_idx_++;

  if (auto float_lit = std::dynamic_pointer_cast<ast::FloatLit>(sv_val)) {
    val.set_float(float_lit->val);
    // std::cout << "FLOAT" << std::endl;
  } else if (auto int_lit = std::dynamic_pointer_cast<ast::IntLit>(sv_val)) {
    val.set_int(int_lit->val);
    // std::cout << "INT" << std::endl;

  } else if (auto str_lit = std::dynamic_pointer_cast<ast::StringLit>(sv_val)) {
    val.set_str(str_lit->val);
  } else {
    throw InternalError("Unexpected sv value type");
  }

  return val;
}

CompOp Analyze::convert_sv_comp_op(ast::SvCompOp op) {
  std::map<ast::SvCompOp, CompOp> m = {
      {ast::SV_OP_EQ, OP_EQ}, {ast::SV_OP_NE, OP_NE}, {ast::SV_OP_LT, OP_LT},
      {ast::SV_OP_GT, OP_GT}, {ast::SV_OP_LE, OP_LE}, {ast::SV_OP_GE, OP_GE},
  };
  return m.at(op);
}
