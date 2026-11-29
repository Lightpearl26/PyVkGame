#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace pvk {

/// Generation-checked reference into a SlotTable. Stale handles are detected, never reused.
struct Handle {
    static constexpr std::uint32_t kInvalid = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t index = kInvalid;
    std::uint32_t generation = 0;
    [[nodiscard]] bool is_null() const noexcept { return index == kInvalid; }
    friend bool operator==(const Handle&, const Handle&) = default;
};

/// Dense storage with stable indices. An index goes through three states:
/// live → retired (handle invalid, index still reserved while the GPU may use it) → free.
template <class T>
class SlotTable {
public:
    Handle insert(T value) {
        std::uint32_t index;
        if (!free_.empty()) {
            index = free_.back();
            free_.pop_back();
            slots_[index].value = std::move(value);
        } else {
            index = static_cast<std::uint32_t>(slots_.size());
            slots_.push_back({std::move(value), 0});
        }
        slots_[index].live = true;
        ++live_count_;
        return {index, slots_[index].generation};
    }

    [[nodiscard]] T* get(Handle h) noexcept {
        if (h.index >= slots_.size()) return nullptr;
        Slot& s = slots_[h.index];
        return (s.live && s.generation == h.generation) ? &*s.value : nullptr;
    }
    [[nodiscard]] const T* get(Handle h) const noexcept {
        return const_cast<SlotTable*>(this)->get(h);
    }

    /// Invalidate the handle but keep the index reserved. Returns the value to destroy later.
    std::optional<T> retire(Handle h) {
        T* v = get(h);
        if (v == nullptr) return std::nullopt;
        Slot& s = slots_[h.index];
        std::optional<T> out = std::move(s.value);
        s.value.reset();
        s.live = false;
        ++s.generation;
        --live_count_;
        return out;
    }

    /// Make a retired index available again.
    void release(std::uint32_t index) { free_.push_back(index); }

    /// Index the next insert() would use (for capacity checks).
    [[nodiscard]] std::uint32_t next_index() const noexcept {
        return free_.empty() ? static_cast<std::uint32_t>(slots_.size()) : free_.back();
    }
    [[nodiscard]] std::size_t live_count() const noexcept { return live_count_; }

    template <class F>
    void for_each(F&& f) {
        for (std::uint32_t i = 0; i < slots_.size(); ++i)
            if (slots_[i].live) f(Handle{i, slots_[i].generation}, *slots_[i].value);
    }

    void clear() {
        slots_.clear();
        free_.clear();
        live_count_ = 0;
    }

private:
    struct Slot {
        std::optional<T> value;
        std::uint32_t generation = 0;
        bool live = false;
    };
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::size_t live_count_ = 0;
};

}  // namespace pvk
