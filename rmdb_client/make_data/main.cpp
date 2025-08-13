#include <fstream>
#include <iostream>
#include <string>

int main() {
  // 创建并打开 test.sql 文件
  std::ofstream sqlFile("test.sql");
  if (!sqlFile.is_open()) {
    std::cerr << "Error: Could not create test.sql file!" << std::endl;
    return 1;
  }

  // 写入创建表语句
  sqlFile << "CREATE TABLE warehouse1 (w_id INT,name CHAR(8));\n";

  for (int i = 1; i <= 1000; i++) {
    std::string name;

    // 根据不同的 ID 范围设置不同的名称
    if (i == 1) {
      name = "12345678";
    } else if (i == 2) {
      name = "12345278";
    } else if (i >= 3 && i <= 2989) {
      name = "12345678";
    } else if (i >= 2990 && i <= 2999) {
      name = "13345678";
    } else if (i == 3000) {
      name = "34245418";
    }

    sqlFile << "INSERT INTO warehouse1 VALUES(" << i << ", '" << name
            << "');\n";
  }
  sqlFile << "\n";
  //   {
  //     // 关闭文件
  //     sqlFile.close();
  //     std::cout << "test.sql file created successfully!" << std::endl;

  //     return 0;
  //   }
  // 无索引查询部分

  for (int i = 1; i <= 1000; i++) {
    sqlFile << "SELECT * FROM warehouse1 WHERE w_id = " << i << ";\n";
  }

  // 创建索引

  sqlFile << "CREATE INDEX warehouse1(w_id);\n\n";

  // 有索引查询部分

  for (int i = 1; i <= 1000; i++) {
    sqlFile << "SELECT * FROM warehouse1 WHERE w_id = " << i << ";\n";
  }

  // 关闭文件
  sqlFile.close();
  std::cout << "test.sql file created successfully!" << std::endl;

  return 0;
}