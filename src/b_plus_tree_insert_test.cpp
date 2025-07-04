
// test for my index_tree  insert 10w data into table
#pragma once
#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>

#include "common/common.h"
#include "errors.h"
#include "execution/executor_index_scan.h"
#include "gtest/gtest.h"
#include "index/ix.h"
#include "record/rm_manager.h"
#include "system/sm_manager.h"

auto disk_manager = std::make_unique<DiskManager>();
auto buffer_pool_manager =
    std::make_unique<BufferPoolManager>(4096, disk_manager.get());
auto rm_manager =
    std::make_unique<RmManager>(disk_manager.get(), buffer_pool_manager.get());
auto ix_manager =
    std::make_unique<IxManager>(disk_manager.get(), buffer_pool_manager.get());
auto sm_manager =
    std::make_unique<SmManager>(disk_manager.get(), buffer_pool_manager.get(),
                                rm_manager.get(), ix_manager.get());

const std::string TABLE_NAME = "b_plus_truee_insert_tb";
const std::string data_base_name = "test_index_insert";
const std::string col1 = "id";
const std::string col2 = "name";
const std::string col3 = "id2";

void check_index_create(TabMeta &tab_,
                        const std::vector<std::string> &col_names) {
  //   col_names.push_back(col1);
  sm_manager->create_index(TABLE_NAME, col_names, nullptr);
  std::cout << "here\n";
  // 检测是否找得到
  {
    //   tab_.get_index_meta(col_names);
    EXPECT_EQ(tab_.is_index(col_names), true);

    auto ix_name =
        sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
    EXPECT_NE(sm_manager->ihs_.count(ix_name), 0);
  }
}

void check_index_drop(TabMeta &tab_,
                      const std::vector<std::string> &col_names) {
  sm_manager->drop_index(tab_.name, col_names, nullptr);
  std::cout << "here\n";
  // 检测是否找得到
  {
    EXPECT_EQ(tab_.is_index(col_names), false);
    auto ix_name =
        sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
    EXPECT_EQ(sm_manager->ihs_.count(ix_name), 0);
  }
}

// TEST(TestIndex, basic) {
//   try {
//     // 生成测试的数据库
//     if (!sm_manager->is_dir(data_base_name)) {
//       // Database not found, create a new one
//       sm_manager->create_db(data_base_name);
//     } else {
//       sm_manager->drop_db(data_base_name);
//       sm_manager->create_db(data_base_name);
//     }

//     if (chdir(data_base_name.c_str()) < 0) {
//       throw UnixError();
//     }
//     std::cout << "you have pass create_db" << std::endl;
//     EXPECT_EQ(0, 0);
//     //  建表
//     std::vector<ColDef> col_defs;
//     ColDef col1_;
//     col1_.len = 4;
//     col1_.name = col1;
//     col1_.type = ColType::TYPE_INT;
//     col_defs.push_back(col1_);

//     ColDef col2_;
//     col2_.len = 8;
//     col2_.name = col2;
//     col2_.type = ColType::TYPE_STRING;
//     col_defs.push_back(col2_);
//     sm_manager->create_table(TABLE_NAME, col_defs, nullptr);
//     std::cout << "you have pass create_table" << std::endl;
//     // insert value
//     int string_ = 0;
//     std::string name = "";
//     auto file_handle = sm_manager->fhs_.at(TABLE_NAME).get();
//     // char *key = new char[file_handle->get_file_hdr().record_size];
//     // std::cout << "you have pass create_index" << std::endl;
//     EXPECT_EQ(0, 0);
//     auto tab_ = sm_manager->db_.get_table(TABLE_NAME);
//     std::vector<Value> values_;
//     RmRecord rec(file_handle->get_file_hdr().record_size);
//     for (int i = 0; i < 100000; i++) {
//       values_.clear();
//       Value va1;
//       va1.type = ColType::TYPE_INT;
//       va1.int_val = i;
//       Value va2;
//       va2.type = ColType::TYPE_STRING;

//       name = std::to_string(i + 1);

//       va2.str_val = name;

//       values_.push_back(va1);
//       values_.push_back(va2);

//       for (size_t i = 0; i < values_.size(); i++) {
//         auto &col = tab_.cols[i];
//         auto &val = values_[i];
//         if (col.type != val.type) {
//           throw IncompatibleTypeError(coltype2str(col.type),
//                                       coltype2str(val.type));
//         }
//         val.init_raw(col.len);
//         memcpy(rec.data + col.offset, val.raw->data, col.len);
//       }
//       file_handle->insert_record(rec.data, nullptr);
//     }

//     std::cout << "you have pass insert" << std::endl;
//     EXPECT_EQ(0, 0);
//     // 创建索引
//     std::vector<std::string> col_names;
//     col_names.push_back(col1);
//     sm_manager->create_index(TABLE_NAME, col_names, nullptr);
//     std::cout << "you have pass create_index" << std::endl;
//     EXPECT_EQ(0, 0);

//     // 测试速度和准确性 查 5w条
//     string_ = 0;
//     std::vector<Condition> conds;
//     std::vector<std::string> index_col_names;
//     index_col_names.push_back(col1);

//     for (int i = 0; i < 50000; i++) {
//       conds.clear();
//       string_++;
//       name = std::to_string(string_);
//       Condition con;
//       con.is_rhs_val = true;
//       con.lhs_col.tab_name = TABLE_NAME;
//       con.lhs_col.col_name = col1;
//       con.op = CompOp::OP_EQ;
//       Value val;
//       val.type = ColType::TYPE_INT;
//       val.int_val = i;
//       val.init_raw(4);
//       con.rhs_val = val;
//       conds.push_back(con);
//       IndexScanExecutor *ixex = new IndexScanExecutor(
//           sm_manager.get(), TABLE_NAME, conds, index_col_names, nullptr);
//       EXPECT_EQ(0, 0);
//       for (ixex->beginTuple(); !ixex->is_end(); ixex->nextTuple()) {
//         auto Tuple = ixex->Next();
//         std::string col_str;
//         char *rec_buf = Tuple->data + 4;
//         col_str = std::string((char *)rec_buf, 8);
//         // std::cout<<" name is "<<name<<" col is "<<col_str<<std::endl;
//         col_str.resize(strlen(col_str.c_str()));
//         std::string str(col_str);
//         ASSERT_EQ(name, str);
//       }
//     }
//   } catch (RMDBError &e) {
//     std::cerr << e.what() << std::endl;
//     exit(1);
//   }
// }

// TEST(TestIndex, create_drop_index) {
//   try {
//     // 生成测试的数据库
//     if (!sm_manager->is_dir(data_base_name)) {
//       // Database not found, create a new one
//       sm_manager->create_db(data_base_name);
//     } else {
//       sm_manager->drop_db(data_base_name);
//       sm_manager->create_db(data_base_name);
//     }

//     if (chdir(data_base_name.c_str()) < 0) {
//       throw UnixError();
//     }
//     std::cout << "you have pass create_db" << std::endl;
//     EXPECT_EQ(0, 0);
//     //  建表
//     std::vector<ColDef> col_defs;
//     ColDef col1_;
//     col1_.len = 4;
//     col1_.name = col1;
//     col1_.type = ColType::TYPE_INT;
//     col_defs.push_back(col1_);

//     ColDef col2_;
//     col2_.len = 8;
//     col2_.name = col2;
//     col2_.type = ColType::TYPE_STRING;
//     col_defs.push_back(col2_);
//     sm_manager->create_table(TABLE_NAME, col_defs, nullptr);
//     std::cout << "you have pass create_table" << std::endl;

//     // insert value
//     auto file_handle = sm_manager->fhs_.at(TABLE_NAME).get();
//     EXPECT_NE(file_handle, nullptr);
//     auto &tab_ = sm_manager->db_.get_table(TABLE_NAME);
//     RmRecord rec(file_handle->get_file_hdr().record_size);
//     for (int i = 0; i < 1; i++) {
//       std::vector<Value> values_;
//       values_.clear();
//       Value va1;
//       va1.type = ColType::TYPE_INT;
//       va1.int_val = i;
//       Value va2;
//       va2.type = ColType::TYPE_STRING;

//       std::string name = std::to_string(i + 1);

//       va2.str_val = name;

//       values_.push_back(va1);
//       values_.push_back(va2);

//       for (size_t i = 0; i < values_.size(); i++) {
//         auto &col = tab_.cols[i];
//         auto &val = values_[i];
//         if (col.type != val.type) {
//           throw IncompatibleTypeError(coltype2str(col.type),
//                                       coltype2str(val.type));
//         }
//         val.init_raw(col.len);
//         memcpy(rec.data + col.offset, val.raw->data, col.len);
//       }
//       file_handle->insert_record(rec.data, nullptr);
//     }

//     // 创建索引
//     std::vector<std::string> col_names;

//     // 创建了索引1
//     col_names.push_back(col1);
//     sm_manager->create_index(TABLE_NAME, col_names, nullptr);
//     std::cout << "here\n";
//     // 检测是否找得到
//     {
//       //   tab_.get_index_meta(col_names);
//       EXPECT_EQ(tab_.is_index(col_names), true);

//       auto ix_name =
//           sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
//       EXPECT_NE(sm_manager->ihs_.count(ix_name), 0);
//     }
//     // std::cout << "1\n";
//     std::cout << "here\n";

//     // 创建索引2
//     col_names.push_back(col2);
//     sm_manager->create_index(TABLE_NAME, col_names, nullptr);
//     // 检测是否找得到
//     {
//       EXPECT_EQ(tab_.is_index(col_names), true);
//       auto ix_name =
//           sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
//       EXPECT_NE(sm_manager->ihs_.count(ix_name), 0);
//     }
//     // std::cout << "1\n";
//     std::cout << "here\n";

//     // 删除索引2
//     sm_manager->drop_index(tab_.name, col_names, nullptr);

//     // 检测是否找得到
//     {
//       EXPECT_EQ(tab_.is_index(col_names), false);
//       auto ix_name =
//           sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
//       EXPECT_EQ(sm_manager->ihs_.count(ix_name), 0);
//     }
//     // std::cout << "1\n";
//     std::cout << "here\n";

//     // 又创建了索引1
//     sm_manager->create_index(TABLE_NAME, col_names, nullptr);
//     // 检测是否找得到
//     {
//       EXPECT_EQ(tab_.is_index(col_names), true);

//       auto ix_name =
//           sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
//       EXPECT_NE(sm_manager->ihs_.count(ix_name), 0);
//     }

//     // std::cout << "1\n";
//     std::cout << "here\n";

//     // 又删除了索引2
//     sm_manager->drop_index(tab_.name, col_names, nullptr);

//     // std::cout << "1\n";
//     std::cout << "here\n";

//     // 检测是否找得到
//     {
//       EXPECT_EQ(tab_.is_index(col_names), false);
//       auto ix_name =
//           sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
//       EXPECT_EQ(sm_manager->ihs_.count(ix_name), 0);
//     }
//     EXPECT_EQ(0, 0);

//     std::cout << "you have pass create_index" << std::endl;

//     // if (chdir("..") < 0) {
//     //   throw UnixError();
//     // }

//   } catch (RMDBError &e) {
//     std::cerr << e.what() << std::endl;
//     exit(1);
//   }
// }

TEST(TestIndex, create_drop_index2) {
  try {
    // 生成测试的数据库
    // if (!sm_manager->is_dir(data_base_name)) {
    //   // Database not found, create a new one
    //   sm_manager->create_db(data_base_name);
    // } else {
    //   sm_manager->drop_db(data_base_name);
    //   sm_manager->create_db(data_base_name);
    // }

    if (sm_manager->is_dir(data_base_name)) {
      // std::cout << "drop_db\n";
      sm_manager->drop_db(data_base_name);
    }
    sm_manager->create_db(data_base_name);

    if (chdir(data_base_name.c_str()) < 0) {
      throw UnixError();
    }
    std::cout << "you have pass create_db" << std::endl;
    EXPECT_EQ(0, 0);
    //  建表
    std::vector<ColDef> col_defs;
    ColDef col1_;
    col1_.len = 4;
    col1_.name = col1;
    col1_.type = ColType::TYPE_INT;
    col_defs.push_back(col1_);

    ColDef col3_;
    col3_.len = 4;
    col3_.name = col3;
    col3_.type = ColType::TYPE_INT;
    col_defs.push_back(col3_);
    sm_manager->create_table(TABLE_NAME, col_defs, nullptr);
    std::cout << "you have pass create_table" << std::endl;

    // insert value
    auto file_handle = sm_manager->fhs_.at(TABLE_NAME).get();
    EXPECT_NE(file_handle, nullptr);
    auto &tab_ = sm_manager->db_.get_table(TABLE_NAME);
    RmRecord rec(file_handle->get_file_hdr().record_size);
    for (int i = 0; i < 2; i++) {
      std::vector<Value> values_;
      values_.clear();
      Value va1;
      va1.type = ColType::TYPE_INT;
      va1.int_val = i + 1;
      Value va2;
      va2.type = ColType::TYPE_INT;
      va2.int_val = i + 2;

      values_.push_back(va1);
      values_.push_back(va2);

      for (size_t i = 0; i < values_.size(); i++) {
        auto &col = tab_.cols[i];
        auto &val = values_[i];
        if (col.type != val.type) {
          throw IncompatibleTypeError(coltype2str(col.type),
                                      coltype2str(val.type));
        }
        val.init_raw(col.len);
        memcpy(rec.data + col.offset, val.raw->data, col.len);
      }
      file_handle->insert_record(rec.data, nullptr);
    }

    // 创建索引
    std::vector<std::string> col_names;

    // 创建了索引1
    col_names = {col1};
    check_index_create(tab_, col_names);

    col_names = {col3};
    check_index_create(tab_, col_names);

    col_names = {col1, col3};
    check_index_create(tab_, col_names);

    for (int i = 1; i <= 3; i++) {
      // 删除索引2
      col_names = {col3};
      check_index_drop(tab_, col_names);

      col_names = {col3};
      check_index_create(tab_, col_names);
    }
    col_names = {col1};
    check_index_drop(tab_, col_names);

    col_names = {col1};
    check_index_create(tab_, col_names);

    col_names = {col1};
    check_index_drop(tab_, col_names);

    col_names = {col3};
    // check_index_drop(tab_, col_names);
    sm_manager->drop_index(tab_.name, col_names, nullptr);
    std::cout << "here\n";
    // 检测是否找得到
    {
      EXPECT_EQ(tab_.is_index(col_names), false);
      auto ix_name =
          sm_manager->get_ix_manager()->get_index_name(tab_.name, col_names);
      EXPECT_EQ(sm_manager->ihs_.count(ix_name), 0);
    }

  } catch (RMDBError &e) {
    std::cerr << e.what() << std::endl;
    exit(1);
  }
}