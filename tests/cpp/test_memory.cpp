#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "memory/deletion_queue.hpp"
#include "resources/slot_table.hpp"

using namespace pvk;

TEST_CASE("deletion queue runs entries once the timeline passes them") {
    DeletionQueue q;
    std::vector<int> ran;
    q.push(1, [&] { ran.push_back(1); });
    q.push(3, [&] { ran.push_back(3); });
    q.push(2, [&] { ran.push_back(2); });

    CHECK(q.collect(0) == 0);
    CHECK(q.collect(2) == 2);
    CHECK(ran == std::vector<int>{1, 2});
    CHECK(q.size() == 1);
    CHECK(q.flush() == 1);
    CHECK(ran.back() == 3);
    CHECK(q.size() == 0);
}

TEST_CASE("slot table detects stale handles and reuses only released indices") {
    SlotTable<int> t;
    const Handle a = t.insert(10);
    const Handle b = t.insert(20);
    CHECK(*t.get(a) == 10);
    CHECK(t.live_count() == 2);

    auto retired = t.retire(a);
    REQUIRE(retired.has_value());
    CHECK(*retired == 10);
    CHECK(t.get(a) == nullptr);          // handle is stale immediately
    CHECK_FALSE(t.retire(a).has_value());

    // Retired but not released: the index is still reserved.
    const Handle c = t.insert(30);
    CHECK(c.index != a.index);

    t.release(a.index);
    const Handle d = t.insert(40);
    CHECK(d.index == a.index);
    CHECK(d.generation != a.generation);  // old handle can't alias the new value
    CHECK(t.get(a) == nullptr);
    CHECK(*t.get(d) == 40);
    CHECK(*t.get(b) == 20);
    CHECK(*t.get(c) == 30);
}
