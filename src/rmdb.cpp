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
#include "execution/executor_cond_help.h"
#include "index/ix_key.h"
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
// #define INDEX 1
#define NO_INDEX 1
// #define RECORD 1
static bool should_exit = false;

// 当前时间: 2025-08-14 02:48:46
// 当前时间: 2025-08-14 02:51:43
// 本地自测：load耗时3min

//  构建全局所需的管理器对象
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

  void set_record_from_line(char *rec, int have_read) {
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
          memcpy(rec + have_read + col.offset, &tmp, col.len);
          break;
        }
        case (ColType::TYPE_INT): {
          int tmp = std::atoi(tmp1.data());
          memcpy(rec + have_read + col.offset, &tmp, col.len);
          break;
        }
        case (ColType::TYPE_STRING): {
          memcpy(rec + have_read + col.offset, tmp1.data(), col.len);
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
  // record批量，索引没有批量
  void load_data_no_index(const char *data_send, Context *context_) {
    print_now_time();
    init(data_send);
    // 经过了初始化之后，接下来应该遍历每一行，把数据插入到数据库里面
    // 然后遍历每一行，

    // ThreadPool pool_;
    // pool_.init();
    auto file_hdr = file_handle_->get_file_hdr();

    int read_rec_size = file_hdr.record_size * file_hdr.num_records_per_page;
    char *read_rec = new char[read_rec_size];
    int have_read = 0;

    Rid rid{1, 0};
    int index_len = IndexKey::full_len(index_.col_tot_len);
    char *index_key = new char[index_len];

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
      set_record_from_line(read_rec, have_read);

      if (have_index_) {
        auto *tree = sm_manager->get_index_handle(index_);
        memset(index_key, 0, index_len);
        IndexKey::encode_record(index_key, read_rec + have_read, index_, rid);
        tree->insert_entry(index_key, rid, context_->txn_);
      }

      have_read += file_hdr.record_size;
      rid.slot_no++;

      if (rid.slot_no >= file_hdr.num_records_per_page) {
        file_handle_->load_record(rid.page_no, read_rec,
                                  file_hdr.num_records_per_page, have_read);
        have_read = 0;
        rid.page_no++;
        rid.slot_no = 0;
      }
    }

    // 到最后读完了所有的行之后，如果have_read还有剩余的：
    if (rid.slot_no > 0) {
      file_handle_->load_record(rid.page_no, read_rec, rid.slot_no, have_read);
    }

    print_now_time();

    delete[] index_key;
    delete[] read_rec;
    file_.close();
  }

  // 都没有批量
  void load_data_no_record(const char *data_send, Context *context_) {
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
    char *index_key = new char[IndexKey::full_len(index_.col_tot_len)];
    int index_len = IndexKey::full_len(index_.col_tot_len);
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
      set_record_from_line(record_sum.data, have_read);
      file_handle_->insert_record(record_sum.data, context_);
      if (have_index_) {
        // std::cout << "加载了索引的数据\n";
        auto *tree = sm_manager->get_index_handle(index_);
        memset(index_key, 0, index_len);
        IndexKey::encode_record(index_key, record_sum.data + have_read, index_,
                                rid);
        tree->insert_entry(index_key, rid, context_->txn_);
      }
      rid.slot_no++;
      if (rid.slot_no >= file_handle_->file_hdr_.num_records_per_page) {
        rid.page_no++;
        rid.slot_no = 0;
      }
    }

    print_now_time();
    delete[] index_key;
    file_.close();
  }

  void load_data_index(const char *data_send, Context *context_) {
    print_now_time();
    init(data_send);
    // 经过了初始化之后，接下来应该遍历每一行，把数据插入到数据库里面
    // 然后遍历每一行，

    auto file_hdr = file_handle_->get_file_hdr();

    int read_rec_size = file_hdr.record_size * file_hdr.num_records_per_page;
    char *read_rec = new char[read_rec_size];
    int have_read = 0;

    Rid rid{1, 0};
    // int index_len = index_.col_tot_len;
    // char *index_key = new char[index_len];
    char *index_data =
        new char[file_hdr.num_records_per_page * index_.col_tot_len];
    int index_data_offset = 0;
    int have_rec_cnt = 0;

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
      set_record_from_line(read_rec, have_read);

      have_read += file_hdr.record_size;
      rid.slot_no++;
      have_rec_cnt++;

      if (rid.slot_no >=
          file_hdr
              .num_records_per_page) {  // 如果内容已经足够插入一整个page的话
        file_handle_->load_record(rid.page_no, read_rec,
                                  file_hdr.num_records_per_page, have_read);
        if (have_index_) {
          memset(index_data, 0,
                 file_hdr.num_records_per_page * index_.col_tot_len);
          index_data_offset = 0;
          have_read = 0;
          for (int k = 0; k < have_rec_cnt;
               k++) {  // 提取出来已经读取的record的关于索引的key的部分
            for (auto &index_col : index_.cols) {
              memcpy(index_data + index_data_offset,
                     read_rec + (have_read + index_col.offset), index_col.len);
              index_data_offset += index_col.len;
            }
            have_read += file_handle_->file_hdr_.record_size;
          }
          auto *tree = sm_manager->get_index_handle(index_);
          tree->load_page_data(index_data, rid.page_no, 0, 0 + have_rec_cnt,
                               nullptr);
        }
        have_read = 0;
        rid.page_no++;
        rid.slot_no = 0;
        have_rec_cnt = 0;
      }
    }

    // 到最后读完了所有的行之后，如果have_read还有剩余的：
    if (rid.slot_no > 0) {
      file_handle_->load_record(rid.page_no, read_rec, rid.slot_no, have_read);

      if (have_index_) {
        memset(index_data, 0,
               file_hdr.num_records_per_page * index_.col_tot_len);
        index_data_offset = 0;
        have_read = 0;
        for (int k = 0; k < have_rec_cnt; k++) {
          for (auto &index_col : index_.cols) {
            memcpy(index_data + index_data_offset,
                   read_rec + (have_read + index_col.offset), index_col.len);
            index_data_offset += index_col.len;
          }
          have_read += file_handle_->file_hdr_.record_size;
        }
        auto *tree = sm_manager->get_index_handle(index_);
        tree->load_page_data(index_data, rid.page_no, 0, 0 + have_rec_cnt,
                             nullptr);
      }
    }

    print_now_time();

    // delete[] index_key;
    delete[] read_rec;
    delete[] index_data;
    file_.close();
  }
};
LoadManager load_manager;

// void load_data(std::string data_send, Context *context_) {
// load_manager.load_data(data_send.c_str(), context_);
// return;
// }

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
      // load_manager.load_data_test(data_recv, context);
#ifdef INDEX
      load_manager.load_data_index(data_recv, context);
#endif

#ifdef NO_INDEX
      load_manager.load_data_no_index(data_recv, context);
#endif

#ifdef RECORD
      load_manager.load_data_no_record(data_recv, context);
#endif
      memset(data_send, '\0', BUFFER_LENGTH);
      // 立即刷新页面到磁盘确保数据持久化
      for (auto &[_, fh] : sm_manager->fhs_) {
        buffer_pool_manager->flush_all_pages(fh->GetFd());
      }
      for (auto &[_, ih] : sm_manager->ihs_) {
        buffer_pool_manager->flush_all_pages(ih->GetFd());
      }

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
  struct sockaddr_in s_addr_in{};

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
    struct sockaddr_in s_addr_client{};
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

    // 刷脏页之前先把log刷出去
    buffer_pool_manager->set_before_flush_hook(
        []() { log_manager->flush_log_to_disk(); });

    // 没有db.log就建一个；有的话把global_lsn接上
    if (disk_manager->get_file_size(LOG_FILE_NAME) < 0) {
      try {
        disk_manager->create_file(LOG_FILE_NAME);
      } catch (...) {
        // 文件可能已经在了
      }
    }
    log_manager->init_global_lsn_from_disk();

    // 故障恢复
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
