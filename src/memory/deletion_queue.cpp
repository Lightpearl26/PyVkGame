#include "memory/deletion_queue.hpp"

#include <algorithm>

namespace pvk {

void DeletionQueue::push(std::uint64_t retire_value, std::function<void()> destroy) {
    entries_.push_back({retire_value, std::move(destroy)});
}

std::size_t DeletionQueue::collect(std::uint64_t completed) {
    std::size_t ran = 0;
    // Entries are pushed in non-decreasing order in practice, but don't rely on it.
    auto keep = std::stable_partition(entries_.begin(), entries_.end(),
                                      [&](const Entry& e) { return e.value > completed; });
    std::vector<Entry> ready(std::make_move_iterator(keep), std::make_move_iterator(entries_.end()));
    entries_.erase(keep, entries_.end());
    for (Entry& e : ready) {
        e.destroy();
        ++ran;
    }
    return ran;
}

std::size_t DeletionQueue::flush() {
    std::vector<Entry> all = std::move(entries_);
    entries_.clear();
    for (Entry& e : all) e.destroy();
    return all.size();
}

}  // namespace pvk
