#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace pvk {

/// Destroys GPU objects once the GPU timeline has passed the value they were retired at.
/// Pure bookkeeping: callers pass the completed timeline value explicitly.
class DeletionQueue {
public:
    void push(std::uint64_t retire_value, std::function<void()> destroy);
    /// Run every entry whose retire value <= completed. Returns how many ran.
    std::size_t collect(std::uint64_t completed);
    /// Run everything (the GPU must be idle).
    std::size_t flush();
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Entry {
        std::uint64_t value;
        std::function<void()> destroy;
    };
    std::vector<Entry> entries_;
};

}  // namespace pvk
