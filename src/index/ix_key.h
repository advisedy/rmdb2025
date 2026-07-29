/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
Physical index key = user index columns || page_no || slot_no.
Callers only use the encode / seal / full_len APIs below. */
#pragma once

#include <climits>
#include <cstring>

#include "defs.h"
#include "record/rm_defs.h"
#include "system/sm_meta.h"

class IndexKey {
 private:
  static constexpr int kRidSuffixLen = static_cast<int>(sizeof(int) * 2);

 public:
  static Rid rid_min() { return Rid{INT_MIN, INT_MIN}; }
  static Rid rid_max() { return Rid{INT_MAX, INT_MAX}; }

  // 传递的是业务key的len，返回这个IndexKey总长度
  static int full_len(int user_len) { return user_len + kRidSuffixLen; }

  static void encode_record(char *dst, const char *rec_data,
                            const IndexMeta &index, const Rid &rid) {
    int off = 0;
    for (const auto &col : index.cols) {
      std::memcpy(dst + off, rec_data + col.offset, col.len);
      off += col.len;
    }
    append_rid(dst, index.col_tot_len, rid);
  }

  // 把一个record上对应的索引 给加上对应的rid 编码成IndexKey
  static void encode_record(char *dst, const RmRecord &rec,
                            const IndexMeta &index, const Rid &rid) {
    encode_record(dst, rec.data, index, rid);
  }

  /**
   * 业务 key 前缀的下界/上界全键（rid 取最小/最大）。
   * 用于 get_value_user_key：枚举同一业务 key 下所有 rid。
   */
  static void encode_user_key_lower(char *dst, const char *user_key,
                                    int user_len) {
    std::memcpy(dst, user_key, user_len);
    append_rid(dst, user_len, rid_min());
  }

  static void encode_user_key_upper(char *dst, const char *user_key,
                                    int user_len) {
    std::memcpy(dst, user_key, user_len);
    append_rid(dst, user_len, rid_max());
  }

  // 在 key 后面加上rid
  static void append_rid(char *key, int user_len, const Rid &rid) {
    std::memcpy(key + user_len, &rid.page_no, sizeof(int));
    std::memcpy(key + user_len + static_cast<int>(sizeof(int)), &rid.slot_no,
                sizeof(int));
  }
};
