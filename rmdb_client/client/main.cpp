#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#define MAX_MEM_BUFFER_SIZE 8192
#define PORT_DEFAULT 8765

bool is_exit_command(std::string &cmd) {
  return cmd == "exit" || cmd == "exit;" || cmd == "bye" || cmd == "bye;";
}

int init_unix_sock(const char *unix_sock_path) {
  int sockfd = socket(PF_UNIX, SOCK_STREAM, 0);
  if (sockfd < 0) {
    fprintf(stderr, "failed to create unix socket. %s", strerror(errno));
    return -1;
  }

  struct sockaddr_un sockaddr;
  memset(&sockaddr, 0, sizeof(sockaddr));
  sockaddr.sun_family = PF_UNIX;
  snprintf(sockaddr.sun_path, sizeof(sockaddr.sun_path), "%s", unix_sock_path);

  if (connect(sockfd, (struct sockaddr *)&sockaddr, sizeof(sockaddr)) < 0) {
    fprintf(stderr,
            "failed to connect to server. unix socket path '%s'. error %s",
            sockaddr.sun_path, strerror(errno));
    close(sockfd);
    return -1;
  }
  return sockfd;
}

int init_tcp_sock(const char *server_host, int server_port) {
  struct hostent *host;
  struct sockaddr_in serv_addr;

  if ((host = gethostbyname(server_host)) == NULL) {
    fprintf(stderr, "gethostbyname failed. errmsg=%d:%s\n", errno,
            strerror(errno));
    return -1;
  }

  int sockfd;
  if ((sockfd = socket(AF_INET, SOCK_STREAM, 0)) == -1) {
    fprintf(stderr, "create socket error. errmsg=%d:%s\n", errno,
            strerror(errno));
    return -1;
  }

  serv_addr.sin_family = AF_INET;
  serv_addr.sin_port = htons(server_port);
  serv_addr.sin_addr = *((struct in_addr *)host->h_addr);
  bzero(&(serv_addr.sin_zero), 8);

  if (connect(sockfd, (struct sockaddr *)&serv_addr, sizeof(struct sockaddr)) ==
      -1) {
    fprintf(stderr, "Failed to connect. errmsg=%d:%s\n", errno,
            strerror(errno));
    close(sockfd);
    return -1;
  }
  return sockfd;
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
int main(int argc, char *argv[]) {
  const char *unix_socket_path = nullptr;
  const char *server_host = "127.0.0.1";
  int server_port = PORT_DEFAULT;
  const char *input_filename = nullptr;  // 新增：输入文件名
  int opt;

  // 添加-f选项用于指定输入文件
  while ((opt = getopt(argc, argv, "s:h:p:f:")) > 0) {
    switch (opt) {
      case 's':
        unix_socket_path = optarg;
        break;
      case 'p':
        char *ptr;
        server_port = (int)strtol(optarg, &ptr, 10);
        break;
      case 'h':
        server_host = optarg;
        break;
      case 'f':  // 处理文件输入选项
        input_filename = optarg;
        break;
      default:
        break;
    }
  }

  if (!input_filename) {
    std::cerr << "Error: No input file specified. Use -f <filename>"
              << std::endl;
    return 1;
  }

  // 打开输入文件
  std::ifstream input_file(input_filename);
  if (!input_file.is_open()) {
    std::cerr << "Error: Could not open file '" << input_filename << "'"
              << std::endl;
    return 1;
  }

  int sockfd;
  if (unix_socket_path != nullptr) {
    sockfd = init_unix_sock(unix_socket_path);
  } else {
    sockfd = init_tcp_sock(server_host, server_port);
  }
  if (sockfd < 0) {
    return 1;
  }

  char recv_buf[MAX_MEM_BUFFER_SIZE];
  std::string line;

  print_now_time();

  // 逐行读取文件并发送
  while (std::getline(input_file, line)) {
    // 移除行尾的换行符（如果有）
    if (!line.empty() && line[line.size() - 1] == '\r') {
      line.erase(line.size() - 1);
    }

    if (line.empty()) continue;  // 跳过空行

    if (is_exit_command(line)) {
      std::cout << "Exit command detected. Stopping execution." << std::endl;
      break;
    }

    // 发送命令
    int send_bytes = write(sockfd, line.c_str(), line.length() + 1);
    if (send_bytes == -1) {
      std::cerr << "send error: " << errno << ":" << strerror(errno)
                << std::endl;
      break;
    }

    // 接收响应
    int len = recv(sockfd, recv_buf, MAX_MEM_BUFFER_SIZE, 0);
    if (len < 0) {
      fprintf(stderr, "Connection was broken: %s\n", strerror(errno));
      break;
    } else if (len == 0) {
      printf("Connection has been closed\n");
      break;
    } else {
      // 打印响应
      for (int i = 0; i < len; i++) {
        if (recv_buf[i] == '\0') break;
        printf("%c", recv_buf[i]);
      }
      printf("\n");
      memset(recv_buf, 0, MAX_MEM_BUFFER_SIZE);
    }
  }
  print_now_time();

  input_file.close();
  close(sockfd);
  printf("File processing completed. Bye.\n");
  return 0;
}