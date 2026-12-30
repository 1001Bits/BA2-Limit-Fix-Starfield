#include "ArchiveState.h"

#include <cstdlib>
#include <cstdint>
#include <thread>
#include <vector>

using namespace BA2Limit;

#define REQUIRE(expression)                  \
    do {                                     \
        if (!(expression)) {                 \
            return EXIT_FAILURE;             \
        }                                    \
    } while (false)

int main()
{
    static_assert(kNativeArchiveSlots == 256);
    static_assert(kLastArchiveIndex == 65534);
    static_assert(StablePageSlots<std::uint32_t>::kPageCount == 255);

    StablePageSlots<std::uint32_t> slots;
    auto* first = std::addressof(slots.GetOrCreate(256));
    *first = 0x12345678;
    REQUIRE(slots.AllocatedPages() == 1);
    REQUIRE(slots.TryGet(256) == first);

    // Growing into the final page must not invalidate an earlier address.
    slots.GetOrCreate(kLastArchiveIndex) = 0xAABBCCDD;
    REQUIRE(slots.AllocatedPages() == 2);
    REQUIRE(slots.TryGet(256) == first);
    REQUIRE(*first == 0x12345678);
    REQUIRE(*slots.TryGet(kLastArchiveIndex) == 0xAABBCCDD);
    REQUIRE(slots.TryGet(kInvalidArchiveIndex) == nullptr);

    std::vector<std::thread> workers;
    for (std::uint16_t page = 0; page < 32; ++page) {
        workers.emplace_back([page, &slots] {
            const auto index = static_cast<ArchiveIndex>(kNativeArchiveSlots + page * 0x100);
            slots.GetOrCreate(index) = index;
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    for (std::uint16_t page = 0; page < 32; ++page) {
        const auto index = static_cast<ArchiveIndex>(kNativeArchiveSlots + page * 0x100);
        REQUIRE(*slots.TryGet(index) == index);
    }

    slots.ClearValues();
    REQUIRE(*slots.TryGet(256) == 0);
    REQUIRE(*slots.TryGet(kLastArchiveIndex) == 0);
    return EXIT_SUCCESS;
}
