/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL
v2. You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include "execution/executor_cond_help.h"
#include "ix_defs.h"
#include "transaction/transaction.h"
enum class Operation {
  FIND = 0,
  INSERT,
  DELETE
};  // 三种操作：查找、插入、删除

static const bool binary_search = false;

inline int ix_compare(const char *a, const char *b,
                      const std::vector<ColType> &col_types,
                      const std::vector<int> &col_lens) {
  int offset = 0;
  for (size_t i = 0; i < col_types.size(); ++i) {
    int res = EC::compare(a + offset, b + offset, col_types[i], col_lens[i]);
    if (res != 0) return res;
    offset += col_lens[i];
  }
  return 0;
}
/* 管理B+树中的每个节点 */
class IxNodeHandle {
  friend class IxIndexHandle;
  friend class IxScan;

 private:
  const IxFileHdr *file_hdr;  // 节点所在文件的头部信息
  Page *page;                 // 存储节点的页面
  IxPageHdr *
      page_hdr;  // page->data的第一部分，指针指向首地址，长度为sizeof(IxPageHdr)
  char *
      keys;  // page->data的第二部分，指针指向首地址，长度为file_hdr->keys_size，每个key的长度为file_hdr->col_len
  Rid *rids;  // page->data的第三部分，指针指向首地址

 public:
  IxNodeHandle() = default;

  IxNodeHandle(const IxFileHdr *file_hdr_, Page *page_)
      : file_hdr(file_hdr_), page(page_) {
    page_hdr = reinterpret_cast<IxPageHdr *>(page->get_data());
    keys = page->get_data() + sizeof(IxPageHdr);
    rids = reinterpret_cast<Rid *>(keys + file_hdr->keys_size_);
  }

  int get_size() { return page_hdr->num_key; }

  void set_size(int size) { page_hdr->num_key = size; }

  int get_max_size() { return file_hdr->btree_order_ + 1; }

  int get_min_size() { return get_max_size() / 2; }

  int key_at(int i) { return *(int *)get_key(i); }

  /* 得到第i个孩子结点的page_no */
  page_id_t value_at(int i) { return get_rid(i)->page_no; }

  page_id_t get_page_no() { return page->get_page_id().page_no; }

  PageId get_page_id() { return page->get_page_id(); }

  page_id_t get_next_leaf() { return page_hdr->next_leaf; }

  page_id_t get_prev_leaf() { return page_hdr->prev_leaf; }

  page_id_t get_parent_page_no() { return page_hdr->parent; }

  bool is_leaf_page() { return page_hdr->is_leaf; }

  bool is_internal_page() { return !is_leaf_page(); }

  bool is_root_page() { return get_parent_page_no() == INVALID_PAGE_ID; }

  void set_next_leaf(page_id_t page_no) { page_hdr->next_leaf = page_no; }

  void set_prev_leaf(page_id_t page_no) { page_hdr->prev_leaf = page_no; }

  void set_parent_page_no(page_id_t parent) { page_hdr->parent = parent; }

  char *get_key(int key_idx) const {
    return keys + key_idx * file_hdr->col_tot_len_;
  }

  Rid *get_rid(int rid_idx) const { return &rids[rid_idx]; }

  char *get_last_key() { return get_key(get_size() - 1); }

  Rid *get_last_rid() { return get_rid(get_size() - 1); }

  void set_key(int key_idx, const char *key) {
    memcpy(keys + key_idx * file_hdr->col_tot_len_, key,
           file_hdr->col_tot_len_);
  }

  void set_rid(int rid_idx, const Rid &rid) { rids[rid_idx] = rid; }

  int lower_bound(const char *target) const;

  int upper_bound(const char *target) const;

  void insert_pairs(int pos, const char *key, const Rid *rid, int n);

  page_id_t internal_lookup(const char *key);

  bool leaf_lookup(const char *key, Rid **value);

  std::pair<int, int> insert(const char *key, const Rid &value);

  void insert_pair(int pos, const char *key, const Rid *rid) {
    insert_pairs(pos, key, rid, 1);
  }

  // 用于在结点中的指定位置插入单个键值对
  void insert_pair(int pos, const char *key, const Rid &rid) {
    insert_pairs(pos, key, &rid, 1);
  }

  void erase_pair(int pos);

  std::pair<int, int> remove(const char *key);

  /**
   * @brief used in internal node to remove the last key in root node, and
   * return the last child
   *
   * @return the last child
   */
  page_id_t remove_and_return_only_child() {
    assert(get_size() == 1);
    page_id_t child_page_no = value_at(0);
    erase_pair(0);
    assert(get_size() == 0);
    return child_page_no;
  }

  /**
   * @brief
   * 由parent调用，寻找child，返回child在parent中的rid_idx∈[0,page_hdr->num_key)
   * @param child
   * @return int
   */
  int find_child(IxNodeHandle *child) {
    int rid_idx;
    for (rid_idx = 0; rid_idx < page_hdr->num_key; rid_idx++) {
      if (get_rid(rid_idx)->page_no == child->get_page_no()) {
        break;
      }
    }
    assert(rid_idx < page_hdr->num_key);
    return rid_idx;
  }
  bool is_full() { return get_size() >= get_max_size(); }
  /*

  inline int ix_compare(const char *a, const char *b,
                      const std::vector<ColType> &col_types,
                      const std::vector<int> &col_lens) {
  int offset = 0;
  for (size_t i = 0; i < col_types.size(); ++i) {
    int res = ix_compare(a + offset, b + offset, col_types[i], col_lens[i]);
    if (res != 0) return res;
    offset += col_lens[i];
  }
  return 0;
}
  */
  int compare_key(const char *a, const char *b) const {
    return ix_compare(a, b, file_hdr->col_types_, file_hdr->col_lens_);
  }

  int Compare(const char *a, const char *b) const { return compare_key(a, b); }

  int have_key(const char *key) {
    auto pos = lower_bound(key);
    if (pos < get_size() && (compare_key(key, get_key(pos)) == 0)) {
      return pos;
    }
    return -1;
    // if (pos >= page_hdr->num_key || (compare_key(key, get_key(pos)) != 0)) {
    // return false;
    // }
    // return true;
  }
  void init_node() {
    this->page_hdr->next_free_page_no = IX_NO_PAGE;
    this->page_hdr->is_leaf = false;
    this->page_hdr->num_key = 0;
    this->page_hdr->parent = IX_NO_PAGE;
  }
};

/* B+树 */

/*
他的作用：
1.
2.
3.
4.
5.
6.

*/
class IxIndexHandle {
  friend class IxScan;
  friend class IxManager;

 private:
  DiskManager *disk_manager_;
  BufferPoolManager *buffer_pool_manager_;
  int fd_;  // 存储B+树的文件
  IxFileHdr *
      file_hdr_;  // 存了root_page，但其初始化为2（第0页存FILE_HDR_PAGE，第1页存LEAF_HEADER_PAGE）
  std::mutex root_latch_;
  std::unordered_map<char *, Rid> map_;

 public:
  int pre_load_page_no{-1};
  void insert_one_page_data(const char *key, int page_no, int begin_rid,
                            int end_rid, Transaction *t);
  int GetFd() const { return fd_; }
  IxIndexHandle(DiskManager *disk_manager,
                BufferPoolManager *buffer_pool_manager, int fd);

  // for search
  bool get_value(const char *key, std::vector<Rid> *result,
                 Transaction *transaction);

  std::pair<IxNodeHandle *, bool> find_leaf_page(const char *key,
                                                 Operation operation,
                                                 Transaction *transaction,
                                                 bool find_first = false);

  // for insert
  // OK
  page_id_t insert_entry(const char *key, const Rid &value,
                         Transaction *transaction);

  IxNodeHandle *split(IxNodeHandle *node);

  void insert_into_parent(IxNodeHandle *old_node, const char *key,
                          IxNodeHandle *new_node, Transaction *transaction);

  // for delete
  bool delete_entry(const char *key, Transaction *transaction);

  bool coalesce_or_redistribute(IxNodeHandle *node,
                                Transaction *transaction = nullptr,
                                bool *root_is_latched = nullptr);
  bool adjust_root(IxNodeHandle *old_root_node);

  void redistribute(IxNodeHandle *neighbor_node, IxNodeHandle *node,
                    IxNodeHandle *parent, int index);

  bool coalesce(IxNodeHandle **neighbor_node, IxNodeHandle **node,
                IxNodeHandle **parent, int index, Transaction *transaction,
                bool *root_is_latched);

  Iid lower_bound(const char *key);

  Iid upper_bound(const char *key);

  Iid leaf_end() const;

  Iid leaf_begin() const;

  bool have_key(const char *key, Rid &value, Transaction *transaction);

 private:
  // 辅助函数
  void update_root_page_no(page_id_t root) { file_hdr_->root_page_ = root; }

  bool is_empty() const { return file_hdr_->root_page_ == IX_NO_PAGE; }

  // for get/create node
  IxNodeHandle *fetch_node(int page_no) const;

  IxNodeHandle *create_node();

  // for maintain data structure
  void maintain_parent(IxNodeHandle *node);

  void erase_leaf(IxNodeHandle *leaf);

  void release_node_handle(IxNodeHandle &node);

  void maintain_child(IxNodeHandle *node, int child_idx);

  // for index test
  Rid get_rid(const Iid &iid) const;

  int compare_key(const char *a, const char *b) const {
    return ix_compare(a, b, file_hdr_->col_types_, file_hdr_->col_lens_);
  }
  int Compare(const char *a, const char *b) const { return compare_key(a, b); }
  //   void set_prev_leaf(IxNodeHandle *node, IxNodeHandle *node2) {}
  //   void set_next_leaf(IxNodeHandle *node, IxNodeHandle *node2) {}
 public:
  /**
   * @brief 批量加载索引条目，用于提高大量数据插入的性能
   * 使用90%填充率和自底向上递归构建策略
   *
   * @param entries 要插入的键值对，已经按键排序
   * @param transaction 事务指针
   */
  void bulk_load_entries(
      const std::vector<std::pair<std::string, Rid>> &entries,
      Transaction *transaction) {
    if (entries.empty()) {
      return;
    }

    std::scoped_lock{root_latch_};

    // 清空现有索引
    file_hdr_->root_page_ = INVALID_PAGE_ID;
    file_hdr_->first_leaf_ = INVALID_PAGE_ID;
    file_hdr_->last_leaf_ = INVALID_PAGE_ID;

    int sum = entries.size();

    // 计算每个叶子节点的期望容量（90%填充率）
    int expected_leaf_num =
        static_cast<int>((file_hdr_->btree_order_ + 1) * 0.9);
    int blocks = sum / expected_leaf_num + (sum % expected_leaf_num ? 1 : 0);

    // 调整块数量，确保每个叶子节点至少半满
    if (blocks > 1 && (file_hdr_->btree_order_ + 1) / 2 > sum / blocks) {
      --blocks;
    }

    // 如果只需要一个叶子节点
    if (blocks <= 1) {
      auto leaf = create_node();
      leaf->init_node();
      leaf->page_hdr->is_leaf = true;
      leaf->set_parent_page_no(INVALID_PAGE_ID);
      leaf->set_prev_leaf(INVALID_PAGE_ID);
      leaf->set_next_leaf(INVALID_PAGE_ID);

      // 直接填充所有数据
      leaf->page_hdr->num_key = sum;
      for (int i = 0; i < sum; i++) {
        const auto &entry = entries[i];
        memcpy(leaf->get_key(i), entry.first.c_str(), file_hdr_->col_tot_len_);
        *leaf->get_rid(i) = entry.second;
      }

      // 设置为根节点和叶子节点
      file_hdr_->root_page_ = leaf->get_page_no();
      file_hdr_->first_leaf_ = leaf->get_page_no();
      file_hdr_->last_leaf_ = leaf->get_page_no();

      buffer_pool_manager_->unpin_page(leaf->get_page_id(), true);
      return;
    }

    // 分配连续的页面编号用于叶子节点
    page_id_t first_leaf_page_no = file_hdr_->num_pages_;

    // 准备存储每个块的第一个键值对，用于构建父节点
    char *key_temp = new char[blocks * file_hdr_->col_tot_len_];
    Rid *rid_temp = new Rid[blocks];

    // 构建叶子节点层
    int entry_idx = 0;
    IxNodeHandle *prev_leaf = nullptr;

    for (int block_idx = 0; block_idx < blocks; block_idx++) {
      auto leaf = create_node();
      leaf->init_node();
      leaf->page_hdr->is_leaf = true;
      leaf->set_parent_page_no(INVALID_PAGE_ID);

      // 计算当前块应该包含的记录数（负载均衡）
      int records_in_block = sum / blocks;
      if (block_idx < sum % blocks) {
        records_in_block++;
      }

      // 填充叶子节点数据
      leaf->page_hdr->num_key = records_in_block;
      for (int i = 0; i < records_in_block; i++) {
        const auto &entry = entries[entry_idx + i];
        memcpy(leaf->get_key(i), entry.first.c_str(), file_hdr_->col_tot_len_);
        *leaf->get_rid(i) = entry.second;
      }

      // 设置叶子节点链表关系
      if (block_idx == 0) {
        leaf->set_prev_leaf(INVALID_PAGE_ID);
        file_hdr_->first_leaf_ = leaf->get_page_no();
      } else {
        leaf->set_prev_leaf(prev_leaf->get_page_no());
        prev_leaf->set_next_leaf(leaf->get_page_no());
        buffer_pool_manager_->unpin_page(prev_leaf->get_page_id(), true);
      }

      if (block_idx == blocks - 1) {
        leaf->set_next_leaf(INVALID_PAGE_ID);
        file_hdr_->last_leaf_ = leaf->get_page_no();
      }

      // 保存第一个键值对用于构建父节点
      memcpy(key_temp + block_idx * file_hdr_->col_tot_len_, leaf->get_key(0),
             file_hdr_->col_tot_len_);
      rid_temp[block_idx] = {leaf->get_page_no(), 0};

      prev_leaf = leaf;
      entry_idx += records_in_block;
    }

    // unpin最后一个叶子节点
    if (prev_leaf) {
      buffer_pool_manager_->unpin_page(prev_leaf->get_page_id(), true);
    }

    // 递归构建上层节点
    create_upper_parent_nodes(key_temp, rid_temp, first_leaf_page_no + blocks,
                              blocks);

    // 清理临时内存
    delete[] key_temp;
    delete[] rid_temp;
  }
  /**
   * @brief 递归构建上层父节点
   *
   * @param key_temp 子节点的第一个键数组
   * @param rid_temp 子节点的RID数组
   * @param first_parent_page_no 第一个父节点的页面号
   * @param blocks 子节点数量
   */
  void create_upper_parent_nodes(char *key_temp, Rid *rid_temp,
                                 page_id_t first_parent_page_no, int blocks) {
    // 计算上层节点的期望容量（90%填充率）
    int upper_expected_parent_num =
        static_cast<int>((file_hdr_->btree_order_ + 1) * 0.9);
    int upper_blocks = blocks / upper_expected_parent_num +
                       (blocks % upper_expected_parent_num ? 1 : 0);

    // 调整上层块数量，确保每个节点至少半满
    if (upper_blocks > 1 &&
        (file_hdr_->btree_order_ + 1) / 2 > blocks / upper_blocks) {
      --upper_blocks;
    }

    // 如果只需要一个父节点，它就是根节点
    if (upper_blocks <= 1) {
      auto root = create_node();
      root->init_node();
      root->page_hdr->is_leaf = false;
      root->set_parent_page_no(INVALID_PAGE_ID);

      // 填充根节点数据
      root->page_hdr->num_key = blocks;
      for (int i = 0; i < blocks; i++) {
        memcpy(root->get_key(i), key_temp + i * file_hdr_->col_tot_len_,
               file_hdr_->col_tot_len_);
        *root->get_rid(i) = rid_temp[i];

        // 设置子节点的父指针
        auto child = fetch_node(rid_temp[i].page_no);
        child->set_parent_page_no(root->get_page_no());
        buffer_pool_manager_->unpin_page(child->get_page_id(), true);
      }

      file_hdr_->root_page_ = root->get_page_no();
      buffer_pool_manager_->unpin_page(root->get_page_id(), true);
      return;
    }

    // 需要多个父节点，准备递归构建更上层
    char *upper_key_temp = new char[upper_blocks * file_hdr_->col_tot_len_];
    Rid *upper_rid_temp = new Rid[upper_blocks];

    int child_idx = 0;
    for (int parent_idx = 0; parent_idx < upper_blocks; parent_idx++) {
      auto parent = create_node();
      parent->init_node();
      parent->page_hdr->is_leaf = false;
      parent->set_parent_page_no(INVALID_PAGE_ID);

      // 计算当前父节点应该管理的子节点数（负载均衡）
      int children_in_parent = blocks / upper_blocks;
      if (parent_idx < blocks % upper_blocks) {
        children_in_parent++;
      }

      // 填充父节点数据
      parent->page_hdr->num_key = children_in_parent;
      for (int i = 0; i < children_in_parent; i++) {
        memcpy(parent->get_key(i),
               key_temp + child_idx * file_hdr_->col_tot_len_,
               file_hdr_->col_tot_len_);
        *parent->get_rid(i) = rid_temp[child_idx];

        // 设置子节点的父指针
        auto child = fetch_node(rid_temp[child_idx].page_no);
        child->set_parent_page_no(parent->get_page_no());
        buffer_pool_manager_->unpin_page(child->get_page_id(), true);

        child_idx++;
      }

      // 保存第一个键值对用于构建更上层
      memcpy(upper_key_temp + parent_idx * file_hdr_->col_tot_len_,
             parent->get_key(0), file_hdr_->col_tot_len_);
      upper_rid_temp[parent_idx] = {parent->get_page_no(), 0};

      buffer_pool_manager_->unpin_page(parent->get_page_id(), true);
    }

    // 递归构建更上层
    create_upper_parent_nodes(upper_key_temp, upper_rid_temp,
                              first_parent_page_no + upper_blocks,
                              upper_blocks);

    // 清理临时内存
    delete[] upper_key_temp;
    delete[] upper_rid_temp;
  }
};