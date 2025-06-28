/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sm_manager.h"

#include <sys/stat.h>
#include <unistd.h>

#include <fstream>

#include "index/ix.h"
#include "record/rm.h"
#include "record_printer.h"

/**
 * @description: 判断是否为一个文件夹
 * @return {bool} 返回是否为一个文件夹
 * @param {string&} db_name 数据库文件名称，与文件夹同名
 */
bool SmManager::is_dir(const std::string& db_name) {
  struct stat st;
  return stat(db_name.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/**
 * @description: 创建数据库，所有的数据库相关文件都放在数据库同名文件夹下
 * @param {string&} db_name 数据库名称
 */
void SmManager::create_db(const std::string& db_name) {
  if (is_dir(db_name)) {
    throw DatabaseExistsError(db_name);
  }
  // 为数据库创建一个子目录
  std::string cmd = "mkdir " + db_name;
  if (system(cmd.c_str()) < 0) {  // 创建一个名为db_name的目录
    throw UnixError();
  }
  if (chdir(db_name.c_str()) < 0) {  // 进入名为db_name的目录
    throw UnixError();
  }
  // 创建系统目录
  DbMeta* new_db = new DbMeta();
  new_db->name_ = db_name;

  // 注意，此处ofstream会在当前目录创建(如果没有此文件先创建)和打开一个名为DB_META_NAME的文件
  std::ofstream ofs(DB_META_NAME);

  // 将new_db中的信息，按照定义好的operator<<操作符，写入到ofs打开的DB_META_NAME文件中
  ofs << *new_db;  // 注意：此处重载了操作符<<

  delete new_db;

  // 创建日志文件
  disk_manager_->create_file(LOG_FILE_NAME);

  // 回到根目录
  if (chdir("..") < 0) {
    throw UnixError();
  }
}

/**
 * @description: 删除数据库，同时需要清空相关文件以及数据库同名文件夹
 * @param {string&} db_name 数据库名称，与文件夹同名
 */
void SmManager::drop_db(const std::string& db_name) {
  if (!is_dir(db_name)) {
    throw DatabaseNotFoundError(db_name);
  }
  std::string cmd = "rm -r " + db_name;
  if (system(cmd.c_str()) < 0) {
    throw UnixError();
  }
}

/**
 * @description:
 * 打开数据库，找到数据库对应的文件夹，并加载数据库元数据和相关文件
 * @param {string&} db_name 数据库名称，与文件夹同名
 */
void SmManager::open_db(const std::string& db_name) {
  // db_.name_ = db_name;

  // 数据库不存在
  if (!is_dir(db_name)) {
    throw DatabaseNotFoundError(db_name);
  }
  // 数据库已经打开
  if (!db_.name_.empty()) {
    throw DatabaseExistsError(db_name);
  }
  // 将当前工作目录设置为数据库目录
  if (chdir(db_name.c_str()) < 0) {
    throw UnixError();
  }

  // 从 DB_META_NAME 文件中加载数据库元数据
  std::ifstream ifs(DB_META_NAME);
  if (ifs.fail()) {
    throw UnixError();
  }
  ifs >> db_;  // 注意：此处重载了操作符>>

  for (auto& [table_name, tab_meta] : db_.tabs_) {
    fhs_[table_name] = rm_manager_->open_file(table_name);
  }
}

/**
 * @description: 把数据库相关的元数据刷入磁盘中
 */
void SmManager::flush_meta() {
  // 默认清空文件
  std::ofstream ofs(DB_META_NAME);
  ofs << db_;
}

/**
 * @description: 关闭数据库并把数据落盘
 */
void SmManager::close_db() {
  flush_meta();
  db_.name_.clear();
  db_.tabs_.clear();

  for (auto& [_, file_handle] : fhs_) {
    std::ignore = _;
    rm_manager_->close_file(file_handle.get());
  }

  for (auto& [_, index_handle] : ihs_) {
    std::ignore = _;
    ix_manager_->close_index(index_handle.get());
  }

  fhs_.clear();
  ihs_.clear();

  if (chdir("..") < 0) {
    throw UnixError();
  }
}

/**
 * @description:
 * 显示所有的表,通过测试需要将其结果写入到output.txt,详情看题目文档
 * @param {Context*} context
 */
void SmManager::show_tables(Context* context) {
  std::fstream outfile;
  // outfile.open("output.txt", std::ios::out | std::ios::app);
  //   std::cout << "*" << db_.name_ + "/output.txt*" << std::endl;
  outfile.open("output.txt", std::ios::out | std::ios::app);
  outfile << "| Tables |\n";
  RecordPrinter printer(1);
  printer.print_separator(context);
  printer.print_record({"Tables"}, context);
  printer.print_separator(context);
  for (auto& entry : db_.tabs_) {
    auto& tab = entry.second;
    printer.print_record({tab.name}, context);
    outfile << "| " << tab.name << " |\n";
  }
  printer.print_separator(context);
  outfile.close();
}
// void SmManager::show_index(const std::string& table_name, Context* context) {
//   auto print = [&](const std::vector<std::string>& indexs, Context* context)
//   {
//     // assert(indexs.size() == num_cols);

//     // 预分配足够的空间
//     std::string buffer;
//     buffer.reserve(BUFFER_LENGTH);

//     // 拷贝
//     auto prev_offset = *context->offset_;
//     for (const auto& col : indexs) {
//       std::string ss = "| " + col + " ";
//       if (!context->ellipsis_ &&
//           *context->offset_ + RECORD_COUNT_LENGTH + ss.length() <
//               BUFFER_LENGTH) {
//         buffer.append(ss);
//         *context->offset_ += ss.length();
//       } else {
//         context->ellipsis_ = true;
//       }
//     }

//     std::string end_str = "|\n";
//     if (!context->ellipsis_ &&
//         *context->offset_ + RECORD_COUNT_LENGTH + end_str.length() <
//             BUFFER_LENGTH) {
//       buffer.append(end_str);
//       *context->offset_ += end_str.length();
//     }

//     // 一次性拷贝整个字符串
//     if (!buffer.empty()) {
//       memcpy(context->data_send_ + prev_offset, buffer.c_str(),
//              buffer.length());
//     }
//   };

//   std::ofstream outfile("output.txt", std::ios::out | std::ios::app);
//   RecordPrinter printer(3);
//   std::vector<std::string> rec_str{table_name, "unique", ""};
//   std::string format = "| " + table_name + " | unique | (";

//   std::ostringstream cols_stream;
//   for (const auto& index : db_.tabs_[table_name].indexes) {
//     cols_stream << "(" << index.cols[0].name;
//     outfile << format << index.cols[0].name;
//     for (size_t i = 1; i < index.cols.size(); ++i) {
//       cols_stream << "," << index.cols[i].name;
//       outfile << "," << index.cols[i].name;
//     }
//     outfile << ") |\n";
//     cols_stream << ")";
//     rec_str[2] = cols_stream.str();
//     // printer.print_indexs(rec_str, context);
//     print(rec_str, context);
//     cols_stream.str("");
//   }
// }
void SmManager::show_index(const std::string& tab_name, Context* context) {
  std::fstream outfile;

  outfile.open("output.txt", std::ios::out | std::ios::app);

  auto it = db_.tabs_.find(tab_name);
  if (it == db_.tabs_.end()) {
    return;
  }
  auto& table = it->second;
  // std::cout << "111" << std::endl;
  for (auto& index : table.indexes) {
    // std::cout << "222" << std::endl;

    std::vector<std::string> strs;
    outfile << "| " << tab_name << " | " << "unique" << " | " << "( ";
    strs.push_back(tab_name);
    strs.push_back("unique");
    std::string str("(");
    for (int i = 0; i < index.col_num; i++) {
      if (i != 0) {
        outfile << ", ";
        str.append(", ");
      }
      outfile << index.cols[i].name;
      str.append(index.cols[i].name);
    }
    outfile << ") " << "|\n";
    str.append(")");
    strs.push_back(str);
    RecordPrinter printer(strs.size());
    printer.print_record(strs, context);
  }
  outfile.close();
}

/**
 * @description: 显示表的元数据
 * @param {string&} tab_name 表名称
 * @param {Context*} context
 */
void SmManager::desc_table(const std::string& tab_name, Context* context) {
  TabMeta& tab = db_.get_table(tab_name);

  std::vector<std::string> captions = {"Field", "Type", "Index"};
  RecordPrinter printer(captions.size());
  // Print header
  printer.print_separator(context);
  printer.print_record(captions, context);
  printer.print_separator(context);
  // Print fields
  for (auto& col : tab.cols) {
    std::vector<std::string> field_info = {col.name, coltype2str(col.type),
                                           col.index ? "YES" : "NO"};
    printer.print_record(field_info, context);
  }
  // Print footer
  printer.print_separator(context);
}

/**
 * @description: 创建表
 * @param {string&} tab_name 表的名称
 * @param {vector<ColDef>&} col_defs 表的字段
 * @param {Context*} context
 */
void SmManager::create_table(const std::string& tab_name,
                             const std::vector<ColDef>& col_defs,
                             Context* context) {
  if (db_.is_table(tab_name)) {
    throw TableExistsError(tab_name);
  }
  // Create table meta
  int curr_offset = 0;
  TabMeta tab;
  tab.name = tab_name;
  for (auto& col_def : col_defs) {
    ColMeta col = {.tab_name = tab_name,
                   .name = col_def.name,
                   .type = col_def.type,
                   .len = col_def.len,
                   .offset = curr_offset,
                   .index = false};
    curr_offset += col_def.len;
    tab.cols.push_back(col);
  }
  // Create & open record file
  int record_size =
      curr_offset;  // record_size就是col
                    // meta所占的大小（表的元数据也是以记录的形式进行存储的）
  rm_manager_->create_file(tab_name, record_size);
  db_.tabs_[tab_name] = tab;
  // fhs_[tab_name] = rm_manager_->open_file(tab_name);
  fhs_.emplace(tab_name, rm_manager_->open_file(tab_name));

  flush_meta();
}

/**
 * @description: 删除表
 * @param {string&} tab_name 表的名称
 * @param {Context*} context
 */
void SmManager::drop_table(const std::string& tab_name, Context* context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }

  auto& table = db_.get_table(tab_name);
  for (auto& index : table.indexes) {
    auto& cols = index.cols;
    drop_index(tab_name, cols, context);
  }

  auto& filehanle = fhs_[tab_name];
  rm_manager_->close_file(filehanle.get());
  rm_manager_->destroy_file(tab_name);
  db_.tabs_.erase(tab_name);

  fhs_.erase(tab_name);
  flush_meta();
}

/**
 * @description: 创建索引
 * @param {string&} tab_name 表的名称
 * @param {vector<string>&} col_names 索引包含的字段名称
 * @param {Context*} context
 */
void SmManager::create_index(const std::string& tab_name,
                             const std::vector<std::string>& col_names,
                             Context* context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }
  std::vector<ColMeta> cols;
  auto& table = db_.get_table(tab_name);
  for (auto& name : col_names) {
    cols.push_back(std::move(table.get_colmeta(name)));
  }
  // std::cout << "push22" << std::endl;

  if (ix_manager_->exists(tab_name, cols)) {
    return;
  }
  ix_manager_->create_index(tab_name, cols);
  // std::cout << "create index 2\n";
  IndexMeta index_meta;
  index_meta.cols = cols;
  index_meta.tab_name = tab_name;
  index_meta.col_num = cols.size();
  int len = 0;
  for (auto& col : cols) {
    len += col.len;
  }
  index_meta.col_tot_len = len;

  table.indexes.push_back(std::move(index_meta));
  auto filename = ix_manager_->get_index_name(tab_name, cols);
  auto ih = ix_manager_->open_index(tab_name, cols);
  ihs_[filename] = std::move(ih);

  // B+树
  auto& filehandle = fhs_[tab_name];
  auto scan = std::make_unique<RmScan>(filehandle.get());
  auto& tree = ihs_[filename];

  char* key = new char[len];

  for (; !scan->is_end(); scan->next()) {
    auto rid = scan->rid();
    auto record = filehandle->get_record(rid, context);
    int offset = 0;
    for (auto& col_meta : cols) {
      memcpy(key + offset, record->data + col_meta.offset, col_meta.len);
      offset += col_meta.len;
    }
    auto res = tree->insert_entry(key, rid, context->txn_);
    if (res == IX_NO_PAGE) {
      ix_manager_->close_index(tree.get());
      ix_manager_->destroy_index(tab_name, cols);
      table.indexes.pop_back();
      ihs_.erase(filename);
      delete[] key;
      return;
    }
  }
  delete[] key;

  flush_meta();
}

/**
 * @description: 删除索引
 * @param {string&} tab_name 表名称
 * @param {vector<string>&} col_names 索引包含的字段名称
 * @param {Context*} context
 */
void SmManager::drop_index(const std::string& tab_name,
                           const std::vector<std::string>& col_names,
                           Context* context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }
  std::vector<ColMeta> cols;
  auto& table = db_.get_table(tab_name);
  for (auto& name : col_names) {
    cols.push_back(std::move(table.get_colmeta(name)));
  }

  drop_index(tab_name, cols, context);
}

bool cmp_vector(const std::vector<ColMeta>& v1,
                const std::vector<ColMeta>& v2) {
  if (v1.size() != v2.size()) {
    return false;
  }
  for (size_t i = 0; i < v1.size(); i++) {
    if (v1[i].name != v2[i].name) {
      return false;
    }
    if (v1[i].type != v2[i].type) {
      return false;
    }
  }
  return true;
}

/**
 * @description: 删除索引
 * @param {string&} tab_name 表名称
 * @param {vector<ColMeta>&} 索引包含的字段元数据
 * @param {Context*} context
 */
void SmManager::drop_index(const std::string& tab_name,
                           const std::vector<ColMeta>& cols, Context* context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }
  if (!ix_manager_->exists(tab_name, cols)) {
    return;
  }
  auto ix_name = ix_manager_->get_index_name(tab_name, cols);
  auto it = ihs_.find(ix_name);
  if (it == ihs_.end()) {
    return;
  }
  auto& ih = it->second;
  ix_manager_->close_index(ih.get());
  ix_manager_->destroy_index(tab_name, cols);
  auto& table = db_.get_table(tab_name);
  for (size_t i = 0; i < table.indexes.size(); i++) {
    auto& index = table.indexes[i];
    if (cmp_vector(cols, index.cols)) {
      table.indexes.erase(table.indexes.begin() + i);
      break;
    }
    // if (index.cols == cols) {
    // table.indexes.erase(table.indexes.begin() + i);
    // break;
    // }
  }
  ihs_.erase(it);
  flush_meta();
}