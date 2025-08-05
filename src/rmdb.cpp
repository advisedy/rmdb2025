/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <iosfwd>
#include <iostream>
#include <netinet/in.h>
#include <readline/history.h>
#include <readline/readline.h>
#include <setjmp.h>
#include <signal.h>
#include <sstream>
#include <string>
#include <unistd.h>

#include "analyze/analyze.h"
#include "errors.h"
#include "optimizer/optimizer.h"
#include "optimizer/plan.h"
#include "optimizer/planner.h"
#include "portal.h"
#include "recovery/log_recovery.h"
#include "system/sm_meta.h"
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

void load_data(std::string data_send) {
  std::stringstream stream(data_send);
  std::string file_path, table_name;
  {

    std::string tem;
    stream >> tem;
    stream >> file_path;
    stream >> tem;
    stream >> table_name;
    table_name.pop_back();
  }
  TabMeta &table = sm_manager->db_.get_table(table_name);
  auto &file_handle = sm_manager->fhs_[table_name];
  std::ifstream file;
  file.open(file_path);
  if (!file.is_open()) {
    // std::cout << "current path:\n";
    // system("pwd");
    // std::cout << "load error\n";
    return;
  }
  std::vector<std::vector<ColMeta>::iterator> col_its;
  std::string line;
  std::getline(file, line);
  while ((!line.empty()) && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
  line.push_back(',');
  //解析line，去提取出来每一列对应的数据是原本table里的哪一列
  {
    // std::cout << "--------\n";
    int pos = 0;
    while (pos < line.size()) {
      int r = line.find(',', pos);
      //把[pos,r)之间的数据搞出来
      std::string col_name = line.substr(pos, r - pos);
      // std::cout << col_name << std::endl;
      auto col_index = table.get_col(col_name);
      col_its.push_back(col_index);
      pos = r + 1;
    }
    // std::cout << "--------\n";

  }
  // char *key = new char [ file_handle->get_file_hdr().record_size];
  char * key =
    new char[file_handle->get_file_hdr().num_records_per_page * file_handle->get_file_hdr().record_size];
  //然后遍历每一行，
  while (std::getline(file, line)) {
    while ((!line.empty()) && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) {
      break;
    }
    line.push_back(',');
    std::vector<Value> values;
    int pos = 0;
    int index = 0;
    // RmRecord rec(file_handle->get_file_hdr().record_size);
    memset(key,0,sizeof(key));
    while (pos < line.size()) {
      int r = line.find(',', pos);
      //把[pos,r)之间的数据搞出来
      Value val;
      std::string tmp1  = line.substr(pos, r - pos);
      // tmp1 = line.substr(pos, r - pos);
      switch (col_its[index]->type) {
        case (ColType::TYPE_FLOAT): {
          float tmp = std::atof(tmp1.data());
          val.init_float(tmp);
          break;
        }
        case (ColType::TYPE_INT): {
          int tmp = std::atoi(tmp1.data());
          val.init_int(tmp);
          break;
        }
        case (ColType::TYPE_STRING): {
          val.init_str(tmp1);
          break;
        }
        default: {
          assert(0);
        }
      }
      //把val写进record里
      {
        auto col = *col_its[index];
        if (col.type != val.type) {
          if (col.type == TYPE_STRING || val.type == TYPE_STRING) {
            throw IncompatibleTypeError(coltype2str(col.type),
                                        coltype2str(val.type));
          }
          if (col.type == TYPE_FLOAT && val.type == TYPE_INT) {
          }
          else {
            throw IncompatibleTypeError(coltype2str(col.type),
                                        coltype2str(val.type));
          }
        }

        if (col.type != val.type) {
          // val是整数，要把他转换成小数类型
          Value tem;

          tem.set_float(val.int_val);
          tem.init_raw(sizeof(float));
          memcpy(key + col.offset, tem.raw->data, col.len);
        }
        else {
          if (val.raw == nullptr) {
            val.init_raw(col.len);
          }
          memcpy(key + col.offset, val.raw->data, col.len);
        }
      }
      // values.push_back(val);
      index++;
      pos = r + 1;
    }

    //要把values写到一个Rmrecord里面

    // for (size_t i = 0; i < values.size(); i++) {
    //   // continue;
    //   auto col = *col_its[i];
    //   auto &val = values[i];
    //   if (col.type != val.type) {
    //     if (col.type == TYPE_STRING || val.type == TYPE_STRING) {
    //       throw IncompatibleTypeError(coltype2str(col.type),
    //                                   coltype2str(val.type));
    //     }
    //     if (col.type == TYPE_FLOAT && val.type == TYPE_INT) {
    //     }
    //     else {
    //       throw IncompatibleTypeError(coltype2str(col.type),
    //                                   coltype2str(val.type));
    //     }
    //   }
    //
    //   if (col.type != val.type) {
    //     // val是整数，要把他转换成小数类型
    //     Value tem;
    //
    //     tem.set_float(val.int_val);
    //     tem.init_raw(sizeof(float));
    //     memcpy(rec.data + col.offset, tem.raw->data, col.len);
    //   }
    //   else {
    //     if (val.raw == nullptr) {
    //       val.init_raw(col.len);
    //     }
    //     memcpy(rec.data + col.offset, val.raw->data, col.len);
    //   }
    // }

    file_handle->insert_record(key, nullptr);

  }
  delete[] key;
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

    if (strncasecmp(data_recv, "LOAD", 4) == 0) {
      load_data(data_recv);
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
    //set output_file off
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
  close(fd); // close a file descriptor.
  pthread_exit(NULL); // terminate calling thread!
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
  sockfd_server = socket(AF_INET, SOCK_STREAM, 0); // ipv4,TCP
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
      continue; // ignore current socket ,continue while loop.
    }

    // 和客户端建立连接，并开启一个线程负责处理客户端请求
    if (pthread_create(&thread_id, nullptr, &client_handler,
                       (void *)(&sockfd)) != 0) {
      std::cout << "Create thread fail!" << std::endl;
      break; // break while loop
    }
  }

  // Clear
  std::cout << " Try to close all client-connection.\n";
  int ret = shutdown(
    sockfd_server,
    SHUT_WR); // shut down the all or part of a full-duplex connection.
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
