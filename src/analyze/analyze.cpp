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
        }
        query->cols.back().other_name = query->other_names.back();
        std::cout << "AGG_DO_ANLYASE\n";
      }
    }

    std::vector<ColMeta> all_cols;
    get_all_cols(query->tables, all_cols);

    if ((!query->cols.empty()) && query->cols[0].col_name.empty()) {
      int l = 0;
      for (auto &col : all_cols) {
        TabCol sel_col = {.tab_name = col.tab_name, .col_name = col.name};
        if (l < query->cols.size()) {
          query->cols[l].col_name = sel_col.col_name;
          query->cols[l++].tab_name = sel_col.other_name;
        } else {
          query->cols.push_back(sel_col);
        }
      }
    }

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
    if (tab_name.empty()) {
      throw ColumnNotFoundError(target.col_name);
    }
    target.tab_name = tab_name;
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
      }
    }
  }
}

Value Analyze::convert_sv_value(const std::shared_ptr<ast::Value> &sv_val) {
  Value val;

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
