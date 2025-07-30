/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "lock_manager.h"
#include <algorithm>
/**
 * @description: 申请行级共享锁
 * @return {bool} 加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {Rid&} rid 加锁的目标记录ID 记录所在的表的fd
 * @param {int} tab_fd
 */
bool LockManager::lock_shared_on_record(Context *context, const Rid &rid, int tab_fd) {

    std::unique_lock lock(latch_);
    Transaction *txn = context->txn_;

    // std::unique_lock<std::mutex> lock(latch_);
    if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
        return false;
    }

    LockDataId lock_data_id(tab_fd, rid, LockDataType::RECORD);
    if (lock_table_.count(lock_data_id) == 0) {
        lock_table_.emplace(std::piecewise_construct,
                            std::forward_as_tuple(lock_data_id),
                            std::forward_as_tuple());
    }

    LockRequest request(txn->get_transaction_id(), LockMode::SHARED);
    LockRequestQueue &lock_queue = lock_table_[lock_data_id];

    // 检查是否已有锁
    for (auto request_one: lock_queue.request_queue_) {
        if (request_one.txn_id_ == txn->get_transaction_id()) {
            return true;
        }
    }

    // 直接获得
    if (lock_queue.group_lock_mode_ == GroupLockMode::S || lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK) {
        txn->get_lock_set()->emplace(lock_data_id);
        lock_queue.group_lock_mode_ = GroupLockMode::S;
        request.granted_ = true;
        lock_queue.request_queue_.emplace_back(request);
    }
    else {
        // 比较时间戳
        auto min_txn_id = std::min_element(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
                                           [](const LockRequest &request1, const LockRequest &request2) {
                                               return request1.txn_id_ < request2.txn_id_;
                                           })->txn_id_;

        auto last_trx = TransactionManager::txn_map[min_txn_id];
        if (last_trx->get_start_ts() >= txn->get_start_ts()) {
            // 老事务等
            lock_queue.cv_.wait(lock, [&]() {
                return (lock_queue.group_lock_mode_ == GroupLockMode::S ||
                        lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK);
            });
        }
        else {
            // 新事务回滚
            throw TransactionAbortException(txn->get_transaction_id(), AbortReason::DEADLOCK_PREVENTION);
        }
    }
    return true;

    // if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
    //     return false;
    // }
    //
    // LockDataId lock_data_id(tab_fd, rid, LockDataType::RECORD);
    // if (lock_table_.count(lock_data_id) == 0) {
    //     lock_table_.emplace(std::piecewise_construct,
    //                         std::forward_as_tuple(lock_data_id),
    //                         std::forward_as_tuple());
    //     // return true;
    // }
    //
    // LockRequestQueue &lock_queue = lock_table_[lock_data_id];
    // LockRequest request(txn->get_transaction_id(), LockMode::SHARED);
    //
    //
    // //如果新等老，那么直接抛出异常
    // if (!lock_queue.request_queue_.empty()) {
    //     std::shared_lock lock(context->tx_manager_->txn_map_mutex_);
    //     auto one = TransactionManager::txn_map[lock_queue.oldest_txn_id_];
    //     if (one->get_start_ts() < txn->get_start_ts()) {
    //         throw TransactionAbortException(txn->get_transaction_id(), AbortReason::DEADLOCK_PREVENTION);
    //     }
    // }
    //
    // // 检查是否有写锁
    // for (const auto &req: lock_queue.request_queue_) {
    //     if (req.lock_mode_ != LockMode::SHARED && req.granted_) {
    //         return false; // 有写锁，不能加共享锁
    //     }
    // }
    //
    // // 检查自己是否已有锁
    // for (auto request_one: lock_queue.request_queue_) {
    //     if (request_one.txn_id_ == txn->get_transaction_id()) {
    //         return true;
    //     }
    // }
    //
    // if (lock_queue.group_lock_mode_ != GroupLockMode::S &&
    //     lock_queue.group_lock_mode_ != GroupLockMode::NON_LOCK) {
    //     // 只可能是老事务等新事务,之前判断过了
    //     lock_queue.cv_.wait(lock, [&]() {
    //         return (lock_queue.group_lock_mode_ == GroupLockMode::S ||
    //                 lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK);
    //     });
    // }
    //
    // txn->get_lock_set()->emplace(lock_data_id);
    // lock_queue.group_lock_mode_ = GroupLockMode::S;
    // request.granted_ = true;
    // lock_queue.request_queue_.emplace_back(request);
    //
    // // lock_queue.oldest_txn_id_ = std::min(lock_queue.oldest_txn_id_, txn->get_start_ts());
    //
    // // 更新最老事务ID
    // if (lock_queue.oldest_txn_id_ == INVALID_TXN_ID || txn->get_transaction_id() < lock_queue.oldest_txn_id_) {
    //     lock_queue.oldest_txn_id_ = txn->get_transaction_id();
    // }
    //
    // return true;
}

/**
 * @description: 申请行级排他锁
 * @return {bool} 加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {Rid&} rid 加锁的目标记录ID
 * @param {int} tab_fd 记录所在的表的fd
 */
bool LockManager::lock_exclusive_on_record(Context *context, const Rid &rid, int tab_fd) {

    std::unique_lock lock(latch_);
    Transaction *txn = context->txn_;

    if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
        return false;
    }

    LockDataId lock_data_id(tab_fd, rid, LockDataType::RECORD);
    if (lock_table_.count(lock_data_id) == 0) {
        lock_table_.emplace(std::piecewise_construct,
                            std::forward_as_tuple(lock_data_id),
                            std::forward_as_tuple());
    }

    LockRequest request(txn->get_transaction_id(), LockMode::SHARED);
    LockRequestQueue &lock_queue = lock_table_[lock_data_id];

    // 检查是否已有锁
    for (auto request_one: lock_queue.request_queue_) {
        if (request_one.txn_id_ == txn->get_transaction_id()) {
            return true;
        }
    }
    if (lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK) {
        // 直接获得锁
        txn->get_lock_set()->emplace(lock_data_id);
        request.granted_ = true;
        lock_queue.group_lock_mode_ = GroupLockMode::X;
        lock_queue.request_queue_.emplace_back(request);
    }
    else {

        auto min_txn_id = std::max_element(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
                                           [](const LockRequest &request1, const LockRequest &request2) {
                                               return request1.txn_id_ < request2.txn_id_;
                                           })->txn_id_;

        auto last_trx = TransactionManager::txn_map[min_txn_id];
        if (last_trx->get_start_ts() > txn->get_start_ts()) {
            // 老事务等待
            lock_queue.cv_.wait(lock, [&]() {
                return ((lock_queue.group_lock_mode_ == GroupLockMode::S && lock_queue.request_queue_.size() == 1) ||
                        lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK);
            });
        }
        else {
            // 新事务回滚
            throw TransactionAbortException(txn->get_transaction_id(), AbortReason::DEADLOCK_PREVENTION);
        }
    }
    return true;

    // if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
    //     return false;
    // }
    //
    // LockDataId lock_data_id(tab_fd, rid, LockDataType::RECORD);
    // if (lock_table_.count(lock_data_id) == 0) {
    //     lock_table_.emplace(std::piecewise_construct,
    //                         std::forward_as_tuple(lock_data_id),
    //                         std::forward_as_tuple());
    // }
    //
    // LockRequest request(txn->get_transaction_id(), LockMode::EXLUCSIVE);
    // LockRequestQueue &lock_queue = lock_table_[lock_data_id];
    //
    // //如果新等老，那么直接抛出异常
    // //如果新等老，那么直接抛出异常
    // if (!lock_queue.request_queue_.empty()) {
    //     std::shared_lock lock(context->tx_manager_->txn_map_mutex_);
    //     auto one = TransactionManager::txn_map[lock_queue.oldest_txn_id_];
    //     if (one->get_start_ts() < txn->get_start_ts()) {
    //         throw TransactionAbortException(txn->get_transaction_id(), AbortReason::DEADLOCK_PREVENTION);
    //     }
    // }
    //
    // // 检查自己是否已有锁
    // for (auto request_one: lock_queue.request_queue_) {
    //     if (request_one.txn_id_ == txn->get_transaction_id()) {
    //         return true;
    //     }
    // }
    //
    // if (lock_queue.group_lock_mode_ != GroupLockMode::NON_LOCK) {
    //     // 老事务等待
    //     lock_queue.cv_.wait(lock, [&]() {
    //         return ((lock_queue.group_lock_mode_ == GroupLockMode::S && lock_queue.request_queue_.size() == 1) ||
    //                 lock_queue.group_lock_mode_ == GroupLockMode::NON_LOCK);
    //     });
    // }
    //
    // // 直接获得锁
    // txn->get_lock_set()->emplace(lock_data_id);
    // request.granted_ = true;
    // lock_queue.group_lock_mode_ = GroupLockMode::X;
    // lock_queue.request_queue_.emplace_back(request);
    //
    // // lock_queue.oldest_txn_id_ = std::min(lock_queue.oldest_txn_id_, txn->get_start_ts());
    // // 更新最老事务ID
    // if (lock_queue.oldest_txn_id_ == INVALID_TXN_ID || txn->get_transaction_id() < lock_queue.oldest_txn_id_) {
    //     lock_queue.oldest_txn_id_ = txn->get_transaction_id();
    // }
    //
    // return true;
}

/**
 * @description: 申请表级读锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_shared_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 申请表级写锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_exclusive_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 申请表级意向读锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_IS_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 申请表级意向写锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_IX_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 释放锁
 * @return {bool} 返回解锁是否成功
 * @param {Transaction*} txn 要释放锁的事务对象指针
 * @param {LockDataId} lock_data_id 要释放的锁ID
 */
bool LockManager::unlock(Transaction *txn, LockDataId lock_data_id) {
    // std::unique_lock lock(latch_);
    // if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
    //     return false;
    // }
    //
    // if (lock_table_.count(lock_data_id) == 0) {
    //     return false;
    // }
    //
    // LockRequestQueue &lock_queue = lock_table_[lock_data_id];
    //
    // auto it = std::find_if(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
    //                        [&txn](const LockRequest &request) {
    //                            return request.txn_id_ == txn->get_transaction_id();
    //                        });
    //
    // if (it == lock_queue.request_queue_.end()) {
    //     return false;
    // }
    //
    //
    // lock_queue.request_queue_.erase(it);
    //
    // if (lock_queue.request_queue_.empty()) {
    //     lock_queue.group_lock_mode_ = GroupLockMode::NON_LOCK;
    //     lock_queue.oldest_txn_id_ = INVALID_TS;
    // }
    // else {
    //     auto max_lock_mode = std::min_element(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
    //                                           [](const LockRequest &request1, const LockRequest &request2) {
    //                                               return request1.lock_mode_ > request2.lock_mode_;
    //                                           })->lock_mode_;
    //
    //     if (max_lock_mode == LockMode::SHARED) {
    //         lock_queue.group_lock_mode_ = GroupLockMode::S;
    //     }
    //     else {
    //         lock_queue.group_lock_mode_ = GroupLockMode::X;
    //     }
    //
    //     auto old_tx_id = std::min_element(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
    //                                       [](const LockRequest &request1, const LockRequest &request2) {
    //                                           return request1.txn_id_ < request2.txn_id_;
    //                                       })->txn_id_;
    //
    //     lock_queue.oldest_txn_id_ = old_tx_id;
    // }
    //
    //
    // lock_queue.cv_.notify_all();
    // return true;

    std::unique_lock<std::mutex> lock(latch_);
    if (txn->get_state() == TransactionState::ABORTED || txn->get_state() == TransactionState::COMMITTED) {
        return false;
    }


    if (lock_table_.count(lock_data_id) == 0) {
        return false;
    }

    LockRequestQueue &lock_queue = lock_table_[lock_data_id];

    auto it = std::find_if(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
                           [&txn](const LockRequest &request) {
                               return request.txn_id_ == txn->get_transaction_id();
                           });

    if (it == lock_queue.request_queue_.end()) {
        return false;
    }


    lock_queue.request_queue_.erase(it);

    if (lock_queue.request_queue_.empty()) {
        lock_queue.group_lock_mode_ = GroupLockMode::NON_LOCK;
    }
    else {
        auto max_lock_mode = std::min_element(lock_queue.request_queue_.begin(), lock_queue.request_queue_.end(),
                                              [](const LockRequest &request1, const LockRequest &request2) {
                                                  return request1.lock_mode_ > request2.lock_mode_;
                                              })->lock_mode_;

        if (max_lock_mode == LockMode::SHARED) {
            lock_queue.group_lock_mode_ = GroupLockMode::S;
        }
        else {
            lock_queue.group_lock_mode_ = GroupLockMode::X;
        }
    }


    lock_queue.cv_.notify_all();
    return true;

}
