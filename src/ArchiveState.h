#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

namespace BA2Limit
{
    using ArchiveIndex = std::uint16_t;

    inline constexpr std::uint32_t kNativeArchiveSlots = 0x100;
    inline constexpr ArchiveIndex  kInvalidArchiveIndex = 0xFFFF;
    inline constexpr ArchiveIndex  kLastArchiveIndex = 0xFFFE;

    struct ResourceID
    {
        std::uint32_t file{};
        std::uint32_t extension{};
        std::uint32_t directory{};

        [[nodiscard]] bool operator==(const ResourceID&) const noexcept = default;
    };
    static_assert(sizeof(ResourceID) == 0xC);
    static_assert(std::is_trivially_copyable_v<ResourceID>);

    struct ResourceIDHash
    {
        [[nodiscard]] std::size_t operator()(const ResourceID& a_id) const noexcept;
    };

    struct ArchiveRegistrationCounts
    {
        std::uint32_t general{};
        std::uint32_t texture{};
    };

    // Overflow addresses must remain stable while archive registration and
    // background reads happen concurrently. Pages are therefore allocated once
    // and never moved or freed during the process lifetime.
    template <class T, std::size_t PageSize = 0x100>
    class StablePageSlots
    {
    public:
        static constexpr std::size_t kPageCount =
            (static_cast<std::size_t>(kInvalidArchiveIndex) - kNativeArchiveSlots + PageSize - 1) / PageSize;

        [[nodiscard]] T& GetOrCreate(const ArchiveIndex a_index)
        {
            if (a_index < kNativeArchiveSlots || a_index == kInvalidArchiveIndex) {
                throw std::out_of_range("archive index is not an overflow slot");
            }

            const auto relative = static_cast<std::size_t>(a_index) - kNativeArchiveSlots;
            const auto pageIndex = relative / PageSize;
            const auto slotIndex = relative % PageSize;

            {
                std::shared_lock lock(_lock);
                if (_pages[pageIndex]) {
                    return (*_pages[pageIndex])[slotIndex];
                }
            }

            std::unique_lock lock(_lock);
            if (!_pages[pageIndex]) {
                _pages[pageIndex] = std::make_unique<Page>();
                ++_allocatedPages;
            }
            return (*_pages[pageIndex])[slotIndex];
        }

        [[nodiscard]] T* TryGet(const ArchiveIndex a_index) noexcept
        {
            if (a_index < kNativeArchiveSlots || a_index == kInvalidArchiveIndex) {
                return nullptr;
            }

            const auto relative = static_cast<std::size_t>(a_index) - kNativeArchiveSlots;
            const auto pageIndex = relative / PageSize;
            const auto slotIndex = relative % PageSize;
            std::shared_lock lock(_lock);
            return _pages[pageIndex] ? std::addressof((*_pages[pageIndex])[slotIndex]) : nullptr;
        }

        template <class F>
        void ForEachAllocated(F&& a_visitor)
        {
            std::unique_lock lock(_lock);
            for (auto& page : _pages) {
                if (!page) {
                    continue;
                }
                for (auto& value : *page) {
                    a_visitor(value);
                }
            }
        }

        void ClearValues()
        {
            ForEachAllocated([](T& a_value) { a_value = T{}; });
        }

        [[nodiscard]] std::size_t AllocatedPages() const noexcept
        {
            std::shared_lock lock(_lock);
            return _allocatedPages;
        }

    private:
        using Page = std::array<T, PageSize>;

        mutable std::shared_mutex                   _lock;
        std::array<std::unique_ptr<Page>, kPageCount> _pages{};
        std::size_t                                 _allocatedPages{};
    };

    struct StreamSlot
    {
        void* value{};
    };
    static_assert(sizeof(StreamSlot) == sizeof(void*));

    void InitializeGeneralState(void* a_index);
    void ResetGeneralState(void* a_index);
    void InitializeTextureState(void* a_layer);
    void ResetTextureState(void* a_layer);

    // Highest successfully registered logical slot plus one for each independent
    // archive registry. These counters are used only for bounded status logging;
    // stream and entry resolution never depends on them.
    [[nodiscard]] ArchiveRegistrationCounts CaptureArchiveRegistrationCounts() noexcept;

    [[nodiscard]] StreamSlot* GeneralDataFileSlot(void* a_index, std::uint32_t a_archiveIndex);
    [[nodiscard]] StreamSlot* GeneralAsyncDataFileSlot(void* a_index, std::uint32_t a_archiveIndex);
    [[nodiscard]] ResourceID* GeneralArchiveNameSlot(void* a_index, std::uint32_t a_archiveIndex);
    [[nodiscard]] ResourceID* TextureArchiveNameSlot(void* a_layer, std::uint32_t a_archiveIndex);
    [[nodiscard]] std::uint32_t* TextureArchiveMetadataSlot(void* a_layer, std::uint32_t a_archiveIndex);

    [[nodiscard]] std::uint32_t FindGeneralArchive(void* a_index, const ResourceID* a_id);
    [[nodiscard]] std::uint32_t NextGeneralArchiveIndex(void* a_index);
    [[nodiscard]] bool RecordGeneralArchive(void* a_index, const ResourceID* a_id, std::uint32_t a_archiveIndex);
    [[nodiscard]] std::uint32_t FindTextureArchive(void* a_layer, const ResourceID* a_id);
    [[nodiscard]] bool RecordTextureArchive(void* a_layer, const ResourceID* a_id, std::uint32_t a_archiveIndex);

    [[nodiscard]] std::uint32_t ResolveTextureArchiveIndex(void* a_layer,
                                                           const ResourceID* a_id,
                                                           std::uint32_t a_engineIndex) noexcept;
    [[nodiscard]] bool RegisterTextureArchive(void* a_layer, std::uint32_t a_archiveIndex,
                                               const ResourceID* a_id,
                                               std::uint32_t a_metadata) noexcept;
    void UpdateTextureArchiveMetadata(void* a_layer, std::uint32_t a_archiveIndex,
                                       std::uint32_t a_metadata) noexcept;

    // Preparing a temporary payload and committing its ResourceID mapping are
    // deliberately separate. Starfield's insertion bool selects between a
    // freshly copied tree node (true) and a caller-side merge (false); both
    // accepted outcomes require the full-index sidecar commit.
    void PrepareGeneralEntryIndex(void* a_entryPayload,
                                  std::uint32_t a_archiveIndex) noexcept;
    void CommitGeneralEntryIndex(const ResourceID* a_id,
                                 std::uint32_t a_archiveIndex) noexcept;
    [[nodiscard]] std::uint32_t GetGeneralEntryIndex(const ResourceID* a_id,
                                                     const void* a_entryPayload) noexcept;
    void PrepareTextureEntryIndex(void* a_entry,
                                  std::uint32_t a_archiveIndex) noexcept;
    void CommitTextureEntryIndex(const void* a_entry,
                                 std::uint32_t a_archiveIndex) noexcept;
    [[nodiscard]] std::uint32_t GetTextureEntryIndex(const void* a_entry) noexcept;

    [[nodiscard]] void* ResolveGeneralStream(void* a_index, const ResourceID* a_id,
                                             const void* a_entryPayload, bool a_async,
                                             std::uint32_t* a_resolvedIndex = nullptr) noexcept;
    [[nodiscard]] void* ResolveGeneralStreamByIndex(void* a_index,
                                                    std::uint32_t a_archiveIndex,
                                                    bool a_async) noexcept;
    [[nodiscard]] void* ResolveTextureStream(void* a_layer, const void* a_entry) noexcept;
    [[nodiscard]] bool TryResolveTextureMetadata(void* a_layer, const void* a_entry,
                                                 std::uint32_t* a_metadata,
                                                 std::uint32_t* a_resolvedIndex = nullptr) noexcept;
    [[nodiscard]] std::uint32_t ResolveTextureMetadata(void* a_layer,
                                                       const void* a_entry) noexcept;

    // Implements the engine's intrusive StreamBase pointer policy. The slot is
    // raw only because CommonLibSF leaves AsyncStream incomplete; its binary
    // pointer representation and reference-count policy are identical.
    void ReplaceStream(StreamSlot* a_slot, void* a_stream);
}
