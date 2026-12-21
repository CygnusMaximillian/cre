#pragma once

#include "./disk_manager.h"
#include "./lru_replacer.h"
#include <vector>
#include <unordered_map>
#include <cstddef>
#include "./page.h"
#include <limits>
#include <stdexcept>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

namespace agent_storage {

  class Frame {
    std::optional<Page> page{};
    std::uint32_t pin_count{0};
    bool dirty{false};

  public:
    [[nodiscard]] bool is_empty() const noexcept { return !page; }

    [[nodiscard]] bool is_pinned() const noexcept { return pin_count != 0; }

    [[nodiscard]] bool is_evictable() const noexcept {
      return !is_empty() && !is_pinned();
    }

    void load_page(const Page& npage){
        if(page.has_value()) {
          throw std::logic_error("Frame already has a Page") ;
        }

        page.emplace(npage);
        pin_count = 0;
        dirty = false;
    }

    void pin() {
      if(is_empty()) throw std::logic_error("Page is empty cannot increase the pin_count");
      if(std::numeric_limits<uint32_t>::max() >  pin_count) pin_count++;
      else throw std::runtime_error("Numeric Limit for pin_count exceeded");
    }

    void unpin(bool modified) {
      if (is_empty()) {
        throw std::logic_error("Cannot unpin an empty frame");
      }
      if (!is_pinned()) {
        throw std::logic_error("Cannot unpin a frame with no pins");
      }

      --pin_count;
      dirty = dirty || modified;
    }

    [[nodiscard]] bool is_dirty() const noexcept {
      return dirty;
    }

    // Drops the resident page, if any, and resets the pin count and dirty flag.
    void reset() noexcept {
      page.reset();
      pin_count = 0;
      dirty = false;
    }

    void mark_clean(){
      if(is_empty()) throw std::logic_error("page is empty so cannot mark it clean");
      dirty = false;
    }

    [[nodiscard]] const Page& get_page() const {
      if(is_empty()) throw std::logic_error("page is empty so cannot get it");
      return page.value();
    }

    [[nodiscard]] Page& get_mutable_page() {
      if(is_empty()) throw std::logic_error("page is empty so cannot mutate it");
      if(!is_pinned()) throw std::logic_error("page is not pinned");
      return page.value();
    }
  };

  class BufferPool {
    DiskManager& diskmanager;
    std::vector<Frame> frames;
    std::unordered_map<PageId,FrameId> pageTable;
    LruReplacer replacer;

    public:
    BufferPool(DiskManager& diskmanager, std::size_t capacity)
        : diskmanager(diskmanager), frames(capacity), replacer(capacity) {
          if(capacity == 0) throw std::invalid_argument("Not valid argument for capacity");
          pageTable.reserve(capacity);
        }

    BufferPool(const BufferPool&) = delete;
    BufferPool& operator=(const BufferPool&) = delete;
    BufferPool(BufferPool&& ) = delete;
    BufferPool& operator=(BufferPool&&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept {
      return frames.size();
    }

    [[nodiscard]] std::size_t resident_count() const noexcept {
      return pageTable.size();
    }

    [[nodiscard]] bool contains(PageId page_id) const {
      return pageTable.contains(page_id);
    }

    [[nodiscard]] Page& fetch_page(PageId page_id) {
      if (const auto frame_id = find_frame(page_id)) {
        Frame& frame = frames[*frame_id];
        frame.pin();
        // A pinned frame cannot be evicted.
        replacer.pin(*frame_id);
        return frame.get_mutable_page();
      }

      // Find a frame before touching the disk so a pool with no evictable
      // frame fails without evicting anything.
      const FrameId frame_id = find_available_frame();

      const Page page = diskmanager.read_page(page_id);
      if (page.id() != page_id) {
        throw std::runtime_error("Disk page ID mismatch");
      }

      // The read succeeded, so it is safe to reuse a victim frame now.
      prepare_frame(frame_id);
      return install_page(frame_id, page);
    }

    [[nodiscard]] Page& new_page() {
      // Confirm a frame is available before allocating, so a pool whose
      // frames are all pinned never grows the database file.
      const FrameId frame_id = find_available_frame();

      // If the chosen frame holds a dirty victim, write it back before
      // allocating so a failed write-back does not grow the database file.
      // The victim itself stays resident until allocation succeeds.
      flush_victim_if_dirty(frame_id);

      const PageId new_page_id = diskmanager.allocate_page();
      const Page new_page(new_page_id);

      prepare_frame(frame_id);
      return install_page(frame_id, new_page);
    }

    void unpin_page(PageId page_id, bool is_dirty) {
      const auto frame_id = find_frame(page_id);
      if (!frame_id) {
        throw std::logic_error("No frame has this page so cannot unpin");
      }

      Frame& frame = frames[*frame_id];
      frame.unpin(is_dirty);

      // The frame becomes evictable, as the most recently used candidate,
      // only when its last pin is released.
      if (!frame.is_pinned()) {
        replacer.unpin(*frame_id);
      }
    }

    void flush_page(PageId page_id) {
      const auto frame_id = find_frame(page_id);
      if (!frame_id) {
        throw std::logic_error("The page is not resident in any frame so it cannot be flushed");
      }

      Frame& frame = frames[*frame_id];
      if (!frame.is_dirty()) {
        return;
      }

      diskmanager.write_page(frame.get_page());
      diskmanager.flush();
      frame.mark_clean();
    }

    void flush_all() {
      bool wrote_any = false;
      for (const auto& entry : pageTable) {
        Frame& frame = frames[entry.second];
        if (!frame.is_dirty()) {
          continue;
        }
        diskmanager.write_page(frame.get_page());
        wrote_any = true;
      }

      if (!wrote_any) {
        return;
      }

      diskmanager.flush();
      for (const auto& entry : pageTable) {
        Frame& frame = frames[entry.second];
        if (frame.is_dirty()) {
          frame.mark_clean();
        }
      }
    }

    private:
    // Returns an empty frame, or otherwise the least recently used evictable
    // frame, without changing any state. Throws if every frame is pinned.
    [[nodiscard]] FrameId find_available_frame() const {
      if (const auto empty_frame_id = find_empty_frame()) {
        return *empty_frame_id;
      }
      if (const auto victim_id = replacer.victim()) {
        return *victim_id;
      }
      throw std::runtime_error("No empty or evictable frame available");
    }

    // Writes back a dirty victim without evicting it. Does nothing for an
    // empty or clean frame.
    void flush_victim_if_dirty(FrameId frame_id) {
      Frame& frame = frames[frame_id];
      if (frame.is_empty() || !frame.is_dirty()) {
        return;
      }
      diskmanager.write_page(frame.get_page());
      diskmanager.flush();
      frame.mark_clean();
    }

    // Makes frame_id empty and ready for install_page. An empty frame needs
    // no work. A victim frame is flushed first if it is dirty; only after the
    // write and sync succeed is it removed from the page table, the replacer,
    // and reset. If flushing throws, the victim stays resident and unchanged.
    void prepare_frame(FrameId frame_id) {
      Frame& frame = frames[frame_id];
      if (frame.is_empty()) {
        return;
      }

      flush_victim_if_dirty(frame_id);

      pageTable.erase(frame.get_page().id());
      replacer.pin(frame_id);
      frame.reset();
    }

    [[nodiscard]] Page& install_page(FrameId frame_id, const Page& page) {
      if (frame_id >= frames.size()) {
        throw std::out_of_range("Frame ID out of range");
      }
      if (!frames[frame_id].is_empty()) {
        throw std::logic_error("Target frame is not empty");
      }

      Frame temp_frame;
      temp_frame.load_page(page);
      temp_frame.pin();

      const auto [it, inserted] = pageTable.emplace(page.id(), frame_id);
      if (!inserted) {
        throw std::logic_error("Page already exists in the page table");
      }

      // Once the mapping exists, installing the frame must not throw.
      static_assert(std::is_nothrow_move_assignable_v<Frame>);
      Frame& frame = frames[it->second];
      frame = std::move(temp_frame);
      return frame.get_mutable_page();
    }

    [[nodiscard]] std::optional<FrameId> find_frame(PageId page_id) const {
      auto it = pageTable.find(page_id);

      if( it == pageTable.end()) return std::nullopt;

      return it->second;
    }

    [[nodiscard]] std::optional<FrameId> find_empty_frame() const noexcept {
      for (std::size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].is_empty()) {
          return i;
        }
      }

      return std::nullopt;
    }
  };
}  // namespace agent_storage
