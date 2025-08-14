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

#include <atomic>
#include <functional>
#include <optional>
#include <shared_mutex>
#include <unordered_map>

#include "recovery/log_manager.h"
#include "transaction.h"
#include "watermark.h"
// #include "concurrency/lock_manager.h"
#include "common/exception.h"
#include "system/sm_manager.h"

/* 系统采用的并发控制算法，当前题目中要求两阶段封锁并发控制算法 */
enum class ConcurrencyMode { TWO_PHASE_LOCKING = 0, BASIC_TO, MVCC };

struct InsertValue {
  TabMeta table_;
  RmRecord record_;
  InsertValue() = default;
  InsertValue(TabMeta table, const RmRecord &record)
      : table_(table), record_(record) {}
};

struct WriteInGap {
  timestamp_t l_;
  timestamp_t r_;

  std::vector<Condition> del_conds_;
  std::vector<Condition> update_conds_;

  std::vector<InsertValue> insert_values_;

  WriteInGap() = default;

  WriteInGap(timestamp_t l, timestamp_t r = -1) : l_(l), r_(r) {
    del_conds_.clear();
    update_conds_.clear();
    insert_values_.clear();
  }

  bool is_contact(timestamp_t x, timestamp_t y) {
    if (y == -1) {
      if (r_ == -1) {
        return true;
      } else {
        return (x <= r_);
      }
    } else {
      if (r_ == -1) {
        return (l_ <= y);
      } else {
        timestamp_t ll = std::max(l_, x);
        timestamp_t rr = std::min(r_, y);
        return (ll <= rr);
      }
    }
  }
};

/// 版本链中的第一个撤销链接，将表堆元组链接到撤销日志。
struct VersionUndoLink {
  /** 版本链中的下一个版本。 */
  UndoLink prev_;

  // 如果当它是false的时候，就代表被commit了，也就是被正式载入数据库里了。
  bool in_progress_{true};

  friend auto operator==(const VersionUndoLink &a, const VersionUndoLink &b) {
    return a.prev_ == b.prev_ && a.in_progress_ == b.in_progress_;
  }

  friend auto operator!=(const VersionUndoLink &a, const VersionUndoLink &b) {
    return !(a == b);
  }

  inline static std::optional<VersionUndoLink> FromOptionalUndoLink(
      std::optional<UndoLink> undo_link) {
    if (undo_link.has_value()) {
      return VersionUndoLink{*undo_link};
    }
    return std::nullopt;
  }
};

class LockManager;

class TransactionManager {
 public:
  explicit TransactionManager(
      LockManager *lock_manager, SmManager *sm_manager,
      ConcurrencyMode concurrency_mode = ConcurrencyMode::TWO_PHASE_LOCKING) {
    std::cout << "tx_ sm_manager\n";
    sm_manager_ = sm_manager;
    if (sm_manager_ == nullptr) {
      std::cout << "sm_manager error\n";
    }
    lock_manager_ = lock_manager;
    concurrency_mode_ = concurrency_mode;
  }

  ~TransactionManager() = default;

  Transaction *begin(Transaction *txn, LogManager *log_manager);

  void commit(Transaction *txn, LogManager *log_manager);

  void abort(Transaction *txn, LogManager *log_manager);

  ConcurrencyMode get_concurrency_mode() { return concurrency_mode_; }

  void set_concurrency_mode(ConcurrencyMode concurrency_mode) {
    concurrency_mode_ = concurrency_mode;
  }

  LockManager *get_lock_manager() { return lock_manager_; }

  /**
   * @description: 获取事务ID为txn_id的事务对象
   * @return {Transaction*} 事务对象的指针
   * @param {txn_id_t} txn_id 事务ID
   */
  Transaction *get_transaction(txn_id_t txn_id) {
    if (txn_id == INVALID_TXN_ID) return nullptr;

    // std::unique_lock<std::mutex> lock(latch_);
    std::shared_lock lock(txn_map_mutex_);
    if (TransactionManager::txn_map.find(txn_id) ==
        TransactionManager::txn_map.end()) {
      return nullptr;
    }
    // assert(TransactionManager::txn_map.find(txn_id) !=
    // TransactionManager::txn_map.end());
    auto *res = TransactionManager::txn_map[txn_id];
    lock.unlock();
    assert(res != nullptr);
    assert(res->get_thread_id() == std::this_thread::get_id());

    return res;
  }

  static std::unordered_map<txn_id_t, Transaction *>
      txn_map;  // 全局事务表，存放事务ID与事务对象的映射关系
  std::shared_mutex txn_map_mutex_;

  static std::unordered_map<txn_id_t, Transaction *>
      txn_map_alive_;  // 放的是活着的事务
  std::shared_mutex txn_map_alive_mutex_;

  void set_next_txn_id(txn_id_t next_txn_id) {
    next_txn_id_.store(next_txn_id);
  }

  /** ------------------------以下函数仅可能在MVCC当中使用------------------------------------------*/

  /**
   * 创建一个undolog，在manager里面添加，并且在事务里面也要添加
   */
  auto MVCCCreateUndoLog(Context *context, const Rid &rid, bool is_deleted,
                         const std::vector<bool> &modified_fields,
                         const RmRecord &record, std::string tab_name,
                         bool is_insert = false, const RmRecord &old_rec = {})
      -> UndoLink;

  /**
   * 创建一个undolog，在manager里面添加，并且在事务里面也要添加
   * 这个有个不同的地方在于，这个是在commit的时候创建的undoLog，顺便可以更新version_link
   * 这里的事务的时间戳是提交的时间戳，同时更新的version_link里的in_prpgress的值是false
   */
  auto MVCCCreateCommitUndoLog(Context *context, const Rid &rid,
                               bool is_deleted,
                               const std::vector<bool> &modified_fields,
                               const RmRecord &record, std::string tab_name,
                               timestamp_t tim) -> UndoLink;

  /**
   * 主要是获取到当前的rmrecord对于当前的事务来说是可以获取到的（可见的)。
   * 主要是在扫描算子里面被调用
   * 实现大概思路：
   *      找到对应的历史版本（利用version_info_)
   *      然后之前回退，如果时间戳合适的话，就
   */
  auto MVCCGetOKRecord(Context *context, const std::string &tab_name,
                       const Rid &rid, RmRecord record)
      -> std::unique_ptr<RmRecord>;

  auto MVCCGetUndoLink(Context *context, const std::string &tab_name,
                       const Rid &rid) -> std::optional<UndoLink>;

  auto MVCCCheckConfilct(Context *context, const Rid &rid,
                         const std::string &tab_name) -> bool;

  /**
   * @brief 更新一个撤销链接，该链接将表堆元组与第一个撤销日志连接起来。
   * 在更新之前，将调用 `check` 函数以确保有效性。
   */
  bool UpdateUndoLink(
      Rid rid, std::optional<UndoLink> prev_link,
      std::function<bool(std::optional<UndoLink>)> &&check = nullptr);

  /**
   * @brief 更新一个撤销链接，该链接将表堆元组与第一个撤销日志连接起来。
   * 在更新之前，将调用 `check` 函数以确保有效性。
   */
  bool UpdateVersionLink(
      const std::string &tab_name, Rid rid,
      std::optional<VersionUndoLink> prev_version,
      std::function<bool(std::optional<VersionUndoLink>)> &&check = nullptr);

  struct Key1 {
    std::string tab_name_;
    Rid rid;

    friend bool operator==(const Key1 &q1, const Key1 &q2) {
      return q1.tab_name_ == q2.tab_name_ && q1.rid.page_no == q2.rid.page_no;
    }
  };

  struct Key1Hash {
    size_t operator()(const Key1 &x) const {
      static constexpr size_t GOLDEN_RATIO = 0x9e3779b97f4a7c15ull;
      size_t h1 = std::hash<int>{}(x.rid.page_no);
      size_t h2 = std::hash<std::string>{}(x.tab_name_);
      h2 += GOLDEN_RATIO + (h1 << 6) + (h1 >> 2);
      return h1 ^ h2;
    }
  };

  struct Key2 {
    std::string tab_name_;
    Rid rid;

    friend bool operator==(const Key2 &q1, const Key2 &q2) {
      return (q1.tab_name_ == q2.tab_name_ &&
              q1.rid.slot_no == q2.rid.slot_no &&
              q1.rid.page_no == q2.rid.page_no);
    }
  };

  struct Key2Hash {
    size_t operator()(const Key2 &x) const {
      static constexpr size_t GOLDEN_RATIO = 0x9e3779b97f4a7c15ull;
      size_t h1 = std::hash<int>{}(x.rid.slot_no);
      size_t h2 = std::hash<std::string>{}(x.tab_name_);
      h2 += GOLDEN_RATIO + (h1 << 6) + (h1 >> 2);
      return h1 ^ h2;
    }
  };

  /**
   * 主要是在获取pageid从而获取page_version_info的时候起作用
   * @param sm_manager
   * @param tab_name
   * @param rid
   * @return
   */
  std::optional<Key1> get_pageId(const std::string &tab_name, const Rid &rid) {
    // std::shared_lock lock(sm_manager_->fhs_shared_mutex_);
    // auto it = sm_manager_->fhs_.find(tab_name);
    // if (it == sm_manager_->fhs_.end()) {
    // return std::nullopt;
    // }
    // auto &file_handle = it->second;
    // PageId id{file_handle->GetFd(), rid.page_no};
    Key1 id{tab_name, rid};
    return id;
  }

  int get_tab_fd(const std::string &tab_name) {
    std::shared_lock lock(sm_manager_->fhs_shared_mutex_);
    auto it = sm_manager_->fhs_.find(tab_name);
    if (it == sm_manager_->fhs_.end()) {
      return -1;
    }
    auto &file_handle = it->second;
    return file_handle->GetFd();
  }

  /** @brief 获取表堆元组的第一个撤销日志。 */
  std::optional<UndoLink> GetUndoLink(Rid rid);

  /** @brief 获取表堆元组的第一个撤销日志。*/
  std::optional<VersionUndoLink> GetVersionLink(const std::string &tab_name,
                                                Rid rid);

  /** @brief 访问事务撤销日志缓冲区并获取撤销日志。如果事务不存在，返回
   * nullopt。 如果索引超出范围仍然会抛出异常。 */
  std::optional<UndoLog> GetUndoLogOptional(UndoLink link);

  /** @brief 访问事务撤销日志缓冲区并获取撤销日志。除非访问当前事务缓冲区，
   * 否则应该始终调用此函数以获取撤销日志，而不是手动检索事务 shared_ptr
   * 并访问缓冲区。 */
  auto GetUndoLog(UndoLink link) -> std::optional<UndoLog>;

  /** @brief 获取系统中的最低读时间戳。 */
  timestamp_t GetWatermark();

  /** @brief 垃圾回收。仅在所有事务都未访问时调用。 */
  void GarbageCollection();

  struct PageVersionInfo {
    std::shared_mutex mutex_;
    /** 存储所有槽的先前版本信息。注意：不要使用 `[x]` 来访问它，因为
     * 即使不存在也会创建新元素。请使用 `find` 来代替。
     */
    // int 类型，是slot_no的类型
    std::unordered_map<Key2, VersionUndoLink, Key2Hash> prev_version_;
  };

  /** 保护版本信息 */
  std::shared_mutex version_info_mutex_;
  /** 存储表堆中每个元组的先前版本。 */
  std::unordered_map<Key1, std::shared_ptr<PageVersionInfo>, Key1Hash>
      version_info_;

  std::unordered_map<txn_id_t, bool> txn_state_map_;

  std::vector<Condition> del_conds_;
  std::vector<Condition> update_conds_;

  std::vector<InsertValue> insert_values_;

 public:
  static std::unordered_map<txn_id_t, WriteInGap> txn_map_write_in_gap_;
  std::shared_mutex txn_map_write_in_gap_mutex_;

  void add_insert_write_in_gap(txn_id_t id, InsertValue one) {
    std::unique_lock lock(txn_map_write_in_gap_mutex_);
    assert(txn_map_write_in_gap_.find(id) != txn_map_write_in_gap_.end());
    txn_map_write_in_gap_[id].insert_values_.push_back(one);
  }
  void add_del_write_in_gap(txn_id_t id, Condition one) {
    std::unique_lock lock(txn_map_write_in_gap_mutex_);
    assert(txn_map_write_in_gap_.find(id) != txn_map_write_in_gap_.end());
    txn_map_write_in_gap_[id].del_conds_.push_back(one);
  }
  void add_update_write_in_gap(txn_id_t id, Condition one) {
    std::unique_lock lock(txn_map_write_in_gap_mutex_);
    assert(txn_map_write_in_gap_.find(id) != txn_map_write_in_gap_.end());
    txn_map_write_in_gap_[id].update_conds_.push_back(one);
  }

  WriteInGap get_contact_write_gap(txn_id_t id) {
    std::shared_lock lock(txn_map_write_in_gap_mutex_);

    WriteInGap res{-1, -1};

    timestamp_t l = txn_map_write_in_gap_[id].l_,
                r = txn_map_write_in_gap_[id].r_;
    for (auto [_, tem] : txn_map_write_in_gap_) {
      if (!tem.is_contact(l, r)) {
        continue;
      }
      if (_ == id) {
        continue;
      }
      for (auto one : tem.del_conds_) {
        res.del_conds_.push_back(one);
      }
      for (auto one : tem.insert_values_) {
        res.insert_values_.push_back(one);
      }
      for (auto one : tem.update_conds_) {
        res.update_conds_.push_back(one);
      }
    }
    return res;
  }

 private:
  ConcurrencyMode
      concurrency_mode_;  // 事务使用的并发控制算法，目前只需要考虑2PL
  std::atomic<txn_id_t> next_txn_id_{0};        // 用于分发事务ID
  std::atomic<timestamp_t> next_timestamp_{0};  // 用于分发事务时间戳
  std::mutex latch_;                            // 用于txn_map的并发
  SmManager *sm_manager_{nullptr};
  LockManager *lock_manager_;

  std::atomic<timestamp_t> last_commit_ts_{0};  // 最后提交的时间戳,仅用于MVCC
  Watermark running_txns_{
      0};  // 存储所有正在运行事务的读取时间戳，以便于垃圾回收，仅用于MVCC
};
