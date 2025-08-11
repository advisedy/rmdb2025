/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include <fcntl.h>
#include <netinet/in.h>
#include <readline/history.h>
#include <readline/readline.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <iosfwd>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "analyze/analyze.h"
#include "common/common.h"
#include "common/context.h"
#include "defs.h"
#include "errors.h"
#include "optimizer/optimizer.h"
#include "optimizer/plan.h"
#include "optimizer/planner.h"
#include "portal.h"
#include "record/rm_defs.h"
#include "recovery/log_recovery.h"
#include "system/sm_meta.h"
// #include "thread_pool.h"
#include "transaction/concurrency/lock_manager.h"

#define SOCK_PORT 8765
#define MAX_CONN_LIMIT 8

static bool should_exit = false;

// 构建全局所需的管理器对象
auto disk_manager = std::make_unique<DiskManager>();
auto buffer_pool_manager =
    std::make_unique<BufferPoolManager>(BUFFER_POOL_SIZE, disk_manager.get());
auto rm_manager =
    std::make_unique<RmManager>(disk_manager.get(), buffer_pool_manager.get());
auto ix_manager =
    std::make_unique<IxManager>(disk_manager.get(), buffer_pool_manager.get());
auto sm_manager =
    std::make_unique<SmManager>(disk_manager.get(), buffer_pool_manager.get(),
                                rm_manager.get(), ix_manager.get());
auto lock_manager = std::make_unique<LockManager>();
auto txn_manager =
    std::make_unique<TransactionManager>(lock_manager.get(), sm_manager.get());
auto planner = std::make_unique<Planner>(sm_manager.get());
auto optimizer = std::make_unique<Optimizer>(sm_manager.get(), planner.get());
auto ql_manager =
    std::make_unique<QlManager>(sm_manager.get(), txn_manager.get(), nullptr);
auto log_manager = std::make_unique<LogManager>(disk_manager.get());
auto recovery = std::make_unique<RecoveryManager>(
    disk_manager.get(), buffer_pool_manager.get(), sm_manager.get());
auto portal = std::make_unique<Portal>(sm_manager.get());
auto analyze = std::make_unique<Analyze>(sm_manager.get());
pthread_mutex_t *buffer_mutex;
pthread_mutex_t *sockfd_mutex;

static jmp_buf jmpbuf;
void sigint_handler(int signo) {
  should_exit = true;
  log_manager->flush_log_to_disk();
  std::cout << "The Server receive Crtl+C, will been closed\n";
  longjmp(jmpbuf, 1);
}

// 判断当前正在执行的是显式事务还是单条SQL语句的事务，并更新事务ID
void SetTransaction(txn_id_t *txn_id, Context *context) {
  context->txn_ = txn_manager->get_transaction(*txn_id);
  if (context->txn_ == nullptr ||
      context->txn_->get_state() == TransactionState::COMMITTED ||
      context->txn_->get_state() == TransactionState::ABORTED) {
    context->txn_ = txn_manager->begin(nullptr, context->log_mgr_);
    *txn_id = context->txn_->get_transaction_id();
    context->txn_->set_txn_mode(false);
  }
}

std::string te[10];

void dfs(int x, std::string s) { te[x] = s; }
void dfs2(int &a, int i, char *data_recv) {
  memcpy(data_recv, te[i].data(), te[i].size());
  a = te[i].size();
}

// void load_datada(std::string file_path, std::string tab_name) {
// #define ENABLE_BULK_LOADING 1
//   // static std::mutex load_mutex;
//   // std::lock_guard<std::mutex> lock(load_mutex);
//
//   int fd_ = -1;
//   char *file_content = nullptr;
//   size_t file_size = 0;
//   fd_ = open(file_path.c_str(), O_RDONLY);
//   if (fd_ == -1) {
//     throw FileNotFoundError(file_path);
//   }
//   auto &tab = sm_manager->db_.get_table(tab_name);
//   auto fh_ = sm_manager->fhs_[tab_name].get();
//   int record_len = fh_->get_file_hdr().record_size;
//   int max_record_num = fh_->get_file_hdr().num_records_per_page;
//   struct stat sb;
//   if (fstat(fd_, &sb) == -1) {
//     perror("Error in getting file size");
//     close(fd_);
//     return;
//   }
//
//   file_size = sb.st_size;
//   // fclose(file);
//   file_content = static_cast<char *>(
//       mmap(nullptr, file_size, PROT_READ, MAP_PRIVATE, fd_, 0));
//   if (file_content == MAP_FAILED) {
//     close(fd_);
//     perror("mmap failed");
//     return;
//   }
//   std::vector<std::string> cols;
//   // std::string cur_line;
//   size_t pos = 0;
//   // char *new_line_pos=std::find(file_content, file_content + file_size,
//   '\n');
//   // pos=new_line_pos - file_content+1;
//   for (int i = 0; i < file_size; i++) {
//     if (file_content[i] == '\n') {
//       pos = i + 1;
//       break;
//     }
//   }
//
//   // 按页刷入数据
//   auto page_size = record_len * max_record_num;
//   char *page_buf = new char[page_size];
//   char *cur = page_buf;
//
//   // 从第一页开始存数据
//   int page_no = 1;
//   int row = 0;
//   int num = 0;
//   int sum = 0;
//
//   auto &cols_meta = tab.cols;
//   int col_idx = 0;
//
//   // 使用唯一的事务ID，避免冲突
//   static std::atomic<txn_id_t> load_txn_counter{1000};
//   auto *txn = new Transaction(load_txn_counter.fetch_add(1));
//
// #if ENABLE_BULK_LOADING
//   // 使用bulk-loading策略
//   // 为每个索引创建一个键值对集合
//   std::unordered_map<std::string, std::vector<std::pair<std::string, Rid>>>
//       index_entries;
//   for (auto &index : tab.indexes) {
//     auto idx_name = sm_manager->get_ix_manager()->get_index_name(index);
//     index_entries[idx_name] = std::vector<std::pair<std::string, Rid>>();
//   }
// #endif
//
//   for (size_t j = pos; j < file_size; j++) {
//     if (file_content[j] == ',') {
//       switch (cols_meta[col_idx].type) {
//       case TYPE_INT:
//         *reinterpret_cast<int *>(cur + sum + cols_meta[col_idx].offset) =
//             std::atoi(file_content + pos);
//         break;
//       case TYPE_FLOAT:
//         *reinterpret_cast<float *>(cur + sum + cols_meta[col_idx].offset) =
//             std::atof(file_content + pos);
//         break;
//       case TYPE_STRING:
//         memcpy(cur + sum + cols_meta[col_idx].offset, file_content + pos,
//                cols_meta[col_idx].len);
//         break;
//       default:
//         break;
//       }
//       col_idx++;
//       pos = j + 1;
//     } else if (file_content[j] == '\n' || j == file_size - 1) {
//       switch (cols_meta[col_idx].type) {
//       case TYPE_INT:
//         *reinterpret_cast<int *>(cur + sum + cols_meta[col_idx].offset) =
//             std::atoi(file_content + pos);
//         break;
//       case TYPE_FLOAT:
//         *reinterpret_cast<float *>(cur + sum + cols_meta[col_idx].offset) =
//             std::atof(file_content + pos);
//         break;
//       case TYPE_STRING:
//         memcpy(cur + sum + cols_meta[col_idx].offset, file_content + pos,
//                cols_meta[col_idx].len);
//         break;
//       default:
//         break;
//       }
//       col_idx = 0;
//       pos = j + 1;
//
// #if ENABLE_BULK_LOADING
//       // 收集索引键值对
//       for (auto &index : tab.indexes) {
//         auto idx_name = sm_manager->get_ix_manager()->get_index_name(index);
//         char *primary_key = new char[index.col_tot_len];
//         int idx_offset =0 ;
//         for (auto &col_meta : index.cols) {
//           // 修复：使用当前记录的正确偏移量
//           memcpy(primary_key + idx_offset, cur + sum + col_meta.offset,
//                  col_meta.len);
//           idx_offset+=col_meta.len;
//         }
//         // 将键值对添加到对应索引的集合中
//         std::string key_str(primary_key, index.col_tot_len);
//         // 修复RID计算：使用实际的页面号和slot号
//         int slot_no = row % max_record_num;
//         index_entries[idx_name].push_back({key_str, {page_no, slot_no}});
//         delete[] primary_key;
//       }
// #else
//       // 在非bulk-loading模式下，暂存索引数据，等记录存储后再插入
//       // 这样可以确保使用实际的RID而不是计算的RID
//       // 注意：索引插入将在load_record调用后进行
// #endif
//
//       sum += record_len;
//       if ((row + 1) % max_record_num == 0 || j == file_size - 1) {
//         num = (row + 1) % max_record_num == 0 ? (row == 0 ? 1 :
//         max_record_num)
//                                               : (row + 1) % max_record_num;
//
//         // 先存储记录
//         fh_->load_record(page_no, cur, num, sum);
//
//         page_no++;
//         sum = 0;
//       }
//       row++;
//     }
//   }
//
// #if ENABLE_BULK_LOADING
//   // 对每个索引执行批量加载
//   for (auto &[idx_name, entries] : index_entries) {
//     auto ih_ = sm_manager->ihs_.at(idx_name).get();
//
//     // 预先提取索引列的类型和长度信息，避免在排序比较中重复构建
//     // auto &index = tab.indexes.at(idx_name);
//     IndexMeta index;
//     for (auto one:tab.indexes) {
//       auto name = sm_manager->get_ix_manager()->get_index_name(one);
//       if (name == idx_name) {
//         index = one;
//         break;
//       }
//     }
//     std::vector<ColType> col_types;
//     std::vector<int> col_lens;
//     for (const auto &col : index.cols) {
//       col_types.push_back(col.type);
//       col_lens.push_back(col.len);
//     }
//
//     // 对键值对进行排序（按键排序）
//     std::sort(entries.begin(), entries.end(),
//               [&col_types, &col_lens](const std::pair<std::string, Rid> &a,
//                                       const std::pair<std::string, Rid> &b) {
//                 // 使用与ix_compare相同的比较逻辑
//                 return ix_compare(a.first.c_str(), b.first.c_str(),
//                 col_types,
//                                   col_lens) < 0;
//               });
//
//     // 检查唯一性约束
//     for (size_t i = 1; i < entries.size(); i++) {
//   if (ix_compare(entries[i].first.c_str(), entries[i - 1].first.c_str(),
//                      col_types, col_lens) == 0) {
//         // 发现重复键，抛出异常
//         throw InternalError(
//             "Duplicate key found during bulk loading for index: " +
//             idx_name);
//       }
//     }
//
//     // 执行批量加载
//     ih_->bulk_load_entries(entries, txn);
//   }
// #endif
//
//   delete txn;
//   // if (primary_key_buf != nullptr) {
//   //     delete[] primary_key_buf;
//   // }
//   if (munmap(file_content, file_size) == -1) {
//     perror("munmap failed");
//   }
//   close(fd_);
//   if (num < max_record_num) {
//     fh_->file_hdr_.first_free_page_no = page_no -1;
//     // fh_->get_file_hdr().first_free_page_no = page_no - 1;
//   }
//   for (auto &[_, fh] : sm_manager->fhs_) {
//     buffer_pool_manager->flush_all_pages(fh->GetFd());
//   }
//   for (auto &[_, ih] : sm_manager->ihs_) {
//     buffer_pool_manager->flush_all_pages(ih->GetFd());
//   }
//   delete[] page_buf;
// }

void print_now_time() {
  auto now = std::chrono::system_clock::now();
  std::time_t now_time = std::chrono::system_clock::to_time_t(now);
  // / 转换为本地时间（线程安全版本）
  std::tm tm_result;
  localtime_r(&now_time, &tm_result);  // 使用 POSIX 的 localtime_r

  // 格式化时间
  char buffer[120];
  strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm_result);
  std::cout << "当前时间: " << buffer << std::endl;
}

class LoadManager {
  //  public:
  std::string file_path_;
  std::string table_name_;
  TabMeta *table_;
  RmFileHandle *file_handle_;
  IndexMeta index_;
  bool have_index_{false};
  std::ifstream file_;
  std::vector<std::vector<ColMeta>::iterator> col_its_;
  std::string line_;
  // Context context_;
  bool init(std::string data_send) {
    std::stringstream stream(data_send);
    std::string tem;
    stream >> tem;
    stream >> file_path_;
    stream >> tem;
    stream >> table_name_;
    table_name_.pop_back();
    table_ = &sm_manager->db_.get_table(table_name_);
    file_handle_ = sm_manager->fhs_[table_name_].get();
    have_index_ = false;
    index_.col_tot_len = 1;
    if (!table_->indexes.empty()) {
      have_index_ = true;
      index_ = table_->indexes[0];
    }
    file_.open(file_path_);
    if (!file_.is_open()) {
      return false;
    }
    std::getline(file_, line_);
    while ((!line_.empty()) && (line_.back() == '\r' || line_.back() == '\n'))
      line_.pop_back();
    line_.push_back(',');
    // 解析line，去提取出来每一列对应的数据是原本table里的哪一列
    col_its_.clear();
    {
      int pos = 0;
      while (pos < line_.size()) {
        int r = line_.find(',', pos);
        // 把[pos,r)之间的数据搞出来
        std::string col_name = line_.substr(pos, r - pos);
        auto col_index = table_->get_col(col_name);
        col_its_.push_back(col_index);
        pos = r + 1;
      }
    }
    return true;
  }

  void set_record_from_line(RmRecord &rec, int have_read) {
    int pos = 0;
    int i = 0;

    while (pos < line_.size()) {
      int r = line_.find(',', pos);
      // 把[pos,r)之间的数据搞出来
      Value val;

      std::string tmp1 = line_.substr(pos, r - pos);
      auto col = *col_its_[i];
      switch (col.type) {
        case (ColType::TYPE_FLOAT): {
          float tmp = std::atof(tmp1.data());
          memcpy(rec.data + have_read + col.offset, &tmp, col.len);
          break;
        }
        case (ColType::TYPE_INT): {
          int tmp = std::atoi(tmp1.data());
          memcpy(rec.data + have_read + col.offset, &tmp, col.len);
          break;
        }
        case (ColType::TYPE_STRING): {
          memcpy(rec.data + have_read + col.offset, tmp1.data(), col.len);
          break;
        }
        default: {
          assert(0);
        }
      }
      // values.push_back(val);
      i++;
      pos = r + 1;
    }
  }

 public:
  void load_data(const char *data_send, Context *context_) {
    print_now_time();
    init(data_send);
    // 经过了初始化之后，接下来应该遍历每一行，把数据插入到数据库里面
    // 然后遍历每一行，

    // ThreadPool pool_;
    // pool_.init();
    auto file_hdr = file_handle_->get_file_hdr();
    RmRecord record_sum{file_hdr.record_size * file_hdr.num_records_per_page};
    int have_read = 0;
    int page_no = 1;
    Rid rid{page_no, 0};
    int have_rec_cnt = 0;
    char *index_key = new char[index_.col_tot_len];
    int index_len = index_.col_tot_len;
    char *index_data =
        new char[index_.col_tot_len * file_hdr.num_records_per_page];
    int index_data_offset = 0;
    while (std::getline(file_, line_)) {
      while ((!line_.empty()) &&
             (line_.back() == '\r' || line_.back() == '\n')) {
        line_.pop_back();
      }
      if (line_.empty()) {
        break;
      }
      line_.push_back(',');
      // 接下来把line上的数据都放到record上
      //  std::cout << "page_no:" << page_no << std::endl;
      set_record_from_line(record_sum, have_read);

      if (have_index_) {
        // std::cout << "加载了索引的数据\n";
        auto *tree = sm_manager->get_index_handle(index_);
        memset(index_key, 0, index_len);
        SV::set_value(index_key, record_sum.data + have_read, index_);
        // auto rec = std::make_shared<RmRecord>(index_key, index_len);
        tree->insert_entry(index_key, rid, context_->txn_);

        // tree->insert_entry(rec->data, rid, context_->txn_);
        // pool_.submit([tree, rec, rid, context_] {
        // tree->insert_entry(rec->data, rid, context_->txn_);
        // });
      }

      have_read += file_hdr.record_size;
      rid.slot_no++;
      have_rec_cnt++;
      if (have_read >= record_sum.size) {
        file_handle_->load_record(page_no, record_sum.data,
                                  file_hdr.num_records_per_page, have_read);

        // if (have_index_) {
        //   memset(index_data, 0,
        //          file_hdr.num_records_per_page * index_.col_tot_len);
        //   index_data_offset = 0;
        //   have_read = 0;
        //   for (int k = 0; k < have_rec_cnt; k++) {
        //     for (auto &index_col : index_.cols) {
        //       memcpy(index_data + index_data_offset,
        //              record_sum.data + (have_read + index_col.offset),
        //              index_col.len);
        //       index_data_offset += index_col.len;
        //     }
        //     have_read += file_handle_->file_hdr_.record_size;
        //   }
        //   auto *tree = sm_manager->get_index_handle(index_);
        //   tree->insert_one_page_data(index_data, page_no, 0, 0 +
        //   have_rec_cnt,
        //                              nullptr);
        // }

        page_no++;
        have_read = 0;
        record_sum.ClearData();
        rid.page_no = page_no;
        rid.slot_no = 0;
        have_rec_cnt = 0;
      }
    }

    // 到最后读完了所有的行之后，如果have_read还有剩余的：
    if (have_read > 0) {
      file_handle_->load_record(page_no, record_sum.data,
                                have_read / file_hdr.record_size, have_read);

      // if (have_index_) {
      //   memset(index_data, 0,
      //          file_hdr.num_records_per_page * index_.col_tot_len);
      //   index_data_offset = 0;
      //   have_read = 0;
      //   for (int k = 0; k < have_rec_cnt; k++) {
      //     for (auto &index_col : index_.cols) {
      //       memcpy(index_data + index_data_offset,
      //              record_sum.data + (have_read + index_col.offset),
      //              index_col.len);
      //       index_data_offset += index_col.len;
      //     }
      //     have_read += file_handle_->file_hdr_.record_size;
      //   }
      //   auto *tree = sm_manager->get_index_handle(index_);
      //   tree->insert_one_page_data(index_data, page_no, 0, 0 + have_rec_cnt,
      //                              nullptr);
      // }

      have_read = 0;
      record_sum.ClearData();
      rid.page_no = page_no;
      rid.slot_no = 0;
      have_rec_cnt = 0;
    }
    // std::cout << "pool start s\n";
    // while (!pool_.is_empty()) {
    //   // std::cout << "pool start one one \n";
    //   std::this_thread::sleep_for(std::chrono::milliseconds(200));
    // }
    // pool_.shutdown();
    // delete[] index_key;
    print_now_time();
    delete[] index_data;
    delete[] index_key;
    file_.close();
  }
  void load_data_test(const char *data_send, Context *context_) {
    print_now_time();
    init(data_send);
    // 经过了初始化之后，接下来应该遍历每一行，把数据插入到数据库里面
    // 然后遍历每一行，

    // ThreadPool pool_;
    // pool_.init();
    auto file_hdr = file_handle_->get_file_hdr();
    file_handle_->file_hdr_.num_pages = 1;
    RmRecord record_sum{file_hdr.record_size};
    int have_read = 0;
    int page_no = 1;
    Rid rid{page_no, 0};
    int have_rec_cnt = 0;
    char *index_key = new char[index_.col_tot_len];
    int index_len = index_.col_tot_len;
    while (std::getline(file_, line_)) {
      while ((!line_.empty()) &&
             (line_.back() == '\r' || line_.back() == '\n')) {
        line_.pop_back();
      }
      if (line_.empty()) {
        break;
      }
      line_.push_back(',');
      // 接下来把line上的数据都放到record上
      //  std::cout << "page_no:" << page_no << std::endl;
      set_record_from_line(record_sum, have_read);
      file_handle_->insert_record(record_sum.data, context_);
      if (have_index_) {
        // std::cout << "加载了索引的数据\n";
        auto *tree = sm_manager->get_index_handle(index_);
        memset(index_key, 0, index_len);
        SV::set_value(index_key, record_sum.data + have_read, index_);
        tree->insert_entry(index_key, rid, context_->txn_);
      }
    }

    print_now_time();
    delete[] index_key;
    file_.close();
  }
  // void test(const char *data_send, Context *context_) {
  //   print_now_time();
  //   // init(data_send);
  //   std::stringstream stream(data_send);
  //   std::string tem;
  //
  //   stream >> tem;
  //   stream >> file_path_;
  //   stream >> tem;
  //   stream >> table_name_;
  //   table_name_.pop_back();
  //   table_ = &sm_manager->db_.get_table(table_name_);
  //   file_handle_ = sm_manager->fhs_[table_name_].get();
  //   have_index_ = false;
  //   if (!table_->indexes.empty()) {
  //     have_index_ = true;
  //     index_ = table_->indexes[0];
  //   }
  //
  //   int recore_size = file_handle_->get_file_hdr().record_size;  // 记录大小
  //   int num_page = file_handle_->get_file_hdr().num_pages;       // 页数
  //   int num_records_per_page =
  //       file_handle_->get_file_hdr().num_records_per_page;
  //   int first_free_page_no = file_handle_->get_file_hdr().first_free_page_no;
  //   // 我们整页整页的往 page里面放数据
  //   if (first_free_page_no == -1) {
  //     file_handle_->create_new_page_handle();
  //     sm_manager->get_bpm()->unpin_page(
  //         {file_handle_->GetFd(),
  //          file_handle_->get_file_hdr().first_free_page_no},
  //         true);
  //     first_free_page_no = file_handle_->file_hdr_.first_free_page_no;
  //   }
  //
  //   int data_offset = 0;  // 用于copy到data里面的offset
  //   char *data = new char[num_records_per_page * recore_size];
  //
  //   // 我们尝试用 getline 来实现 因为更简单一点 虽然上面用read可能会更快
  //   int index_init_len = 1;
  //   // have_index = false;
  //   if (have_index_) {
  //     index_init_len = index_.col_tot_len;
  //   }
  //   char *index_data = new char[index_init_len * num_records_per_page];
  //   int index_data_offset = 0;
  //
  //   std::ifstream csv_data(file_path_, std::ios::in);
  //   std::vector<std::string> words;  // 声明一个字符串向量
  //   std::string word;
  //   std::string line;
  //
  //   if (!csv_data.is_open()) {
  //     throw InternalError("Error: opening file fail");
  //   }
  //
  //   std::istringstream sin;
  //   std::getline(csv_data, line);  // 头信息
  //   int j = 0;
  //   int real_read = 0;
  //   char *p;  // use strtok to splic the val
  //   while (1) {
  //     RmPageHandle page_hdl =
  //         file_handle_->fetch_page_handle(first_free_page_no);
  //     int current_read_line =
  //         num_records_per_page - page_hdl.page_hdr->num_records;
  //     // 这里读取的其实是 current_read_line 和 num_lines 更小的一个
  //     // current_read_line = std::min(current_read_line, num_lines);
  //     // num_lines -= current_read_line;
  //     memset(data, 0, num_records_per_page * recore_size);
  //     data_offset = 0;
  //     real_read = 0;
  //     for (int i = 0; i < current_read_line; i++) {
  //       if (!std::getline(csv_data, line)) {
  //         break;
  //       }
  //       // std::getline(csv_data, line);
  //       real_read++;
  //       // 下面操作可以 优化 后期来处理
  //       // sin.clear();
  //       // sin.str(line);
  //       p = strtok((char *)line.c_str(), ",");
  //       j = 0;
  //       while (p) {
  //         auto &col = table_->cols[j];
  //         switch (col.type) {
  //           case ColType::TYPE_INT: {
  //             *(int *)(data + data_offset) = atoi(p);
  //             break;
  //           }
  //           case ColType::TYPE_FLOAT: {
  //             *(float *)(data + data_offset) = atof(p);
  //             break;
  //           }
  //           case ColType::TYPE_STRING: {
  //             int copy_len = strlen(p);
  //             memcpy(data + data_offset, p, copy_len);
  //             break;
  //           }
  //         }
  //         data_offset += col.len;
  //         j++;
  //         p = strtok(NULL, ",");
  //       }
  //     }
  //
  //     if (real_read == 0) {
  //       break;
  //     }
  //     // 设置 slot
  //     int get_pos = (page_hdl.page_hdr->num_records == 0)
  //                       ? 0
  //                       : (page_hdl.page_hdr->num_records) + 1;
  //     assert(get_pos != num_records_per_page);
  //     char *now_data = page_hdl.get_slot(get_pos);
  //     memcpy(now_data, data, real_read * recore_size);
  //
  //     // 设置 bitmap
  //     for (int i = get_pos; i < real_read + get_pos; i++) {
  //       Bitmap::set(page_hdl.bitmap, i);
  //     }
  //
  //     if (have_index_) {
  //       memset(index_data, 0, num_records_per_page * index_.col_tot_len);
  //       index_data_offset = 0;
  //       data_offset = 0;
  //
  //       for (int k = 0; k < real_read; k++) {
  //         for (auto &index_col : index_.cols) {
  //           memcpy(index_data + index_data_offset,
  //                  data + (data_offset + index_col.offset), index_col.len);
  //           index_data_offset += index_col.len;
  //         }
  //         data_offset += recore_size;
  //       }
  //       auto *tree = sm_manager->get_index_handle(index_);
  //
  //       tree->insert_one_page_data(index_data, first_free_page_no, get_pos,
  //                                  real_read + get_pos, context_->txn_);
  //     }
  //
  //     // 设置新页面
  //     page_hdl.page_hdr->num_records += real_read;
  //     assert(page_hdl.page_hdr->num_records <= num_records_per_page);
  //     if (page_hdl.page_hdr->num_records == num_records_per_page) {
  //       file_handle_->create_new_page_handle();
  //
  //       sm_manager->get_bpm()->unpin_page(
  //           {file_handle_->GetFd(),
  //            file_handle_->get_file_hdr().first_free_page_no},
  //           true);
  //       first_free_page_no = file_handle_->get_file_hdr().first_free_page_no;
  //       // first_free_page_no = file_handle_->check();
  //     }
  //     sm_manager->get_bpm()->unpin_page(page_hdl.page->get_page_id(), true);
  //
  //     // if (!std::getline(csv_data, line))
  //     //{
  //     //     break;
  //     //}
  //   }
  //
  //   delete[] data;
  //   delete[] index_data;
  //
  //   csv_data.close();
  //
  //   // // flush and delete buffer page
  //   // sm_manager->get_rm_manager()->flush_table_page(file_handle_);
  //   // // sm_manager_->get_bpm()->flush_all_pages(file_handle_->GetFd());
  //   // sm_manager->get_bpm()->delete_all_pages(file_handle_->GetFd());
  //   //
  //   // if (have_index_) {
  //   //   sm_manager->get_ix_manager()->flush_index_page(ix_);
  //   //   // delete index buffer page
  //   //   // new 出来的 disk_manager 不仅影响性能,还会与已经存在的产生冲突
  //   //   sm_manager->get_ix_manager()->delete_index_page(ix_);
  //   // }
  //   buffer_pool_manager->flush_all_pages(file_handle_->GetFd());
  //   print_now_time();
  //   // return nullptr;
  // }
};
LoadManager load_manager;

void load_data(std::string data_send, Context *context_) {
  load_manager.load_data(data_send.c_str(), context_);
  return;
}

void *client_handler(void *sock_fd) {
  bool is_output = true;

  int fd = *((int *)sock_fd);
  pthread_mutex_unlock(sockfd_mutex);

  int i_recvBytes;
  // 接收客户端发送的请求
  char data_recv[BUFFER_LENGTH];
  // 需要返回给客户端的结果
  char *data_send = new char[BUFFER_LENGTH];
  // 需要返回给客户端的结果的长度
  int offset = 0;
  // 记录客户端当前正在执行的事务ID
  txn_id_t txn_id = INVALID_TXN_ID;

  std::string output =
      "establish client connection, sockfd: " + std::to_string(fd) + "\n";
  std::cout << output;

  int cnt = 0;
  int lim = -1;
  dfs(0, "create table warehouse (w_id int, name char(8));");
  dfs(1, "insert into warehouse values (10 , 'qweruiop');");
  dfs(2, "insert into warehouse values (534, 'asdfhjkl');");
  dfs(3, "insert into warehouse values (100,'qwerghjk');");
  dfs(4, "insert into warehouse values (500,'bgtyhnmj');");
  dfs(5, "create index warehouse(w_id);");
  dfs(6, "select * from warehouse where w_id = 10;");

  while (true) {
    std::cout << "Waiting for request..." << std::endl;
    memset(data_recv, 0, BUFFER_LENGTH);

    if (cnt <= lim) {
      dfs2(i_recvBytes, cnt, data_recv);
      cnt++;
    } else {
      i_recvBytes = read(fd, data_recv, BUFFER_LENGTH);
    }

    if (i_recvBytes == 0) {
      std::cout << "Maybe the client has closed" << std::endl;
      break;
    }
    if (i_recvBytes == -1) {
      std::cout << "Client read error!" << std::endl;
      break;
    }

    printf("i_recvBytes: %d \n ", i_recvBytes);

    if (strcmp(data_recv, "exit") == 0) {
      std::cout << "Client exit." << std::endl;
      break;
    }
    if (strcmp(data_recv, "crash") == 0) {
      std::cout << "Server crash" << std::endl;
      exit(1);
    }

    // set output_file off
    if (strncmp(data_recv, "set output_file off", 19) == 0) {
      is_output = false;
      memset(data_send, '\0', BUFFER_LENGTH);
      if (write(fd, data_send, offset + 1) == -1) {
        break;
      }
      continue;
    }

    std::cout << "Read from client " << fd << ": " << data_recv << std::endl;

    memset(data_send, '\0', BUFFER_LENGTH);
    offset = 0;

    // 开启事务，初始化系统所需的上下文信息（包括事务对象指针、锁管理器指针、日志管理器指针、存放结果的buffer、记录结果长度的变量）
    Context *context = new Context(lock_manager.get(), log_manager.get(),
                                   nullptr, data_send, &offset);
    context->is_output = is_output;
    context->tx_manager_ = txn_manager.get();
    SetTransaction(&txn_id, context);

    if (strncasecmp(data_recv, "LOAD", 4) == 0) {
      // load_data(data_recv, context);
      // load_manager.test(data_recv, context);
      load_manager.load_data_test(data_recv, context);
      memset(data_send, '\0', BUFFER_LENGTH);
      // 立即刷新页面到磁盘确保数据持久化
      // for (auto &[_, fh] : sm_manager->fhs_) {
      //   buffer_pool_manager->flush_all_pages(fh->GetFd());
      // }
      // for (auto &[_, ih] : sm_manager->ihs_) {
      //   buffer_pool_manager->flush_all_pages(ih->GetFd());
      // }

      if (write(fd, data_send, offset + 1) == -1) {
        break;
      }
      continue;
    }

    // 用于判断是否已经调用了yy_delete_buffer来删除buf
    bool finish_analyze = false;
    pthread_mutex_lock(buffer_mutex);
    YY_BUFFER_STATE buf = yy_scan_string(data_recv);
    if (yyparse() == 0) {
      if (ast::parse_tree != nullptr) {
        try {
          // analyze and rewrite
          std::shared_ptr<Query> query = analyze->do_analyze(ast::parse_tree);
          yy_delete_buffer(buf);
          finish_analyze = true;
          pthread_mutex_unlock(buffer_mutex);
          // 优化器
          std::shared_ptr<Plan> plan = optimizer->plan_query(query, context);
          // portal
          std::shared_ptr<PortalStmt> portalStmt = portal->start(plan, context);
          portal->run(portalStmt, ql_manager.get(), &txn_id, context);
          portal->drop();
        } catch (TransactionAbortException &e) {
          // 事务需要回滚，需要把abort信息返回给客户端并写入output.txt文件中
          std::string str = "abort\n";
          memcpy(data_send, str.c_str(), str.length());
          data_send[str.length()] = '\0';
          offset = str.length();

          // 回滚事务
          txn_manager->abort(context->txn_, log_manager.get());
          std::cout << e.GetInfo() << std::endl;

          if (context->is_output) {
            std::fstream outfile;
            outfile.open("output.txt", std::ios::out | std::ios::app);
            outfile << str;
            outfile.close();
          }
        } catch (RMDBError &e) {
          // 遇到异常，需要打印failure到output.txt文件中，并发异常信息返回给客户端
          std::cerr << e.what() << std::endl;

          memcpy(data_send, e.what(), e.get_msg_len());
          data_send[e.get_msg_len()] = '\n';
          data_send[e.get_msg_len() + 1] = '\0';
          offset = e.get_msg_len() + 1;

          if (context->is_output) {
            // 将报错信息写入output.txt
            std::fstream outfile;
            outfile.open("output.txt", std::ios::out | std::ios::app);
            outfile << "failure\n";
            outfile.close();
          }
        }
      }
    } else {
      if (context->is_output) {
        std::fstream outfile;
        outfile.open("output.txt", std::ios::out | std::ios::app);
        outfile << "failure\n";
        outfile.close();
      }
    }
    if (finish_analyze == false) {
      // std::fstream outfile;
      // outfile.open("output.txt", std::ios::out | std::ios::app);
      // outfile << "failure\n";
      // outfile.close();

      yy_delete_buffer(buf);
      pthread_mutex_unlock(buffer_mutex);
    }
    // future TODO: 格式化 sql_handler.result, 传给客户端
    // send result with fixed format, use protobuf in the future
    if (write(fd, data_send, offset + 1) == -1) {
      break;
    }
    // 如果是单挑语句，需要按照一个完整的事务来执行，所以执行完当前语句后，自动提交事务
    if (context->txn_->get_txn_mode() == false) {
      txn_manager->commit(context->txn_, context->log_mgr_);
    }
  }

  // Clear
  std::cout << "Terminating current client_connection..." << std::endl;
  close(fd);           // close a file descriptor.
  pthread_exit(NULL);  // terminate calling thread!
}

void start_server() {
  // init mutex
  buffer_mutex = (pthread_mutex_t *)malloc(sizeof(pthread_mutex_t));
  sockfd_mutex = (pthread_mutex_t *)malloc(sizeof(pthread_mutex_t));
  pthread_mutex_init(buffer_mutex, nullptr);
  pthread_mutex_init(sockfd_mutex, nullptr);

  int sockfd_server;
  int fd_temp;
  struct sockaddr_in s_addr_in {};

  // 初始化连接
  sockfd_server = socket(AF_INET, SOCK_STREAM, 0);  // ipv4,TCP
  assert(sockfd_server != -1);
  int val = 1;
  setsockopt(sockfd_server, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));

  // before bind(), set the attr of structure sockaddr.
  memset(&s_addr_in, 0, sizeof(s_addr_in));
  s_addr_in.sin_family = AF_INET;
  s_addr_in.sin_addr.s_addr = htonl(INADDR_ANY);
  s_addr_in.sin_port = htons(SOCK_PORT);
  fd_temp =
      bind(sockfd_server, (struct sockaddr *)(&s_addr_in), sizeof(s_addr_in));
  if (fd_temp == -1) {
    std::cout << "Bind error!" << std::endl;
    exit(1);
  }

  fd_temp = listen(sockfd_server, MAX_CONN_LIMIT);
  if (fd_temp == -1) {
    std::cout << "Listen error!" << std::endl;
    exit(1);
  }

  while (!should_exit) {
    std::cout << "Waiting for new connection..." << std::endl;
    pthread_t thread_id;
    struct sockaddr_in s_addr_client {};
    int client_length = sizeof(s_addr_client);

    if (setjmp(jmpbuf)) {
      std::cout << "Break from Server Listen Loop\n";
      break;
    }

    // Block here. Until server accepts a new connection.
    pthread_mutex_lock(sockfd_mutex);
    int sockfd = accept(sockfd_server, (struct sockaddr *)(&s_addr_client),
                        (socklen_t *)(&client_length));
    if (sockfd == -1) {
      std::cout << "Accept error!" << std::endl;
      continue;  // ignore current socket ,continue while loop.
    }

    // 和客户端建立连接，并开启一个线程负责处理客户端请求
    if (pthread_create(&thread_id, nullptr, &client_handler,
                       (void *)(&sockfd)) != 0) {
      std::cout << "Create thread fail!" << std::endl;
      break;  // break while loop
    }
  }

  // Clear
  std::cout << " Try to close all client-connection.\n";
  int ret = shutdown(
      sockfd_server,
      SHUT_WR);  // shut down the all or part of a full-duplex connection.
  if (ret == -1) {
    printf("%s\n", strerror(errno));
  }
  //    assert(ret != -1);
  sm_manager->close_db();
  std::cout << " DB has been closed.\n";
  std::cout << "Server shuts down." << std::endl;
}

int main(int argc, char **argv) {
  // int a, b;
  // a = -1;
  // memcpy(&b, &a, sizeof(int));
  // std::cout << "B: " << b << std::endl;

  // {
  //   std::ofstream out(
  //       "/home/advise/TMP/dbdb2025/dbdb2025/src/test/performance_test/"
  //       "table_data/test1.csv");
  //   if (out.is_open()) {
  //     out <<
  //     "c_id,c_d_id,c_w_id,c_first,c_middle,c_last,c_street_1,c_street_2,"
  //            "c_city,c_state,c_zip,c_phone,c_since,c_credit,c_credit_lim,c_"
  //            "discount,c_balance,c_ytd_payment,c_payment_cnt,c_delivery_cnt,c_"
  //            "data\n";
  //     for (int cid = 1; cid <= 10; cid++) {
  //       for (int id = 1; id <= 100; id++) {
  //         out << id << "," << cid
  //             << ",1,IF18ewTwdBhWe6V2,OE,BARRBARRBARR,20WNNSTuVGNwCF4tF75O,"
  //                "oRney4Fup7fqKmaqipTg,fXeIdMPdHo0NiIFnwfJZ,dn,sCcQ9Ab0G,"
  //                "9671998595202034,2023-07-22 "
  //                "20:50:31,GC,50000,6.5,10.5,10.5,1,0,"
  //                "DfGCDFQDFh2Mh9b3IrAzkbKu6M3ZBYnAJYzatuXglYoyEVPFfg\n";
  //       }
  //     }
  //     out.close();
  //   }
  //
  //   return 0;
  // }

  // {
  //   std::ofstream out(
  //       "/home/advise/TMP/dbdb2025/dbdb2025/src/test/performance_test/"
  //       "table_data/test2.csv");
  //   if (out.is_open()) {
  //     out <<
  //     "w_id,w_name,w_street_1,w_street_2,w_city,w_state,w_zip,w_tax,w_"
  //            "ytd\n";
  //     for (int cid = 1; cid <= 50; cid++) {
  //       out << cid
  //           << ",JxMJvSF3vi,fk2WiYlGBt9aEDHxLBP3,aH1wlrQZNewdbmVzBvSm,"
  //              "jptpvizO4KCfgqvJpW16,JY,GiKpv7CMO,0.125,3000.5\n";
  //     }
  //
  //     out.close();
  //   }
  //   return 0;
  // }

  if (argc != 2) {
    // 需要指定数据库名称
    std::cerr << "Usage: " << argv[0] << " <database>" << std::endl;
    exit(1);
  }

  signal(SIGINT, sigint_handler);
  try {
    std::cout << "\n"
                 "  _____  __  __ _____  ____  \n"
                 " |  __ \\|  \\/  |  __ \\|  _ \\ \n"
                 " | |__) | \\  / | |  | | |_) |\n"
                 " |  _  /| |\\/| | |  | |  _ < \n"
                 " | | \\ \\| |  | | |__| | |_) |\n"
                 " |_|  \\_\\_|  |_|_____/|____/ \n"
                 "\n"
                 "Welcome to RMDB!\n"
                 "Type 'help;' for help.\n"
                 "\n";
    // Database name is passed by args
    std::string db_name = argv[1];
    if (!sm_manager->is_dir(db_name)) {
      // Database not found, create a new one
      sm_manager->create_db(db_name);
    }
    // Open database
    sm_manager->open_db(db_name);

    // recovery database
    recovery->analyze();
    recovery->redo();
    recovery->undo();

    // 开启服务端，开始接受客户端连接
    start_server();
  } catch (RMDBError &e) {
    std::cerr << e.what() << std::endl;
    exit(1);
  }
  return 0;
}
