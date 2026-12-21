#pragma once

#include "./disk_manager.h"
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

  using FrameId = std::size_t;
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

    public:
    BufferPool(DiskManager& diskmanager, std::size_t capacity)
        : diskmanager(diskmanager), frames(capacity) {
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
        return frame.get_mutable_page();
      }

      const auto empty_frame_id = find_empty_frame();
      if (!empty_frame_id) {
        throw std::runtime_error("No empty frame found");
      }

      const Page page = diskmanager.read_page(page_id);
      if (page.id() != page_id) {
        throw std::runtime_error("Disk page ID mismatch");
      }

      return install_page(*empty_frame_id, page);
    }

    [[nodiscard]] Page& new_page() {
      const auto frame_id = find_empty_frame();
      if (!frame_id) throw std::runtime_error("Cannot create new page because no empty frame");

      const PageId new_page_id = diskmanager.allocate_page();
      const Page new_page(new_page_id);
      return install_page(*frame_id, new_page);
    }

    void unpin_page(PageId page_id, bool is_dirty) {
      const auto frame_id = find_frame(page_id);
      if (!frame_id) {
        throw std::logic_error("No frame has this page so cannot unpin");
      }

      frames[*frame_id].unpin(is_dirty);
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
