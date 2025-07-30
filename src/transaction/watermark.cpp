/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "transaction/watermark.h"

/**
 * 添加一个事务的读时间戳
 * @param read_ts
 */
auto Watermark::AddTxn(timestamp_t read_ts) -> void {
	// return;
	// current_reads_[read_ts]++;
	// watermark_ = std::min(watermark_, read_ts);
	if (read_ts < commit_ts_) {
		throw InternalError("Attempting to add a transaction with a read timestamp less than the commit timestamp.");
	}

	current_reads_[read_ts]++;
	if (read_ts < watermark_) {
		watermark_ = read_ts;
	}
}

//删除一个事务的读时间戳
auto Watermark::RemoveTxn(timestamp_t read_ts) -> void {
	// auto it = current_reads_.find(read_ts);
	// if (it != current_reads_.end())
	// {
	// 	it->second--;
	// 	if (it->second == 0)
	// 	{
	// 		current_reads_.erase(it);
	// 	}
	// }
	// if (current_reads_.empty())
	// {
	// 	watermark_ = commit_ts_;
	// }
	// else
	// {
	// 	watermark_ = std::min_element(current_reads_.begin(), current_reads_.end(),
	// 									[](const auto &a, const auto &b)
	// 									{ return a.first < b.first; })
	// 					 ->first;
	// }
	// return;
	auto it = current_reads_.find(read_ts);
	if (it != current_reads_.end()) {
		int cnt = it->second;
		if (cnt == 1) {
			current_reads_.erase(it);
			if (current_reads_.empty()) {
				watermark_ = commit_ts_;
			}
			else {
				watermark_ = current_reads_.begin()->first;
			}
		}
		else {
			it->second--;
		}
	}
}

void Watermark::UpdateCommitTs(timestamp_t commit_ts) {
	// commit_ts_ = commit_ts;
	commit_ts_ = commit_ts;
	if (current_reads_.empty()) {
		watermark_ = commit_ts_;
	}
}

timestamp_t Watermark::GetWatermark() {
	return watermark_;
}
