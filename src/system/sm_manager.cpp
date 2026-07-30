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

#include "execution/executor_cond_help.h"
#include "index/ix.h"
#include "index/ix_key.h"
#include "record/rm.h"
#include "record_printer.h"
/**
 * @description: 判断是否为一个文件夹
 * @return {bool} 返回是否为一个文件夹
 * @param {string&} db_name 数据库文件名称，与文件夹同名
 */
bool SmManager::is_dir(const std::string &db_name) {
  struct stat st;
  return stat(db_name.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/**
 * @description: 创建数据库，所有的数据库相关文件都放在数据库同名文件夹下
 * @param {string&} db_name 数据库名称
 */
void SmManager::create_db(const std::string &db_name) {
  if (is_dir(db_name)) {
    throw DatabaseExistsError(db_name);
  }
  // 为数据库创建一个子目录
  std::string cmd = "mkdir " + db_name;
  if (system(cmd.c_str()) < 0) {
    // 创建一个名为db_name的目录
    throw UnixError();
  }
  if (chdir(db_name.c_str()) < 0) {
    // 进入名为db_name的目录
    throw UnixError();
  }
  // 创建系统目录
  DbMeta *new_db = new DbMeta();
  new_db->name_ = db_name;

  // 注意，此处ofstream会在当前目录创建(如果没有此文件先创建)和打开一个名为DB_META_NAME的文件
  std::ofstream ofs(DB_META_NAME);

  // 将new_db中的信息，按照定义好的operator<<操作符，写入到ofs打开的DB_META_NAME文件中
  ofs << *new_db;  // 注意：此处重载了操作符<<

  delete new_db;

  // 创建日志文件
  disk_manager_->create_file(LOG_FILE_NAME);

  // 静态检查点文件，初始 redo 起点为 0
  disk_manager_->create_file(CHECK_POINT_NAME);
  {
    int cp_fd = disk_manager_->open_file(CHECK_POINT_NAME);
    int zero = 0;
    disk_manager_->write_check_point(cp_fd, reinterpret_cast<char *>(&zero),
                                     sizeof(int));
    disk_manager_->close_file(cp_fd);
  }

  // 回到根目录
  if (chdir("..") < 0) {
    throw UnixError();
  }
}

/**
 * @description: 删除数据库，同时需要清空相关文件以及数据库同名文件夹
 * @param {string&} db_name 数据库名称，与文件夹同名
 */
void SmManager::drop_db(const std::string &db_name) {
  if (!is_dir(db_name)) {
    throw DatabaseNotFoundError(db_name);
  }
  std::string cmd = "rm -rf " + db_name;
  if (system(cmd.c_str()) < 0) {
    throw UnixError();
  }
}

/**
 * @description:
 * 打开数据库，找到数据库对应的文件夹，并加载数据库元数据和相关文件
 * @param {string&} db_name 数据库名称，与文件夹同名
 */
void SmManager::open_db(const std::string &db_name) {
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

  for (auto &[table_name, tab_meta] : db_.tabs_) {
    fhs_[table_name] = rm_manager_->open_file(table_name);
    for (auto &index : tab_meta.indexes) {
      auto ix_name =
          get_ix_manager()->get_index_name(index.tab_name, index.cols);
      ihs_[ix_name] = ix_manager_->open_index(index.tab_name, index.cols);
    }
  }

  // 旧库可能没有检查点文件
  if (!disk_manager_->is_file(CHECK_POINT_NAME)) {
    disk_manager_->create_file(CHECK_POINT_NAME);
    int cp_fd = disk_manager_->open_file(CHECK_POINT_NAME);
    int zero = 0;
    disk_manager_->write_check_point(cp_fd, reinterpret_cast<char *>(&zero),
                                     sizeof(int));
    disk_manager_->close_file(cp_fd);
  }
}

void SmManager::set_check_point(Context *context) {
  // 1) log 先落盘，保证 offset 对应的 log 完整
  if (context != nullptr && context->log_mgr_ != nullptr) {
    context->log_mgr_->flush_log_to_disk();
  }

  // 2) 刷所有表页 / 索引页（静态检查点：此后这些页内容已在磁盘）
  for (auto &[name, fh] : fhs_) {
    (void)name;
    if (fh != nullptr) {
      buffer_pool_manager_->flush_all_pages(fh->GetFd());
      disk_manager_->write_page(fh->GetFd(), RM_FILE_HDR_PAGE,
                                reinterpret_cast<char *>(&fh->file_hdr_),
                                sizeof(RmFileHdr));
    }
  }
  for (auto &[name, ih] : ihs_) {
    (void)name;
    if (ih != nullptr) {
      ix_manager_->flush_index(ih.get());
    }
  }

  // 3) 记录当前 log 文件长度作为 redo 起点
  int log_size = disk_manager_->get_file_size(LOG_FILE_NAME);
  if (log_size < 0) {
    log_size = 0;
  }
  if (!disk_manager_->is_file(CHECK_POINT_NAME)) {
    disk_manager_->create_file(CHECK_POINT_NAME);
  }
  int cp_fd = disk_manager_->open_file(CHECK_POINT_NAME);
  disk_manager_->write_check_point(cp_fd, reinterpret_cast<char *>(&log_size),
                                   sizeof(int));
  disk_manager_->close_file(cp_fd);
  std::cout << "[checkpoint] static checkpoint at log_offset=" << log_size
            << "\n";
}

void SmManager::rebuild_indexes_from_heap() {
  std::cout << "[recovery] rebuilding indexes from heap\n";

  for (auto &[table_name, table] : db_.tabs_) {
    auto fh_it = fhs_.find(table_name);
    if (fh_it == fhs_.end()) {
      continue;
    }

    for (const auto &index : table.indexes) {
      std::string ix_name = ix_manager_->get_index_name(index);
      auto old_it = ihs_.find(ix_name);
      if (old_it != ihs_.end()) {
        int old_fd = old_it->second->GetFd();
        // 旧索引可能结构不完整，不能把缓存中的脏页再写回去。
        buffer_pool_manager_->delete_pages(old_fd);
        ix_manager_->close_index(old_it->second.get());
        ihs_.erase(old_it);
      }
      if (ix_manager_->exists(table_name, index.cols)) {
        ix_manager_->destroy_index(ix_name);
      }

      ix_manager_->create_index(table_name, index.cols);
      auto tree = ix_manager_->open_index(table_name, index.cols);
      std::vector<char> key(
          static_cast<size_t>(IndexKey::full_len(index.col_tot_len)));
      RmScan scan(fh_it->second.get());
      for (; !scan.is_end(); scan.next()) {
        Rid rid = scan.rid();
        auto record = fh_it->second->get_record(rid, nullptr);
        IndexKey::encode_record(key.data(), *record, index, rid);
        if (tree->insert_entry(key.data(), rid, nullptr) == INVALID_PAGE_ID) {
          throw InternalError("recovery: failed to rebuild index " + ix_name);
        }
      }

      // 持久化 root_page_ 等文件头字段，再重新打开供正常执行使用。
      int rebuilt_fd = tree->GetFd();
      ix_manager_->close_index(tree.get());
      buffer_pool_manager_->delete_pages(rebuilt_fd);
      tree.reset();
      ihs_[ix_name] = ix_manager_->open_index(table_name, index.cols);
    }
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

  for (auto &[_, file_handle] : fhs_) {
    std::ignore = _;
    rm_manager_->close_file(file_handle.get());
  }

  for (auto &[_, index_handle] : ihs_) {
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
void SmManager::show_tables(Context *context) {
  std::fstream outfile;
  // outfile.open("output.txt", std::ios::out | std::ios::app);
  //   std::cout << "*" << db_.name_ + "/output.txt*" << std::endl;
  if (context->is_output) {
    outfile.open("output.txt", std::ios::out | std::ios::app);
    outfile << "| Tables |\n";
  }
  RecordPrinter printer(1);
  printer.print_separator(context);
  printer.print_record({"Tables"}, context);
  printer.print_separator(context);
  for (auto &entry : db_.tabs_) {
    auto &tab = entry.second;
    printer.print_record({tab.name}, context);
    if (context->is_output) {
      outfile << "| " << tab.name << " |\n";
    }
  }
  printer.print_separator(context);
  if (context->is_output) {
    outfile.close();
  }
}

void SmManager::show_index(const std::string &tab_name, Context *context) {
  std::fstream outfile;
  if (context->is_output) {
    outfile.open("output.txt", std::ios::out | std::ios::app);
  }
  auto &table = db_.get_table(tab_name);
  RecordPrinter printer(3);
  for (const auto &index : table.indexes) {
    std::vector<std::string> strs;
    if (context->is_output) {
      outfile
          << "| " << tab_name
          << " | unique | (";  // 不是我说，这里太弱智，括号后面多加一个空格，结果一直零分。
    }
    strs.push_back(tab_name);
    strs.push_back("unique");
    std::string str;
    str += "(";
    for (int i = 0; i < index.col_num; i++) {
      if (i != 0) {
        if (context->is_output) {
          outfile << ",";
        }
        str += ",";
      }
      if (context->is_output) {
        outfile << index.cols[i].name;
      }
      str += index.cols[i].name;
    }
    if (context->is_output) {
      outfile << ") |\n";
    }
    str += ")";
    strs.push_back(str);
    printer.print_index(strs, context);
  }
  if (context->is_output) {
    outfile.close();
  }
}

/**
 * @description: 显示表的元数据
 * @param {string&} tab_name 表名称
 * @param {Context*} context
 */
void SmManager::desc_table(const std::string &tab_name, Context *context) {
  TabMeta &tab = db_.get_table(tab_name);

  std::vector<std::string> captions = {"Field", "Type", "Index"};
  RecordPrinter printer(captions.size());
  // Print header
  printer.print_separator(context);
  printer.print_record(captions, context);
  printer.print_separator(context);
  // Print fields
  for (auto &col : tab.cols) {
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
void SmManager::create_table(const std::string &tab_name,
                             const std::vector<ColDef> &col_defs,
                             Context *context) {
  if (db_.is_table(tab_name)) {
    throw TableExistsError(tab_name);
  }
  // Create table meta
  int curr_offset = 0;
  TabMeta tab;
  tab.name = tab_name;
  for (auto &col_def : col_defs) {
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
  int record_size = curr_offset;  // record_size就是col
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
void SmManager::drop_table(const std::string &tab_name, Context *context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }

  // 不知道为什么会报错该死的
  auto &table = db_.get_table(tab_name);
  for (auto &index : table.indexes) {
    auto ix_manager = get_ix_manager();
    auto index_name = ix_manager->get_index_name(tab_name, index.cols);
    auto &ih_ = ihs_.at(index_name);
    ix_manager_->close_index(ih_.get());
    ix_manager_->destroy_index(tab_name, index.cols);
    ihs_.erase(index_name);
  }
  table.indexes.clear();

  buffer_pool_manager_->delete_pages(fhs_.at(tab_name)->GetFd());

  if (fhs_.count(tab_name)) {
    auto &filehandle = fhs_[tab_name];
    rm_manager_->close_file(filehandle.get());
  }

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
void SmManager::create_index(const std::string &tab_name,
                             const std::vector<std::string> &col_names,
                             Context *context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }

  int len = 0;
  std::vector<ColMeta> cols;
  auto &table = db_.get_table(tab_name);
  for (auto &name : col_names) {
    cols.push_back(table.get_colmeta(name));
    len += cols.back().len;
  }

  if (ix_manager_->exists(tab_name, cols)) {
    // return;
    throw IndexExistsError(tab_name, col_names);
  }

  ix_manager_->create_index(tab_name, cols);

  auto filename = ix_manager_->get_index_name(tab_name, cols);

  IndexMeta index_meta;
  index_meta.cols = cols;
  index_meta.tab_name = tab_name;
  index_meta.col_num = cols.size();
  index_meta.col_tot_len = len;

  // B+树：物理键 = user columns || rid
  auto &filehandle = fhs_[tab_name];
  auto tree = ix_manager_->open_index(tab_name, cols);

  char *key = new char[IndexKey::full_len(len)];
  auto scan = std::make_unique<RmScan>(filehandle.get());
  for (; !scan->is_end(); scan->next()) {
    auto rid = scan->rid();
    auto record = filehandle->get_record(rid, context);
    IndexKey::encode_record(key, *record, index_meta, rid);
    auto res = tree->insert_entry(key, rid, nullptr);
    if (res == INVALID_PAGE_ID) {
      delete[] key;
      ix_manager_->close_index(tree.get());
      ix_manager_->destroy_index(filename);
      throw InternalError("create index error unique keys");
      return;
    }
  }
  delete[] key;

  table.indexes.push_back(index_meta);
  ihs_[filename] = std::move(tree);

  flush_meta();
}

/**
 * @description: 删除索引
 * @param {string&} tab_name 表名称
 * @param {vector<string>&} col_names 索引包含的字段名称
 * @param {Context*} context
 */
void SmManager::drop_index(const std::string &tab_name,
                           const std::vector<std::string> &col_names,
                           Context *context) {
  if (!db_.is_table(tab_name)) {
    throw TableNotFoundError(tab_name);
  }
  auto &table = db_.get_table(tab_name);
  if (!table.is_index(col_names)) {
    throw IndexNotFoundError(tab_name, col_names);
  }
  auto ix_name = ix_manager_->get_index_name(tab_name, col_names);
  if (ihs_.count(ix_name)) {
    ix_manager_->close_index(ihs_[ix_name].get());
  }
  ix_manager_->destroy_index(tab_name, col_names);
  table.indexes.erase(table.get_index_meta(col_names));
  ihs_.erase(ix_name);
  flush_meta();
}

bool cmp_vector(const std::vector<ColMeta> &v1,
                const std::vector<ColMeta> &v2) {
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
void SmManager::drop_index(const std::string &tab_name,
                           const std::vector<ColMeta> &cols, Context *context) {
  std::vector<std::string> col_names;
  for (auto col : cols) {
    col_names.push_back(col.name);
  }
  drop_index(tab_name, col_names, context);
}

IxIndexHandle *SmManager::get_index_handle(const std::string &tab_name,
                                           const std::vector<ColMeta> &cols) {
  std::string ix_name = ix_manager_->get_index_name(tab_name, cols);
  auto *tree = ihs_.at(ix_name).get();
  return tree;
}

IxIndexHandle *SmManager::get_index_handle(const IndexMeta &index) {
  // std::string name = index.tab_name;
  return get_index_handle(index.tab_name, index.cols);
}

// void SmManager::redo_index(const std::string &tab_name, TabMeta &table_meta,
// const std::vector<std::string> &col_names,
//                            const IndexMeta &index, Context *context) {
//   std::string index_name = ix_manager_->get_index_name(index);
//   ix_manager_->close_index(ihs_[index_name].get());
//   ix_manager_->destroy_index(index_name);
//
//   std::vector<ColMeta> col_metas;
//   col_metas.reserve(col_names.size());
//   auto total_len = 0;
//   for (auto &col_name: col_names) {
//     col_metas.emplace_back(*table_meta.get_col(col_name));
//     total_len += col_metas.back().len;
//   }
//
//   // auto ix_name = std::move(ix_manager_->get_index_name(tab_name,
//   col_names)); ix_manager_->create_index(index_name, col_metas); auto &&ih =
//   ix_manager_->open_index(index_name); auto &&fh = fhs_[tab_name];
//
//   int offset = 0;
//   char *key = new char[total_len];
//   for (auto &&scan = std::make_unique<RmScan>(fh.get()); !scan->is_end();
//   scan->next()) {
//     auto &&rid = scan->rid();
//     auto &&record = fh->get_record(rid, context);
//     offset = 0;
//     for (auto &col_meta: col_metas) {
//       memcpy(key + offset, record->data + col_meta.offset, col_meta.len);
//       offset += col_meta.len;
//     }
//     // 插入B+树
//     if (ih->insert_entry(key, rid, context->txn_) == IX_NO_PAGE) {
//       // 释放内存
//       delete []key;
//       // 重复了
//       ix_manager_->close_index(ih.get());
//       ix_manager_->destroy_index(index_name);
//       // drop_index(tab_name, col_names, context);
//       // throw NonUniqueIndexError(tab_name, col_names);
//       throw InternalError("REDO_INDEX");
//     }
//   }
//   // 释放内存
//   delete []key;
//
//   // 插入索引句柄
//   ihs_[index_name] = std::move(ih);
// }
