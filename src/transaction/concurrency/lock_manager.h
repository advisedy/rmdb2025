/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include <mutex>
#include <condition_variable>
#include "transaction/transaction.h"
// #include "common/context.h"
#include "transaction/transaction_manager.h"
// #include "system/sm_meta.h"
static const std::string GroupLockModeStr[10] = {"NON_LOCK", "IS", "IX", "S", "X", "SIX"};

class DeadlockDetector {
private:
    std::mutex mutex_;

    std::unordered_map<txn_id_t, std::unordered_set<txn_id_t> > wait_for_graph_;

public:
    // 添加等待
    void add_wait_edge(txn_id_t waiter, txn_id_t holder) {
        std::lock_guard<std::mutex> lock(mutex_);
        // if (waiter > holder) {
        //     std::swap(waiter, holder);
        // }
        if (waiter != holder) {
            wait_for_graph_[waiter].insert(holder);
        }
    }

    // 移除等待
    void remove_wait_edge(txn_id_t waiter, txn_id_t holder) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = wait_for_graph_.find(waiter);
        if (it != wait_for_graph_.end()) {
            it->second.erase(holder);
            if (it->second.empty()) {
                wait_for_graph_.erase(it);
            }
        }
    }

    // 检测死锁DFS
    txn_id_t detect_deadlock() {
        std::lock_guard<std::mutex> lock(mutex_);

        std::unordered_set<txn_id_t> visited;
        std::unordered_set<txn_id_t> rec_stack;

        for (const auto &[txn_id, _]: wait_for_graph_) {
            if (visited.find(txn_id) == visited.end()) {
                txn_id_t victim = dfs_detect_cycle(txn_id, visited, rec_stack);
                if (victim != INVALID_TXN_ID) {
                    return victim;
                }
            }
        }
        return INVALID_TXN_ID;
    }

    // 死锁检测
    bool would_cause_deadlock(txn_id_t waiter, txn_id_t holder) {
        std::lock_guard<std::mutex> lock(mutex_);
        // if (waiter > holder) {
        //     std::swap(waiter, holder);
        // }
        // 临时添加边
        wait_for_graph_[waiter].insert(holder);

        // 检测环
        std::unordered_set<txn_id_t> visited;
        std::unordered_set<txn_id_t> rec_stack;
        bool has_cycle = false;

        for (const auto &[txn_id, _]: wait_for_graph_) {
            if (visited.find(txn_id) == visited.end()) {
                if (dfs_detect_cycle(txn_id, visited, rec_stack) != INVALID_TXN_ID) {
                    has_cycle = true;
                    break;
                }
            }
        }

        // 移除临时边
        wait_for_graph_[waiter].erase(holder);
        if (wait_for_graph_[waiter].empty()) {
            wait_for_graph_.erase(waiter);
        }

        return has_cycle;
    }

private:
    // DFS检测环
    txn_id_t dfs_detect_cycle(txn_id_t txn_id,
                              std::unordered_set<txn_id_t> &visited,
                              std::unordered_set<txn_id_t> &rec_stack) {
        visited.insert(txn_id);
        rec_stack.insert(txn_id);

        auto it = wait_for_graph_.find(txn_id);
        if (it != wait_for_graph_.end()) {
            for (txn_id_t neighbor: it->second) {
                if (visited.find(neighbor) == visited.end()) {
                    txn_id_t result = dfs_detect_cycle(neighbor, visited, rec_stack);
                    if (result != INVALID_TXN_ID) {
                        return result;
                    }
                }
                else if (rec_stack.find(neighbor) != rec_stack.end()) {
                    // 找到环，选择ID较小的
                    return std::min(txn_id, neighbor);
                }
            }
        }

        rec_stack.erase(txn_id);
        return INVALID_TXN_ID;
    }
};


class LockManager {
    /* 加锁类型，包括共享锁、排他锁、意向共享锁、意向排他锁、SIX（意向排他锁+共享锁） */
    enum class LockMode { SHARED, EXLUCSIVE, INTENTION_SHARED, INTENTION_EXCLUSIVE, S_IX };

    /* 用于标识加锁队列中排他性最强的锁类型，例如加锁队列中有SHARED和EXLUSIVE两个加锁操作，则该队列的锁模式为X */
    enum class GroupLockMode { NON_LOCK, IS, IX, S, X, SIX};

    /* 事务的加锁申请 */
    class LockRequest {
    public:
        LockRequest(txn_id_t txn_id, LockMode lock_mode)
            : txn_id_(txn_id), lock_mode_(lock_mode), granted_(false) {}

        txn_id_t txn_id_;   // 申请加锁的事务ID
        LockMode lock_mode_;    // 事务申请加锁的类型
        bool granted_;          // 该事务是否已经被赋予锁
    };

    /* 数据项上的加锁队列 */
    class LockRequestQueue {
    public:
        //一个等待加锁的队列
        std::list<LockRequest> request_queue_;  // 加锁队列
        std::condition_variable cv_;            // 条件变量，用于唤醒正在等待加锁的申请，在no-wait策略下无需使用

        //代表当前上的锁的类型
        GroupLockMode group_lock_mode_ = GroupLockMode::NON_LOCK;   // 加锁队列的锁模式

        //记录一下最老的事务id是多少
        txn_id_t oldest_txn_id_{INVALID_TS};
    };

public:
    LockManager() {}

    ~LockManager() {}

    bool lock_shared_on_record(Context *context, std::string tab_name, const Rid &rid) {
        int fd = context->tx_manager_->get_tab_fd(tab_name);
        assert(fd!=-1);
        return lock_shared_on_record(context, rid, fd);
    }

    bool lock_exclusive_on_record(Context *context, std::string tab_name, const Rid &rid) {
        // return false;
        int fd = context->tx_manager_->get_tab_fd(tab_name);
        assert(fd!=-1);
        return lock_exclusive_on_record(context, rid, fd);
    }

    bool lock_shared_on_record(Context *context, const Rid &rid, int tab_fd);

    bool lock_exclusive_on_record(Context *context, const Rid &rid, int tab_fd);

    bool lock_shared_on_table(Transaction* txn, int tab_fd);

    bool lock_exclusive_on_table(Transaction* txn, int tab_fd);

    bool lock_IS_on_table(Transaction* txn, int tab_fd);

    bool lock_IX_on_table(Transaction* txn, int tab_fd);

    bool unlock(Transaction* txn, LockDataId lock_data_id);

    bool unlock(Context *context, std::string tab_name, const Rid &rid) {
        int fd = context->tx_manager_->get_tab_fd(tab_name);
        assert(fd!=-1);
        return unlock(context->txn_, fd, rid, LockDataType::RECORD);
    }

    bool unlock(Transaction *txn, int fd, const Rid &rid, LockDataType type) {
        LockDataId id{fd, rid, type};

        return unlock(txn, id);
    }

    std::list<LockRequest> get_lock_queue(Context *context, std::string tab_name, const Rid &rid) {
        int fd = context->tx_manager_->get_tab_fd(tab_name);
        assert(fd!=-1);
        LockDataId id{fd, rid, LockDataType::RECORD};
        std::unique_lock<std::mutex> lock(latch_);
        if (lock_table_.find(id) == lock_table_.end()) {
            return {};
        }
        std::list<LockRequest> queue = lock_table_.find(id)->second.request_queue_;
        return queue;
    }

    DeadlockDetector deadlock_detector_;

private:
    std::mutex latch_;      // 用于锁表的并发
    std::unordered_map<LockDataId, LockRequestQueue> lock_table_;   // 全局锁表
};


