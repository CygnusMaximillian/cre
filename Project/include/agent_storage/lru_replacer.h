#pragma once

#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace agent_storage {

using FrameId = std::size_t;

// Tracks which frames may be evicted and in which order.
//
// Evictable frames are kept in an intrusive doubly linked list ordered from
// least recently used (front) to most recently used (back). Each frame owns a
// node stored in a vector that is sized once at construction, so pin, unpin,
// and evict never allocate and never throw after the frame ID is validated.
// All operations are O(1).
class LruReplacer {
 public:
  explicit LruReplacer(std::size_t num_frames) : nodes_(num_frames) {}

  LruReplacer(const LruReplacer&) = delete;
  LruReplacer& operator=(const LruReplacer&) = delete;
  LruReplacer(LruReplacer&&) = delete;
  LruReplacer& operator=(LruReplacer&&) = delete;

  // Marks a frame as non-evictable and removes it from the LRU list.
  // Pinning a frame that is not evictable has no effect.
  void pin(FrameId frame_id) {
    check_frame_id(frame_id);
    if (!nodes_[frame_id].evictable) {
      return;
    }
    unlink(frame_id);
  }

  // Marks a frame as evictable and places it at the most recently used end.
  // Unpinning a frame that is already evictable refreshes its recency.
  void unpin(FrameId frame_id) {
    check_frame_id(frame_id);
    if (nodes_[frame_id].evictable) {
      unlink(frame_id);
    }
    link_back(frame_id);
  }

  // Returns the least recently used evictable frame without removing it.
  [[nodiscard]] std::optional<FrameId> victim() const noexcept {
    if (front_ == kNone) {
      return std::nullopt;
    }
    return front_;
  }

  // Removes and returns the least recently used evictable frame.
  [[nodiscard]] std::optional<FrameId> evict() noexcept {
    const auto frame_id = victim();
    if (frame_id) {
      unlink(*frame_id);
    }
    return frame_id;
  }

  [[nodiscard]] bool is_evictable(FrameId frame_id) const {
    check_frame_id(frame_id);
    return nodes_[frame_id].evictable;
  }

  // Number of evictable frames.
  [[nodiscard]] std::size_t size() const noexcept { return size_; }

  [[nodiscard]] std::size_t capacity() const noexcept { return nodes_.size(); }

 private:
  static constexpr FrameId kNone = std::numeric_limits<FrameId>::max();

  struct Node {
    FrameId prev{kNone};
    FrameId next{kNone};
    bool evictable{false};
  };

  void check_frame_id(FrameId frame_id) const {
    if (frame_id >= nodes_.size()) {
      throw std::out_of_range("Frame ID out of range for LRU replacer");
    }
  }

  void unlink(FrameId frame_id) noexcept {
    Node& node = nodes_[frame_id];
    if (node.prev == kNone) {
      front_ = node.next;
    } else {
      nodes_[node.prev].next = node.next;
    }
    if (node.next == kNone) {
      back_ = node.prev;
    } else {
      nodes_[node.next].prev = node.prev;
    }
    node.prev = kNone;
    node.next = kNone;
    node.evictable = false;
    --size_;
  }

  void link_back(FrameId frame_id) noexcept {
    Node& node = nodes_[frame_id];
    node.prev = back_;
    node.next = kNone;
    node.evictable = true;
    if (back_ == kNone) {
      front_ = frame_id;
    } else {
      nodes_[back_].next = frame_id;
    }
    back_ = frame_id;
    ++size_;
  }

  std::vector<Node> nodes_;
  FrameId front_{kNone};
  FrameId back_{kNone};
  std::size_t size_{0};
};

}  // namespace agent_storage
