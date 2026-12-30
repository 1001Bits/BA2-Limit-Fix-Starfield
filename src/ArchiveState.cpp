#include "PCH.h"

#include "ArchiveState.h"

namespace BA2Limit
{
    namespace
    {
        constexpr std::ptrdiff_t kGeneralDataFilesOffset = 0x30;
        constexpr std::ptrdiff_t kGeneralAsyncDataFilesOffset = 0x830;
        constexpr std::ptrdiff_t kGeneralArchiveNamesOffset = 0x1030;
        constexpr std::ptrdiff_t kGeneralCountOffset = 0x1C30;
        constexpr std::ptrdiff_t kTextureArchiveNamesOffset = 0x48;
        constexpr std::ptrdiff_t kTextureArchiveMetadataOffset = 0xC48;
        constexpr std::ptrdiff_t kTextureDataFileCountOffset = 0x38;
        constexpr std::ptrdiff_t kTextureDataFilesOffset = 0x40;
        constexpr std::ptrdiff_t kEntryArchiveIndexOffset = 0xC;
        constexpr std::ptrdiff_t kStreamRefCountOffset = 0x10;
        constexpr std::uint32_t  kStreamRefIncrement = 0x1000;
        constexpr std::uint32_t  kStreamRefMask = 0xFFFFF000;

        template <class State>
        class StateTable
        {
        public:
            [[nodiscard]] State& Ensure(void* a_owner)
            {
                std::lock_guard lock(_lock);
                auto& state = _states[a_owner];
                if (!state) {
                    state = std::make_unique<State>();
                }
                return *state;
            }

            [[nodiscard]] State* Find(void* a_owner) noexcept
            {
                std::lock_guard lock(_lock);
                const auto it = _states.find(a_owner);
                return it == _states.end() ? nullptr : it->second.get();
            }

        private:
            std::mutex                                      _lock;
            std::unordered_map<void*, std::unique_ptr<State>> _states;
        };

        struct GeneralState
        {
            StablePageSlots<StreamSlot> dataFiles;
            StablePageSlots<StreamSlot> asyncDataFiles;
            StablePageSlots<ResourceID> archiveNames;
            std::shared_mutex archiveMapLock;
            std::unordered_map<ResourceID, ArchiveIndex, ResourceIDHash> archiveMap;
            std::uint32_t nextArchiveIndex{};
        };

        struct TextureState
        {
            StablePageSlots<ResourceID> archiveNames;
            StablePageSlots<std::uint32_t> archiveMetadata;
            std::shared_mutex archiveMapLock;
            std::unordered_map<ResourceID, ArchiveIndex, ResourceIDHash> archiveMap;
        };

        template <std::size_t StripeCount = 0x40>
        class EntryIndexTable
        {
        public:
            void Set(const ResourceID& a_id, const std::uint32_t a_index)
            {
                auto& stripe = StripeFor(a_id);
                std::unique_lock lock(stripe.lock);
                if (a_index >= kNativeArchiveSlots && a_index < kInvalidArchiveIndex) {
                    stripe.entries[a_id] = static_cast<ArchiveIndex>(a_index);
                } else {
                    stripe.entries.erase(a_id);
                }
            }

            [[nodiscard]] std::uint32_t Get(const ResourceID& a_id, const std::uint8_t a_fallback) const
            {
                auto& stripe = StripeFor(a_id);
                std::shared_lock lock(stripe.lock);
                const auto it = stripe.entries.find(a_id);
                return it == stripe.entries.end() ? a_fallback : it->second;
            }

            void Clear()
            {
                for (auto& stripe : _stripes) {
                    std::unique_lock lock(stripe.lock);
                    stripe.entries.clear();
                }
            }

        private:
            struct Stripe
            {
                mutable std::shared_mutex lock;
                std::unordered_map<ResourceID, ArchiveIndex, ResourceIDHash> entries;
            };

            [[nodiscard]] Stripe& StripeFor(const ResourceID& a_id) const
            {
                const auto index = ResourceIDHash{}(a_id) & (StripeCount - 1);
                return const_cast<Stripe&>(_stripes[index]);
            }

            static_assert(std::has_single_bit(StripeCount));
            mutable std::array<Stripe, StripeCount> _stripes;
        };

        StateTable<GeneralState> g_generalStates;
        StateTable<TextureState> g_textureStates;
        EntryIndexTable<>        g_generalEntries;
        EntryIndexTable<>        g_textureEntries;
        std::atomic<std::uint32_t> g_generalArchiveCount{};
        std::atomic<std::uint32_t> g_textureArchiveCount{};

        void ObserveArchiveIndex(std::atomic<std::uint32_t>& a_count,
                                 const std::uint32_t a_archiveIndex) noexcept
        {
            if (a_archiveIndex >= kInvalidArchiveIndex) {
                return;
            }
            const auto observedCount = a_archiveIndex + 1;
            auto current = a_count.load(std::memory_order_relaxed);
            while (current < observedCount &&
                   !a_count.compare_exchange_weak(current, observedCount,
                                                  std::memory_order_release,
                                                  std::memory_order_relaxed)) {
            }
        }

        [[nodiscard]] ResourceID ReadEntryID(const void* a_entry)
        {
            ResourceID id{};
            std::memcpy(std::addressof(id), a_entry, sizeof(id));
            return id;
        }

        [[nodiscard]] std::uint8_t ReadEntryLowIndex(const void* a_entry)
        {
            return *(static_cast<const std::uint8_t*>(a_entry) + kEntryArchiveIndexOffset);
        }

        [[nodiscard]] std::uint8_t ReadGeneralPayloadLowIndex(const void* a_entryPayload)
        {
            return *static_cast<const std::uint8_t*>(a_entryPayload);
        }

        void WriteEntryLowIndex(void* a_entry, const std::uint32_t a_index)
        {
            *(static_cast<std::uint8_t*>(a_entry) + kEntryArchiveIndexOffset) =
                static_cast<std::uint8_t>(a_index);
        }

        void AcquireStream(void* a_stream)
        {
            if (!a_stream) {
                return;
            }
            auto& refs = *reinterpret_cast<std::uint32_t*>(
                static_cast<std::byte*>(a_stream) + kStreamRefCountOffset);
            std::atomic_ref(refs).fetch_add(kStreamRefIncrement, std::memory_order_relaxed);
        }

        void ReleaseStream(void* a_stream)
        {
            if (!a_stream) {
                return;
            }
            auto& refs = *reinterpret_cast<std::uint32_t*>(
                static_cast<std::byte*>(a_stream) + kStreamRefCountOffset);
            const auto previous = std::atomic_ref(refs).fetch_sub(kStreamRefIncrement, std::memory_order_acq_rel);
            const auto remaining = previous - kStreamRefIncrement;
            if ((remaining & kStreamRefMask) == 0) {
                const auto vtable = *static_cast<std::uintptr_t**>(a_stream);
                const auto deletingDestructor = reinterpret_cast<void (*)(void*, std::uint32_t)>(vtable[0]);
                deletingDestructor(a_stream, 1);
            }
        }

        template <class State>
        [[nodiscard]] std::uint32_t FindArchiveInState(State* a_state, const ResourceID* a_id)
        {
            if (!a_state || !a_id) {
                return kInvalidArchiveIndex;
            }
            std::shared_lock lock(a_state->archiveMapLock);
            const auto it = a_state->archiveMap.find(*a_id);
            return it == a_state->archiveMap.end() ? kInvalidArchiveIndex : it->second;
        }

        template <class State>
        [[nodiscard]] bool RecordArchiveInState(State& a_state, const ResourceID* a_id,
                                                const std::uint32_t a_archiveIndex)
        {
            if (!a_id || a_archiveIndex >= kInvalidArchiveIndex) {
                return false;
            }
            std::unique_lock lock(a_state.archiveMapLock);
            if (a_archiveIndex >= kNativeArchiveSlots) {
                a_state.archiveMap[*a_id] = static_cast<ArchiveIndex>(a_archiveIndex);
            } else {
                a_state.archiveMap.erase(*a_id);
            }
            return true;
        }
    }

    std::size_t ResourceIDHash::operator()(const ResourceID& a_id) const noexcept
    {
        auto mix = [](std::uint64_t value) {
            value ^= value >> 30;
            value *= 0xBF58476D1CE4E5B9ULL;
            value ^= value >> 27;
            value *= 0x94D049BB133111EBULL;
            return value ^ (value >> 31);
        };
        const auto low = static_cast<std::uint64_t>(a_id.file) |
                         (static_cast<std::uint64_t>(a_id.extension) << 32);
        return static_cast<std::size_t>(mix(low) ^ mix(a_id.directory));
    }

    ArchiveRegistrationCounts CaptureArchiveRegistrationCounts() noexcept
    {
        return {
            .general = g_generalArchiveCount.load(std::memory_order_acquire),
            .texture = g_textureArchiveCount.load(std::memory_order_acquire),
        };
    }

    void InitializeGeneralState(void* a_index)
    {
        ResetGeneralState(a_index);
    }

    void ResetGeneralState(void* a_index)
    {
        auto& state = g_generalStates.Ensure(a_index);
        state.dataFiles.ForEachAllocated([](StreamSlot& a_slot) {
            ReplaceStream(std::addressof(a_slot), nullptr);
        });
        state.asyncDataFiles.ForEachAllocated([](StreamSlot& a_slot) {
            ReplaceStream(std::addressof(a_slot), nullptr);
        });
        state.archiveNames.ClearValues();
        {
            std::unique_lock lock(state.archiveMapLock);
            state.archiveMap.clear();
            const auto nativeCount = a_index ? *reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_index) + kGeneralCountOffset) : 0;
            state.nextArchiveIndex = (std::min)(nativeCount, kNativeArchiveSlots);
        }
        g_generalEntries.Clear();
        g_generalArchiveCount.store(0, std::memory_order_release);
    }

    void InitializeTextureState(void* a_layer)
    {
        ResetTextureState(a_layer);
    }

    void ResetTextureState(void* a_layer)
    {
        auto& state = g_textureStates.Ensure(a_layer);
        state.archiveNames.ClearValues();
        state.archiveMetadata.ClearValues();
        {
            std::unique_lock lock(state.archiveMapLock);
            state.archiveMap.clear();
        }
        g_textureEntries.Clear();
        g_textureArchiveCount.store(0, std::memory_order_release);
    }

    StreamSlot* GeneralDataFileSlot(void* a_index, const std::uint32_t a_archiveIndex)
    {
        if (!a_index || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            return reinterpret_cast<StreamSlot*>(
                static_cast<std::byte*>(a_index) + kGeneralDataFilesOffset + a_archiveIndex * sizeof(StreamSlot));
        }
        return std::addressof(g_generalStates.Ensure(a_index).dataFiles.GetOrCreate(
            static_cast<ArchiveIndex>(a_archiveIndex)));
    }

    StreamSlot* GeneralAsyncDataFileSlot(void* a_index, const std::uint32_t a_archiveIndex)
    {
        if (!a_index || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            return reinterpret_cast<StreamSlot*>(
                static_cast<std::byte*>(a_index) + kGeneralAsyncDataFilesOffset + a_archiveIndex * sizeof(StreamSlot));
        }
        return std::addressof(g_generalStates.Ensure(a_index).asyncDataFiles.GetOrCreate(
            static_cast<ArchiveIndex>(a_archiveIndex)));
    }

    ResourceID* GeneralArchiveNameSlot(void* a_index, const std::uint32_t a_archiveIndex)
    {
        if (!a_index || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            return reinterpret_cast<ResourceID*>(
                static_cast<std::byte*>(a_index) + kGeneralArchiveNamesOffset + a_archiveIndex * sizeof(ResourceID));
        }
        return std::addressof(g_generalStates.Ensure(a_index).archiveNames.GetOrCreate(
            static_cast<ArchiveIndex>(a_archiveIndex)));
    }

    ResourceID* TextureArchiveNameSlot(void* a_layer, const std::uint32_t a_archiveIndex)
    {
        if (!a_layer || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            return reinterpret_cast<ResourceID*>(
                static_cast<std::byte*>(a_layer) + kTextureArchiveNamesOffset + a_archiveIndex * sizeof(ResourceID));
        }
        return std::addressof(g_textureStates.Ensure(a_layer).archiveNames.GetOrCreate(
            static_cast<ArchiveIndex>(a_archiveIndex)));
    }

    std::uint32_t* TextureArchiveMetadataSlot(void* a_layer, const std::uint32_t a_archiveIndex)
    {
        if (!a_layer || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            return reinterpret_cast<std::uint32_t*>(
                static_cast<std::byte*>(a_layer) + kTextureArchiveMetadataOffset +
                a_archiveIndex * sizeof(std::uint32_t));
        }
        return std::addressof(g_textureStates.Ensure(a_layer).archiveMetadata.GetOrCreate(
            static_cast<ArchiveIndex>(a_archiveIndex)));
    }

    std::uint32_t FindGeneralArchive(void* a_index, const ResourceID* a_id)
    {
        return FindArchiveInState(g_generalStates.Find(a_index), a_id);
    }

    std::uint32_t NextGeneralArchiveIndex(void* a_index)
    {
        if (!a_index) {
            return kInvalidArchiveIndex;
        }
        auto& state = g_generalStates.Ensure(a_index);
        const auto nativeCount = *reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::byte*>(a_index) + kGeneralCountOffset);
        std::shared_lock lock(state.archiveMapLock);
        return (std::max)(state.nextArchiveIndex,
                          (std::min)(nativeCount, kNativeArchiveSlots));
    }

    bool RecordGeneralArchive(void* a_index, const ResourceID* a_id, const std::uint32_t a_archiveIndex)
    {
        if (!a_index || !a_id || a_archiveIndex >= kInvalidArchiveIndex) {
            return false;
        }
        auto& state = g_generalStates.Ensure(a_index);
        std::unique_lock lock(state.archiveMapLock);
        if (a_archiveIndex >= kNativeArchiveSlots) {
            state.archiveMap[*a_id] = static_cast<ArchiveIndex>(a_archiveIndex);
        } else {
            state.archiveMap.erase(*a_id);
        }
        state.nextArchiveIndex = (std::max)(state.nextArchiveIndex, a_archiveIndex + 1);
        ObserveArchiveIndex(g_generalArchiveCount, a_archiveIndex);
        return true;
    }

    std::uint32_t FindTextureArchive(void* a_layer, const ResourceID* a_id)
    {
        return FindArchiveInState(g_textureStates.Find(a_layer), a_id);
    }

    bool RecordTextureArchive(void* a_layer, const ResourceID* a_id, const std::uint32_t a_archiveIndex)
    {
        const auto recorded = a_layer &&
            RecordArchiveInState(g_textureStates.Ensure(a_layer), a_id, a_archiveIndex);
        if (recorded) {
            ObserveArchiveIndex(g_textureArchiveCount, a_archiveIndex);
        }
        return recorded;
    }

    std::uint32_t ResolveTextureArchiveIndex(void* a_layer, const ResourceID* a_id,
                                             const std::uint32_t a_engineIndex) noexcept
    {
        if (const auto extended = FindTextureArchive(a_layer, a_id);
            extended != kInvalidArchiveIndex) {
            return extended;
        }
        return a_engineIndex;
    }

    bool RegisterTextureArchive(void* a_layer, const std::uint32_t a_archiveIndex,
                                const ResourceID* a_id, const std::uint32_t a_metadata) noexcept
    {
        auto* name = TextureArchiveNameSlot(a_layer, a_archiveIndex);
        auto* metadata = TextureArchiveMetadataSlot(a_layer, a_archiveIndex);
        if (!name || !metadata || !a_id) {
            return false;
        }
        *name = *a_id;
        *metadata = a_metadata;
        return RecordTextureArchive(a_layer, a_id, a_archiveIndex);
    }

    void UpdateTextureArchiveMetadata(void* a_layer, const std::uint32_t a_archiveIndex,
                                      const std::uint32_t a_metadata) noexcept
    {
        if (auto* metadata = TextureArchiveMetadataSlot(a_layer, a_archiveIndex)) {
            *metadata = a_metadata;
        }
    }

    void PrepareGeneralEntryIndex(void* a_entryPayload,
                                  const std::uint32_t a_archiveIndex) noexcept
    {
        if (!a_entryPayload || a_archiveIndex >= kInvalidArchiveIndex) {
            return;
        }
        // Archive2::Index::AddDataFromReader builds the entry payload separately
        // from its ResourceID.  The payload's four-byte header begins with the
        // archive index, so update byte zero rather than treating the temporary
        // as a complete key-plus-entry object.
        *static_cast<std::uint8_t*>(a_entryPayload) = static_cast<std::uint8_t>(a_archiveIndex);
    }

    void CommitGeneralEntryIndex(const ResourceID* a_id,
                                 const std::uint32_t a_archiveIndex) noexcept
    {
        if (!a_id || a_archiveIndex >= kInvalidArchiveIndex) {
            return;
        }
        g_generalEntries.Set(*a_id, a_archiveIndex);
    }

    std::uint32_t GetGeneralEntryIndex(const ResourceID* a_id,
                                       const void* a_entryPayload) noexcept
    {
        if (!a_id || !a_entryPayload) {
            return kInvalidArchiveIndex;
        }
        return g_generalEntries.Get(*a_id, ReadGeneralPayloadLowIndex(a_entryPayload));
    }

    void PrepareTextureEntryIndex(void* a_entry,
                                  const std::uint32_t a_archiveIndex) noexcept
    {
        if (!a_entry || a_archiveIndex >= kInvalidArchiveIndex) {
            return;
        }
        WriteEntryLowIndex(a_entry, a_archiveIndex);
    }

    void CommitTextureEntryIndex(const void* a_entry,
                                 const std::uint32_t a_archiveIndex) noexcept
    {
        if (!a_entry || a_archiveIndex >= kInvalidArchiveIndex) {
            return;
        }
        g_textureEntries.Set(ReadEntryID(a_entry), a_archiveIndex);
    }

    std::uint32_t GetTextureEntryIndex(const void* a_entry) noexcept
    {
        if (!a_entry) {
            return kInvalidArchiveIndex;
        }
        return g_textureEntries.Get(ReadEntryID(a_entry), ReadEntryLowIndex(a_entry));
    }

    void* ResolveGeneralStream(void* a_index, const ResourceID* a_id,
                               const void* a_entryPayload, const bool a_async,
                               std::uint32_t* a_resolvedIndex) noexcept
    {
        if (!a_index || !a_id || !a_entryPayload) {
            return nullptr;
        }
        const auto archiveIndex = GetGeneralEntryIndex(a_id, a_entryPayload);
        if (a_resolvedIndex) {
            *a_resolvedIndex = archiveIndex;
        }
        return ResolveGeneralStreamByIndex(a_index, archiveIndex, a_async);
    }

    void* ResolveGeneralStreamByIndex(void* a_index, const std::uint32_t a_archiveIndex,
                                      const bool a_async) noexcept
    {
        if (!a_index || a_archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        if (a_archiveIndex < kNativeArchiveSlots) {
            const auto nativeCount = *reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_index) + kGeneralCountOffset);
            if (a_archiveIndex >= nativeCount) {
                return nullptr;
            }
        }
        const auto slot = a_async ? GeneralAsyncDataFileSlot(a_index, a_archiveIndex) :
                                    GeneralDataFileSlot(a_index, a_archiveIndex);
        if (!slot) {
            return nullptr;
        }
        return slot->value;
    }

    void* ResolveTextureStream(void* a_layer, const void* a_entry) noexcept
    {
        if (!a_layer || !a_entry) {
            return nullptr;
        }
        const auto archiveIndex = GetTextureEntryIndex(a_entry);
        const auto count = *reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::byte*>(a_layer) + kTextureDataFileCountOffset);
        const auto files = *reinterpret_cast<StreamSlot* const*>(
            static_cast<const std::byte*>(a_layer) + kTextureDataFilesOffset);
        if (!files || archiveIndex >= count || archiveIndex >= kInvalidArchiveIndex) {
            return nullptr;
        }
        return files[archiveIndex].value;
    }

    std::uint32_t ResolveTextureMetadata(void* a_layer, const void* a_entry) noexcept
    {
        std::uint32_t metadata{};
        (void)TryResolveTextureMetadata(a_layer, a_entry, std::addressof(metadata));
        return metadata;
    }

    bool TryResolveTextureMetadata(void* a_layer, const void* a_entry,
                                   std::uint32_t* a_metadata,
                                   std::uint32_t* a_resolvedIndex) noexcept
    {
        if (a_metadata) {
            *a_metadata = 0;
        }
        if (a_resolvedIndex) {
            *a_resolvedIndex = kInvalidArchiveIndex;
        }
        if (!a_layer || !a_entry || !a_metadata) {
            return false;
        }

        const auto archiveIndex = GetTextureEntryIndex(a_entry);
        if (a_resolvedIndex) {
            *a_resolvedIndex = archiveIndex;
        }
        if (archiveIndex >= kInvalidArchiveIndex) {
            return false;
        }

        const std::uint32_t* metadata{};
        if (archiveIndex < kNativeArchiveSlots) {
            metadata = reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_layer) + kTextureArchiveMetadataOffset +
                archiveIndex * sizeof(std::uint32_t));
        } else if (auto* state = g_textureStates.Find(a_layer)) {
            metadata = state->archiveMetadata.TryGet(static_cast<ArchiveIndex>(archiveIndex));
        }
        if (!metadata) {
            return false;
        }

        *a_metadata = *metadata;
        return true;
    }

    void ReplaceStream(StreamSlot* a_slot, void* a_stream)
    {
        if (!a_slot || a_slot->value == a_stream) {
            return;
        }
        AcquireStream(a_stream);
        const auto old = std::exchange(a_slot->value, a_stream);
        ReleaseStream(old);
    }
}
