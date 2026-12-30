#include "PCH.h"

#include "Dx10Probe.h"

#include "ArchiveState.h"

#include "REX/FModule.h"

#include <chrono>
#include <thread>

namespace BA2Limit::Dx10Probe
{
    namespace
    {
        constexpr std::ptrdiff_t kTextureDataFileCountOffset = 0x38;
        constexpr std::ptrdiff_t kTextureDataFileCapacityOffset = 0x3C;
        constexpr std::ptrdiff_t kTextureDataFilesOffset = 0x40;
        constexpr std::ptrdiff_t kStreamTotalSizeOffset = 0x08;
        constexpr std::size_t kReadAtVtableSlot = 7;

        using ReadAt_t = std::uint32_t (*)(void*, void*, std::uint64_t,
                                           std::uint64_t, std::uint64_t*);
        using GuardBytes = std::array<std::uint8_t, 32>;

        struct RuntimeFunctions
        {
            std::uint32_t looseFileStreamVtableRva;
            std::uint32_t readAtRva;
            GuardBytes readAtBytes;
        };

        constexpr GuardBytes kReadAtBytes{
            0x40, 0x53, 0x57, 0x48, 0x83, 0xEC, 0x48, 0x48,
            0x89, 0x6C, 0x24, 0x60, 0x48, 0x8B, 0xD9, 0x48,
            0x8B, 0x49, 0x60, 0x49, 0x8B, 0xE8, 0x48, 0x89,
            0x74, 0x24, 0x68, 0x48, 0x8B, 0xB4, 0x24, 0x80
        };

        constexpr RuntimeFunctions kFunctions116236{
            .looseFileStreamVtableRva = 0x4DA1260,
            .readAtRva = 0x27FB810,
            .readAtBytes = kReadAtBytes
        };

        constexpr RuntimeFunctions kFunctions116244{
            .looseFileStreamVtableRva = 0x4D9D180,
            .readAtRva = 0x27F9060,
            .readAtBytes = kReadAtBytes
        };

        struct ProbeState
        {
            EntryBytes entry{};
            StreamSlot stream{};
            ResourceID archiveID{};
            std::uint32_t metadata{};
            std::uint32_t targetArchiveIndex{ kInvalidArchiveIndex };
            bool entryCaptured{};
        };

        std::atomic_bool g_armed{};
        std::atomic_bool g_workerScheduled{};
        std::mutex g_stateLock;
        ProbeState g_state;

        [[nodiscard]] const RuntimeFunctions* SelectFunctions(
            const REL::Version& a_runtime) noexcept
        {
            if (a_runtime == REL::Version{ 1, 16, 236, 0 }) {
                return std::addressof(kFunctions116236);
            }
            if (a_runtime == REL::Version{ 1, 16, 244, 0 }) {
                return std::addressof(kFunctions116244);
            }
            return nullptr;
        }

        void ReleaseStateStream() noexcept
        {
            ReplaceStream(std::addressof(g_state.stream), nullptr);
        }

        void Refuse(const std::string_view a_reason) noexcept
        {
            g_armed.store(false, std::memory_order_release);
            try {
                logger::error("[diag] DX10 headless probe FAILED: {}", a_reason);
            } catch (...) {
                // Diagnostics must never throw through an engine hook.
            }
        }

        class StreamGuard
        {
        public:
            StreamGuard() = default;

            ~StreamGuard()
            {
                ReplaceStream(std::addressof(_stream), nullptr);
            }

            StreamGuard(const StreamGuard&) = delete;
            StreamGuard& operator=(const StreamGuard&) = delete;

            [[nodiscard]] StreamSlot& Slot() noexcept
            {
                return _stream;
            }

        private:
            StreamSlot _stream{};
        };

        void Run() noexcept
        {
            if (!g_armed.exchange(false, std::memory_order_acq_rel)) {
                std::lock_guard lock(g_stateLock);
                ReleaseStateStream();
                return;
            }

            try {
                StreamGuard streamGuard;
                EntryBytes entry{};
                ResourceID archiveID{};
                std::uint32_t metadata{};
                std::uint32_t targetArchiveIndex = kInvalidArchiveIndex;
                {
                    std::lock_guard lock(g_stateLock);
                    entry = g_state.entry;
                    archiveID = g_state.archiveID;
                    metadata = g_state.metadata;
                    targetArchiveIndex = g_state.targetArchiveIndex;
                    ReplaceStream(std::addressof(streamGuard.Slot()),
                                  g_state.stream.value);
                    ReleaseStateStream();
                }

                if (!MatchesTargetEntry(entry, targetArchiveIndex) ||
                    !streamGuard.Slot().value) {
                    logger::error(
                        "[diag] DX10 headless probe FAILED: captured entry/stream was lost");
                    return;
                }

                const auto module = REX::FModule::GetExecutingModule();
                const auto runtime = module.GetFileVersion();
                const auto* functions = SelectFunctions(runtime);
                if (!functions) {
                    logger::error("[diag] DX10 headless probe FAILED: unsupported Starfield {}",
                                  runtime.string());
                    return;
                }

                const auto base = module.GetBaseAddress();
                if (!base || std::memcmp(
                        reinterpret_cast<const void*>(base + functions->readAtRva),
                        functions->readAtBytes.data(), functions->readAtBytes.size()) != 0) {
                    logger::error(
                        "[diag] DX10 headless probe FAILED: LooseFileStream::DoReadAt byte guard "
                        "mismatch at RVA 0x{:X}", functions->readAtRva);
                    return;
                }

                auto* stream = streamGuard.Slot().value;
                const auto* vtable = *static_cast<const std::uintptr_t* const*>(stream);
                if (reinterpret_cast<std::uintptr_t>(vtable) !=
                        base + functions->looseFileStreamVtableRva ||
                    vtable[kReadAtVtableSlot] != base + functions->readAtRva) {
                    logger::error(
                        "[diag] DX10 headless probe FAILED: LooseFileStream vtable/DoReadAt slot "
                        "mismatch");
                    return;
                }

                const auto totalSize = *reinterpret_cast<const std::uint64_t*>(
                    static_cast<const std::byte*>(stream) +
                    kStreamTotalSizeOffset);
                if (totalSize != kExpectedArchiveLength ||
                    !FitsArchiveBounds(kExpectedDataOffset,
                                       kExpectedUnpackedSize, totalSize)) {
                    logger::error(
                        "[diag] DX10 headless probe FAILED: T259 archive stream length "
                        "was {} (expected {}, with [0x{:X},+{}] in bounds)",
                        totalSize, kExpectedArchiveLength, kExpectedDataOffset,
                        kExpectedUnpackedSize);
                    return;
                }

                ChunkBytes bytes{};
                std::uint64_t bytesRead{};
                const auto readAt = reinterpret_cast<ReadAt_t>(
                    base + functions->readAtRva);
                const auto error = readAt(stream, bytes.data(), bytes.size(),
                                          kExpectedDataOffset,
                                          std::addressof(bytesRead));
                if (error != 0 || bytesRead != bytes.size() ||
                    !MatchesExpectedChunk(bytes)) {
                    logger::error(
                        "[diag] DX10 headless probe FAILED: T259 DoReadAt(0x{:X}) returned "
                        "error={}, bytes={} (expected exact {}-byte payload, SHA-256={})",
                        kExpectedDataOffset, error, bytesRead, bytes.size(),
                        kExpectedChunkSha256);
                    return;
                }

                logger::info(
                    "[diag] DX10 headless probe PASS: T259.ba2 logical index {} selected "
                    "the exact {}-byte archive stream; DoReadAt(0x{:X}) returned the exact "
                    "{}-byte payload (SHA-256={}), archive ID={:08X}:{:08X}:{:08X}, "
                    "sidecar metadata=0x{:08X}. This does "
                    "not claim live TextureLoad consumer-hook coverage",
                    targetArchiveIndex, kExpectedArchiveLength, kExpectedDataOffset,
                    bytes.size(), kExpectedChunkSha256, archiveID.file,
                    archiveID.extension, archiveID.directory, metadata);
            } catch (const std::exception& error) {
                logger::error("[diag] DX10 headless probe FAILED with exception: {}",
                              error.what());
            } catch (...) {
                logger::error(
                    "[diag] DX10 headless probe FAILED with an unknown exception");
            }
        }
    }

    void Arm(const bool a_enabled) noexcept
    {
        try {
            std::lock_guard lock(g_stateLock);
            g_armed.store(false, std::memory_order_release);
            g_workerScheduled.store(false, std::memory_order_release);
            ReleaseStateStream();
            g_state.entry = {};
            g_state.archiveID = {};
            g_state.metadata = 0;
            g_state.targetArchiveIndex = kInvalidArchiveIndex;
            g_state.entryCaptured = false;
            g_armed.store(a_enabled, std::memory_order_release);
        } catch (...) {
            g_armed.store(false, std::memory_order_release);
        }
    }

    void CaptureAcceptedEntry(const void* a_entry,
                              const std::uint32_t a_archiveIndex) noexcept
    {
        if (!g_armed.load(std::memory_order_acquire) ||
            g_workerScheduled.load(std::memory_order_acquire) ||
            a_archiveIndex < kNativeArchiveSlots ||
            a_archiveIndex >= kInvalidArchiveIndex) {
            return;
        }

        try {
            if (!a_entry) {
                Refuse("T259 accepted-entry hook supplied a null entry");
                return;
            }

            EntryBytes entry{};
            std::memcpy(entry.data(), a_entry, entry.size());
            if (ReadEntryID(entry) != kTargetEntryID) {
                return;
            }
            if (!MatchesTargetEntryLayout(entry)) {
                return;
            }
            if (GetTextureEntryIndex(a_entry) != a_archiveIndex ||
                entry[kEntryArchiveIndexOffset] !=
                    static_cast<std::uint8_t>(a_archiveIndex)) {
                Refuse("T259 accepted entry did not retain its dynamic full/low index");
                return;
            }

            bool conflictingTarget{};
            {
                std::lock_guard lock(g_stateLock);
                if (g_armed.load(std::memory_order_acquire) &&
                    !g_workerScheduled.load(std::memory_order_acquire)) {
                    conflictingTarget = g_state.entryCaptured &&
                        (g_state.targetArchiveIndex != a_archiveIndex ||
                         g_state.entry != entry);
                    if (!conflictingTarget) {
                        g_state.entry = entry;
                        g_state.targetArchiveIndex = a_archiveIndex;
                        g_state.entryCaptured = true;
                    }
                }
            }
            if (conflictingTarget) {
                Refuse("conflicting exact T259 entries were accepted before registration");
            }
        } catch (const std::exception& error) {
            Refuse(error.what());
        } catch (...) {
            Refuse("T259 accepted-entry capture raised an unknown exception");
        }
    }

    void NotifyTextureArchiveRegistered(void* a_layer,
                                        const std::uint32_t a_archiveIndex,
                                        const ResourceID* a_archiveID,
                                        const std::uint32_t a_metadata) noexcept
    {
        if (!g_armed.load(std::memory_order_acquire) ||
            a_archiveIndex < kNativeArchiveSlots ||
            a_archiveIndex >= kInvalidArchiveIndex ||
            g_workerScheduled.load(std::memory_order_acquire)) {
            return;
        }

        try {
            EntryBytes entry{};
            std::uint32_t targetArchiveIndex = kInvalidArchiveIndex;
            {
                std::lock_guard lock(g_stateLock);
                if (!g_state.entryCaptured) {
                    return;
                }
                entry = g_state.entry;
                targetArchiveIndex = g_state.targetArchiveIndex;
            }
            if (a_archiveIndex != targetArchiveIndex) {
                return;
            }
            if (!a_layer || !a_archiveID) {
                Refuse("T259 registration supplied a null ArchiveLayer/archive ID");
                return;
            }

            const auto count = *reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_layer) +
                kTextureDataFileCountOffset);
            const auto capacity = *reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_layer) +
                kTextureDataFileCapacityOffset);
            const auto* files = *reinterpret_cast<StreamSlot* const*>(
                static_cast<const std::byte*>(a_layer) +
                kTextureDataFilesOffset);
            if (!files || count <= targetArchiveIndex || capacity < count) {
                Refuse("T259 ArchiveLayer dynamic stream-array layout was inconsistent");
                return;
            }

            const auto* const name = TextureArchiveNameSlot(
                a_layer, targetArchiveIndex);
            const auto* const metadataSlot = TextureArchiveMetadataSlot(
                a_layer, targetArchiveIndex);
            if (!name || !metadataSlot || *name != *a_archiveID ||
                *metadataSlot != a_metadata ||
                FindTextureArchive(a_layer, a_archiveID) != targetArchiveIndex) {
                Refuse("T259 archive ID/metadata sidecar registration mismatched");
                return;
            }

            auto* const nativeStream = files[targetArchiveIndex].value;
            auto* const resolvedStream = ResolveTextureStream(a_layer, entry.data());
            std::uint32_t resolvedMetadata{};
            std::uint32_t resolvedIndex = kInvalidArchiveIndex;
            const auto metadataResolved = TryResolveTextureMetadata(
                a_layer, entry.data(), std::addressof(resolvedMetadata),
                std::addressof(resolvedIndex));
            if (!nativeStream || resolvedStream != nativeStream ||
                resolvedIndex != targetArchiveIndex || !metadataResolved ||
                resolvedMetadata != a_metadata) {
                Refuse("T259 full-index stream/metadata sidecar resolution mismatched");
                return;
            }

            {
                std::lock_guard lock(g_stateLock);
                if (!g_armed.load(std::memory_order_acquire) ||
                    g_state.targetArchiveIndex != targetArchiveIndex ||
                    g_workerScheduled.exchange(true, std::memory_order_acq_rel)) {
                    return;
                }
                g_state.archiveID = *a_archiveID;
                g_state.metadata = resolvedMetadata;
                ReplaceStream(std::addressof(g_state.stream), nativeStream);
            }

            try {
                std::thread([] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    Run();
                }).detach();
                logger::info(
                    "[diag] DX10 headless probe scheduled after T259 archive index {} "
                    "registration", a_archiveIndex);
            } catch (...) {
                {
                    std::lock_guard lock(g_stateLock);
                    ReleaseStateStream();
                    g_workerScheduled.store(false, std::memory_order_release);
                }
                Refuse("T259 delayed worker could not start");
            }
        } catch (const std::exception& error) {
            Refuse(error.what());
        } catch (...) {
            Refuse("T259 registration validation raised an unknown exception");
        }
    }
}
