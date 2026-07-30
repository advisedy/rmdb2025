#pragma once

#include <cstddef>
#include <mutex>
#include <vector>

#include "common/config.h"
#include "replacer/replacer.h"

class ClockReplacer : public Replacer {
 public:
  explicit ClockReplacer(size_t num_pages)
      : frames_(num_pages, FrameStatus{false, false}),
        clock_hand_(0),
        capacity_(num_pages) {}

  ~ClockReplacer() override = default;

  bool victim(frame_id_t *frame_id) override {
    if (capacity_ == 0) return false;
    size_t scanned = 0;
    while (scanned < capacity_ * 2) {
      if (frames_[clock_hand_].in_replacer) {
        if (frames_[clock_hand_].ref) {
          frames_[clock_hand_].ref = false;
        } else {
          *frame_id = static_cast<frame_id_t>(clock_hand_);
          frames_[clock_hand_].in_replacer = false;
          clock_hand_ = (clock_hand_ + 1) % capacity_;
          return true;
        }
      }
      clock_hand_ = (clock_hand_ + 1) % capacity_;
      scanned++;
    }
    return false;
  }

  void pin(frame_id_t frame_id) override {
    if (frame_id < 0 || static_cast<size_t>(frame_id) >= capacity_) return;
    frames_[frame_id].in_replacer = false;
    frames_[frame_id].ref = false;
  }

  void unpin(frame_id_t frame_id) override {
    if (frame_id < 0 || static_cast<size_t>(frame_id) >= capacity_) return;
    frames_[frame_id].in_replacer = true;
    frames_[frame_id].ref = true;
  }

  size_t Size() override {
    size_t n = 0;
    for (auto &f : frames_) {
      if (f.in_replacer) n++;
    }
    return n;
  }

 private:
  struct FrameStatus {
    bool in_replacer;
    bool ref;
  };
  std::vector<FrameStatus> frames_;
  size_t clock_hand_;
  size_t capacity_;
};
