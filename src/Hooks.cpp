#include "PCH.h"

#include "Hooks.h"

#include "ArchiveState.h"
#include "Diagnostics.h"
#include "Dx10Probe.h"
#include "GeneralProbe.h"
#include "Logging.h"
#include "PatchTransaction.h"

namespace BA2Limit
{
    namespace
    {
        using GeneralLookup_t = std::uint32_t (*)(void*, const ResourceID*);
        using GeneralAddDataFile_t = void (*)(void*, StreamSlot*, const ResourceID*, std::uint32_t);
        using GeneralAddEntries_t = std::uint32_t (*)(void*, void*, std::uint32_t);
        using GeneralInsertEntry_t = bool (*)(void*, void*, const ResourceID*, void*);
        using GeneralLowerInsert_t = bool (*)(void*, void*, const ResourceID*, void*);
        using GeneralClear_t = std::uint32_t (*)(void*);
        using GeneralCtor_t = void* (*)(void*);
        using GeneralDtor_t = void (*)(void*);
        using TextureClear_t = std::uint32_t (*)(void*);
        using TextureCtor_t = void* (*)(void*);
        using TextureDtor_t = void (*)(void*);
        using TextureCopy_t = void* (*)(void*, const void*);

        GeneralLookup_t      g_generalLookup;
        GeneralAddDataFile_t g_generalAddDataFile;
        GeneralAddEntries_t  g_generalAddEntries;
        GeneralInsertEntry_t g_generalInsertEntry;
        GeneralLowerInsert_t g_generalLowerInsert;
        GeneralClear_t       g_generalClear;
        GeneralCtor_t        g_generalCtor;
        GeneralDtor_t        g_generalDtor;
        TextureClear_t       g_textureClear;
        TextureCtor_t        g_textureCtor;
        TextureDtor_t        g_textureDtor;
        TextureCopy_t        g_textureCopy;

        thread_local std::uint32_t g_activeGeneralArchiveIndex = kInvalidArchiveIndex;
        std::atomic_bool g_generalOverflowReported{};
        std::atomic_bool g_textureOverflowReported{};

        constexpr std::ptrdiff_t kGeneralCountOffset = 0x1C30;
        constexpr std::ptrdiff_t kGeneralIndexInManagerOffset = 0x10;
        constexpr std::ptrdiff_t kGeneralIndexFromClearSink = -0x8;
        constexpr std::ptrdiff_t kTextureLayerFromClearSink = -0x10;

        struct GeneralHookManifest
        {
            std::uint32_t lookup;
            std::uint32_t addDataFile;
            std::uint32_t addEntries;
            std::uint32_t insertEntry;
            std::uint32_t clear;
            std::uint32_t destructor;
            std::uint32_t constructor;
            std::uint32_t lowerInsert;
            std::uint32_t entryIndexWrite;
            std::uint32_t entryIndexContinue;
            std::uint32_t bulkEntryIndexWrite;
            std::uint32_t bulkEntryIndexContinue;
            std::uint32_t bulkCapCleanup;
            std::uint32_t bulkIndexTruncation;
            std::uint32_t bulkInsert;
            std::uint32_t bulkInsertContinue;
            std::uint32_t readerFlagsWrite;
            std::uint32_t readerFlagsContinue;
            std::uint32_t readerCloneMask;
            std::uint32_t asyncReaderResolve;
            std::uint32_t asyncReaderContinue;
            std::uint32_t readerResolve;
            std::uint32_t readerContinue;
            std::uint32_t asyncResolve;
            std::uint32_t asyncContinue;
            std::uint32_t asyncFailure;
            std::uint32_t replicateResolve;
            std::uint32_t replicateContinue;
            std::uint32_t replicateInsert;
            std::uint32_t replicateInsertContinue;
        };

        struct TextureHookManifest
        {
            std::uint32_t constructor;
            std::uint32_t destructor;
            std::uint32_t clear;
            std::uint32_t copyEntry;
            std::uint32_t lookup;
            std::uint32_t lookupHasEntries;
            std::uint32_t lookupNoEntries;
            std::uint32_t cleanup;
            std::uint32_t entryIndexWrite;
            std::uint32_t entryIndexContinue;
            std::uint32_t acceptedEntryCommit;
            std::uint32_t acceptedEntryContinue;
            std::uint32_t indexTruncation;
            std::uint32_t archiveTables;
            std::uint32_t archiveTablesNativeContinue;
            std::uint32_t replacementMetadata;
            std::uint32_t loadStreamIndex;
            std::uint32_t loadStreamContinue;
            std::uint32_t loadMetadata;
            std::uint32_t loadMetadataContinue;
        };

        struct RuntimeHookManifest
        {
            std::string_view       label;
            bool                   is116244;
            GeneralHookManifest    general;
            TextureHookManifest    texture;
        };

        constexpr RuntimeHookManifest kManifest116236{
            .label = "1.16.236.0",
            .is116244 = false,
            .general = {
                .lookup = 0x27DF900,
                .addDataFile = 0x27DFA10,
                .addEntries = 0x27DFB80,
                .insertEntry = 0x27DF700,
                .clear = 0x27DFEB0,
                .destructor = 0x27E0070,
                .constructor = 0x27E0140,
                .lowerInsert = 0x27E5C30,
                .entryIndexWrite = 0x27DFC6E,
                .entryIndexContinue = 0x27DFC76,
                .bulkEntryIndexWrite = 0x27E0753,
                .bulkEntryIndexContinue = 0x27E075B,
                .bulkCapCleanup = 0x27E0A51,
                .bulkIndexTruncation = 0x27E0A3B,
                .bulkInsert = 0x27E08AE,
                .bulkInsertContinue = 0x27E08B3,
                .readerFlagsWrite = 0x27E3D5B,
                .readerFlagsContinue = 0x27E3D61,
                .readerCloneMask = 0x27E22E9,
                .asyncReaderResolve = 0x27E3151,
                .asyncReaderContinue = 0x27E316B,
                .readerResolve = 0x27E3C4D,
                .readerContinue = 0x27E3C71,
                .asyncResolve = 0x27E3F36,
                .asyncContinue = 0x27E3F60,
                .asyncFailure = 0x27E40AF,
                .replicateResolve = 0x27E5201,
                .replicateContinue = 0x27E5224,
                .replicateInsert = 0x27E43FD,
                .replicateInsertContinue = 0x27E4412,
            },
            .texture = {
                .constructor = 0x24909D0,
                .destructor = 0x2490C90,
                .clear = 0x24914E0,
                .copyEntry = 0x248FD50,
                .lookup = 0x2491113,
                .lookupHasEntries = 0x2491120,
                .lookupNoEntries = 0x24912D1,
                .cleanup = 0x249146E,
                .entryIndexWrite = 0x24911B9,
                .entryIndexContinue = 0x24911C1,
                .acceptedEntryCommit = 0x24912AC,
                .acceptedEntryContinue = 0x24912B8,
                .indexTruncation = 0x24912DF,
                .archiveTables = 0x249133B,
                .archiveTablesNativeContinue = 0x249136B,
                .replacementMetadata = 0x2491466,
                .loadStreamIndex = 0x24C4A46,
                .loadStreamContinue = 0x24C4A59,
                .loadMetadata = 0x24C4C11,
                .loadMetadataContinue = 0x24C4C2E,
            },
        };

        constexpr RuntimeHookManifest kManifest116244{
            .label = "1.16.244.0",
            .is116244 = true,
            .general = {
                .lookup = 0x27DD230,
                .addDataFile = 0x27DD340,
                .addEntries = 0x27DD4B0,
                .insertEntry = 0x27DD030,
                .clear = 0x27DD7E0,
                .destructor = 0x27DD9A0,
                .constructor = 0x27DDA70,
                .lowerInsert = 0x27E3510,
                .entryIndexWrite = 0x27DD59E,
                .entryIndexContinue = 0x27DD5A6,
                .bulkEntryIndexWrite = 0x27DE083,
                .bulkEntryIndexContinue = 0x27DE08B,
                .bulkCapCleanup = 0x27DE381,
                .bulkIndexTruncation = 0x27DE36B,
                .bulkInsert = 0x27DE1DE,
                .bulkInsertContinue = 0x27DE1E3,
                .readerFlagsWrite = 0x27E166B,
                .readerFlagsContinue = 0x27E1671,
                .readerCloneMask = 0x27DFC19,
                .asyncReaderResolve = 0x27E0A81,
                .asyncReaderContinue = 0x27E0A9B,
                .readerResolve = 0x27E155D,
                .readerContinue = 0x27E1581,
                .asyncResolve = 0x27E1846,
                .asyncContinue = 0x27E1870,
                .asyncFailure = 0x27E19BF,
                .replicateResolve = 0x27E2B11,
                .replicateContinue = 0x27E2B34,
                .replicateInsert = 0x27E1D0D,
                .replicateInsertContinue = 0x27E1D22,
            },
            .texture = {
                .constructor = 0x248E750,
                .destructor = 0x248EA10,
                .clear = 0x248F260,
                .copyEntry = 0x248DAD0,
                .lookup = 0x248EE93,
                .lookupHasEntries = 0x248EEA0,
                .lookupNoEntries = 0x248F051,
                .cleanup = 0x248F1EE,
                .entryIndexWrite = 0x248EF39,
                .entryIndexContinue = 0x248EF41,
                .acceptedEntryCommit = 0x248F02C,
                .acceptedEntryContinue = 0x248F038,
                .indexTruncation = 0x248F05F,
                .archiveTables = 0x248F0BB,
                .archiveTablesNativeContinue = 0x248F0EB,
                .replacementMetadata = 0x248F1E6,
                .loadStreamIndex = 0x24C2816,
                .loadStreamContinue = 0x24C2829,
                .loadMetadata = 0x24C29E1,
                .loadMetadataContinue = 0x24C29FE,
            },
        };

        [[nodiscard]] constexpr const RuntimeHookManifest* SelectManifest(
            const REL::Version& a_runtime) noexcept
        {
            if (a_runtime == REL::Version{ 1, 16, 236, 0 }) {
                return std::addressof(kManifest116236);
            }
            if (a_runtime == REL::Version{ 1, 16, 244, 0 }) {
                return std::addressof(kManifest116244);
            }
            return nullptr;
        }

        void RecordDiagnosticFailure(const Diagnostic::Event a_event,
                                     const std::uint32_t a_archiveIndex,
                                     const Diagnostic::Failure a_failure) noexcept
        {
            if (Diagnostic::IsOverflowIndex(a_archiveIndex) ||
                a_archiveIndex >= kInvalidArchiveIndex) {
                (void)Diagnostic::GetRecorder().RecordFailure(
                    a_event, a_archiveIndex, a_failure);
            }
        }

        void RecordGeneralEntryCommit(const ResourceID* a_id, const void* a_payload,
                                      const std::uint32_t a_archiveIndex) noexcept
        {
            if (!Diagnostic::IsOverflowIndex(a_archiveIndex)) {
                return;
            }
            if (!a_id || !a_payload) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralEntryCommit,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kMissingEntry);
                return;
            }

            const auto resolved = GetGeneralEntryIndex(a_id, a_payload);
            const auto low = *static_cast<const std::uint8_t*>(a_payload);
            if (resolved != a_archiveIndex || low != static_cast<std::uint8_t>(a_archiveIndex)) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralEntryCommit,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kIndexMismatch);
                return;
            }
            (void)Diagnostic::GetRecorder().RecordHit(
                Diagnostic::Event::kGeneralEntryCommit, a_archiveIndex);
        }

        void RecordTextureEntryCommit(const void* a_entry,
                                      const std::uint32_t a_archiveIndex) noexcept
        {
            if (!Diagnostic::IsOverflowIndex(a_archiveIndex)) {
                return;
            }
            if (!a_entry) {
                RecordDiagnosticFailure(Diagnostic::Event::kTextureEntryCommit,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kMissingEntry);
                return;
            }

            const auto resolved = GetTextureEntryIndex(a_entry);
            const auto low = *(static_cast<const std::uint8_t*>(a_entry) + 0xC);
            if (resolved != a_archiveIndex || low != static_cast<std::uint8_t>(a_archiveIndex)) {
                RecordDiagnosticFailure(Diagnostic::Event::kTextureEntryCommit,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kIndexMismatch);
                return;
            }
            (void)Diagnostic::GetRecorder().RecordHit(
                Diagnostic::Event::kTextureEntryCommit, a_archiveIndex);
        }

        [[nodiscard]] void* ResolveGeneralForDiagnostics(
            const Diagnostic::Event a_event, void* a_index, const ResourceID* a_id,
            const void* a_entryPayload, const bool a_async,
            std::uint32_t* a_resolvedIndex) noexcept
        {
            std::uint32_t archiveIndex = kInvalidArchiveIndex;
            auto* stream = ResolveGeneralStream(a_index, a_id, a_entryPayload,
                                                a_async, std::addressof(archiveIndex));
            if (a_resolvedIndex) {
                *a_resolvedIndex = archiveIndex;
            }
            if (Diagnostic::IsOverflowIndex(archiveIndex)) {
                if (stream) {
                    (void)Diagnostic::GetRecorder().RecordHit(a_event, archiveIndex);
                } else {
                    RecordDiagnosticFailure(a_event, archiveIndex,
                                            Diagnostic::Failure::kMissingStream);
                }
            }
            return stream;
        }

        [[nodiscard]] void* GeneralSyncResolveDiagnostic(
            void* a_index, const ResourceID* a_id, const void* a_entryPayload,
            const bool a_async, std::uint32_t* a_resolvedIndex) noexcept
        {
            return ResolveGeneralForDiagnostics(Diagnostic::Event::kGeneralSyncResolve,
                                                a_index, a_id, a_entryPayload,
                                                a_async, a_resolvedIndex);
        }

        [[nodiscard]] void* GeneralAsyncResolveDiagnostic(
            void* a_index, const ResourceID* a_id, const void* a_entryPayload,
            const bool a_async, std::uint32_t* a_resolvedIndex) noexcept
        {
            return ResolveGeneralForDiagnostics(Diagnostic::Event::kGeneralAsyncResolve,
                                                a_index, a_id, a_entryPayload,
                                                a_async, a_resolvedIndex);
        }

        [[nodiscard]] void* GeneralReplicateResolveDiagnostic(
            void* a_index, const ResourceID* a_id, const void* a_entryPayload,
            const bool a_async, std::uint32_t* a_resolvedIndex) noexcept
        {
            return ResolveGeneralForDiagnostics(Diagnostic::Event::kGeneralReplicateResolve,
                                                a_index, a_id, a_entryPayload,
                                                a_async, a_resolvedIndex);
        }

        [[nodiscard]] void* GeneralAsyncReaderResolveDiagnostic(
            void* a_index, const std::uint32_t a_archiveIndex,
            const bool a_async) noexcept
        {
            auto* stream = ResolveGeneralStreamByIndex(a_index, a_archiveIndex, a_async);
            if (Diagnostic::IsOverflowIndex(a_archiveIndex)) {
                if (stream) {
                    (void)Diagnostic::GetRecorder().RecordHit(
                        Diagnostic::Event::kGeneralAsyncReaderResolve, a_archiveIndex);
                } else {
                    RecordDiagnosticFailure(Diagnostic::Event::kGeneralAsyncReaderResolve,
                                            a_archiveIndex,
                                            Diagnostic::Failure::kMissingStream);
                }
            }
            return stream;
        }

        [[nodiscard]] bool RegisterTextureArchiveDiagnostic(
            void* a_layer, const std::uint32_t a_archiveIndex,
            const ResourceID* a_id, const std::uint32_t a_metadata) noexcept
        {
            const auto registered = RegisterTextureArchive(
                a_layer, a_archiveIndex, a_id, a_metadata);
            if (!Diagnostic::IsOverflowIndex(a_archiveIndex)) {
                return registered;
            }
            if (registered &&
                !g_textureOverflowReported.exchange(true, std::memory_order_acq_rel)) {
                try {
                    logger::info("DX10 archive registry crossed the native limit at full index {}",
                                 a_archiveIndex);
                } catch (...) {
                    // Status logging must never throw through an engine hook.
                }
            }
            if (!registered) {
                const auto failure = !a_layer ? Diagnostic::Failure::kMissingOwner :
                    (!a_id ? Diagnostic::Failure::kMissingEntry :
                             Diagnostic::Failure::kRegistrationRejected);
                RecordDiagnosticFailure(Diagnostic::Event::kTextureArchiveRegistration,
                                        a_archiveIndex, failure);
                return false;
            }

            const auto* name = TextureArchiveNameSlot(a_layer, a_archiveIndex);
            const auto* metadata = TextureArchiveMetadataSlot(a_layer, a_archiveIndex);
            if (!name || !metadata) {
                RecordDiagnosticFailure(Diagnostic::Event::kTextureArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kMissingSlot);
            } else if (*name != *a_id || *metadata != a_metadata ||
                       FindTextureArchive(a_layer, a_id) != a_archiveIndex) {
                RecordDiagnosticFailure(Diagnostic::Event::kTextureArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kIndexMismatch);
            } else {
                (void)Diagnostic::GetRecorder().RecordHit(
                    Diagnostic::Event::kTextureArchiveRegistration, a_archiveIndex);
            }
            Dx10Probe::NotifyTextureArchiveRegistered(
                a_layer, a_archiveIndex, a_id, a_metadata);
            return registered;
        }

        [[nodiscard]] std::uint32_t TextureStreamIndexDiagnostic(
            void* a_layer, const void* a_entry) noexcept
        {
            const auto archiveIndex = GetTextureEntryIndex(a_entry);
            if (Diagnostic::IsOverflowIndex(archiveIndex)) {
                if (ResolveTextureStream(a_layer, a_entry)) {
                    (void)Diagnostic::GetRecorder().RecordHit(
                        Diagnostic::Event::kTextureStreamResolve, archiveIndex);
                } else {
                    RecordDiagnosticFailure(Diagnostic::Event::kTextureStreamResolve,
                                            archiveIndex,
                                            Diagnostic::Failure::kMissingStream);
                }
            }
            return archiveIndex;
        }

        [[nodiscard]] std::uint32_t TextureMetadataDiagnostic(
            void* a_layer, const void* a_entry) noexcept
        {
            std::uint32_t metadata{};
            std::uint32_t archiveIndex = kInvalidArchiveIndex;
            const auto resolved = TryResolveTextureMetadata(
                a_layer, a_entry, std::addressof(metadata), std::addressof(archiveIndex));
            if (Diagnostic::IsOverflowIndex(archiveIndex)) {
                if (resolved) {
                    (void)Diagnostic::GetRecorder().RecordHit(
                        Diagnostic::Event::kTextureMetadataResolve, archiveIndex);
                } else {
                    RecordDiagnosticFailure(Diagnostic::Event::kTextureMetadataResolve,
                                            archiveIndex,
                                            Diagnostic::Failure::kMissingSlot);
                }
            }
            return metadata;
        }

        [[nodiscard]] std::uint32_t GeneralLookupHook(void* a_index,
                                                      const ResourceID* a_id) noexcept
        {
            if (const auto extended = FindGeneralArchive(a_index, a_id);
                extended != kInvalidArchiveIndex) {
                return extended;
            }
            const auto nativeResult = g_generalLookup(a_index, a_id);
            const auto nativeCount = *reinterpret_cast<const std::uint32_t*>(
                static_cast<const std::byte*>(a_index) + kGeneralCountOffset);
            if (nativeResult < nativeCount || nativeCount < kNativeArchiveSlots) {
                return nativeResult;
            }
            return NextGeneralArchiveIndex(a_index);
        }

        void GeneralAddDataFileHook(void* a_index, StreamSlot* a_stream,
                                    const ResourceID* a_id,
                                    const std::uint32_t a_archiveIndex) noexcept
        {
            if (a_archiveIndex < kNativeArchiveSlots) {
                g_generalAddDataFile(a_index, a_stream, a_id, a_archiveIndex);
                (void)RecordGeneralArchive(a_index, a_id, a_archiveIndex);
                return;
            }

            if (!a_index || !a_stream || !a_id || a_archiveIndex >= kInvalidArchiveIndex) {
                const auto failure = !a_index ? Diagnostic::Failure::kMissingOwner :
                    (!a_stream || !a_id ? Diagnostic::Failure::kMissingEntry :
                                         Diagnostic::Failure::kInvalidIndex);
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralArchiveRegistration,
                                        a_archiveIndex, failure);
                Logging::SafeCall([&] {
                    logger::critical(
                        "Rejected ordinary BA2 archive index {} (0x{:X}); 0xFFFF is reserved",
                        a_archiveIndex, a_archiveIndex);
                });
                return;
            }

            auto* dataSlot = GeneralDataFileSlot(a_index, a_archiveIndex);
            auto* asyncSlot = GeneralAsyncDataFileSlot(a_index, a_archiveIndex);
            auto* nameSlot = GeneralArchiveNameSlot(a_index, a_archiveIndex);
            if (!dataSlot || !asyncSlot || !nameSlot) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kMissingSlot);
                Logging::SafeCall([&] {
                    logger::critical("Failed to allocate ordinary BA2 sidecar slot {}",
                                     a_archiveIndex);
                });
                return;
            }

            ReplaceStream(dataSlot, a_stream->value);
            if (a_stream->value) {
                const auto vtable = *static_cast<std::uintptr_t**>(a_stream->value);
                const auto createAsync =
                    reinterpret_cast<void (*)(void*, StreamSlot*)>(vtable[0x10]);
                // Starfield deliberately ignores RAX here. ReaderStream can
                // populate the output smart pointer and still leave EAX=8, so
                // the output slot—not the incidental return register—is the
                // authoritative result.
                createAsync(a_stream->value, asyncSlot);
            } else {
                ReplaceStream(asyncSlot, nullptr);
            }

            *nameSlot = *a_id;
            if (!RecordGeneralArchive(a_index, a_id, a_archiveIndex)) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kRegistrationRejected);
                Logging::SafeCall([&] {
                    logger::critical("Failed to index ordinary BA2 sidecar slot {}",
                                     a_archiveIndex);
                });
                return;
            }

            if (!g_generalOverflowReported.exchange(true, std::memory_order_acq_rel)) {
                try {
                    logger::info("GNRL archive registry crossed the native limit at full index {}",
                                 a_archiveIndex);
                } catch (...) {
                    // Status logging must never throw through an engine hook.
                }
            }

            if (!dataSlot->value) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kMissingStream);
            } else if (*nameSlot != *a_id ||
                       FindGeneralArchive(a_index, a_id) != a_archiveIndex) {
                RecordDiagnosticFailure(Diagnostic::Event::kGeneralArchiveRegistration,
                                        a_archiveIndex,
                                        Diagnostic::Failure::kIndexMismatch);
            } else {
                (void)Diagnostic::GetRecorder().RecordHit(
                    Diagnostic::Event::kGeneralArchiveRegistration, a_archiveIndex);
            }

            // Keep the engine's physical count at 256. Its native lookup and
            // clear loops index fixed arrays directly; logical overflow is
            // tracked by the sidecar's nextArchiveIndex instead.
            Logging::SafeCall([&] {
                logger::debug("Registered ordinary BA2 overflow slot {}", a_archiveIndex);
            });
            GeneralProbe::NotifyGeneralArchiveRegistered(a_archiveIndex);
        }

        [[nodiscard]] std::uint32_t GeneralAddEntriesHook(void* a_index, void* a_reader,
                                                          const std::uint32_t a_archiveIndex) noexcept
        {
            if (a_archiveIndex >= kInvalidArchiveIndex) {
                Logging::SafeCall([&] {
                    logger::critical("Refusing entries for reserved ordinary BA2 index 0x{:X}",
                                     a_archiveIndex);
                });
                return static_cast<std::uint32_t>(RE::BSResource::ErrorCode::kInvalidParam);
            }
            const auto previous = std::exchange(g_activeGeneralArchiveIndex, a_archiveIndex);
            const auto result = g_generalAddEntries(a_index, a_reader, a_archiveIndex);
            g_activeGeneralArchiveIndex = previous;
            return result;
        }

        [[nodiscard]] bool GeneralInsertEntryHook(void* a_index, void* a_sourceCursor,
                                                  const ResourceID* a_destinationID,
                                                  void* a_sourcePayload) noexcept
        {
            auto archiveIndex = g_activeGeneralArchiveIndex;
            if (archiveIndex == kInvalidArchiveIndex && a_sourcePayload) {
                archiveIndex = *static_cast<const std::uint8_t*>(a_sourcePayload);
                const auto flags = *reinterpret_cast<const std::uint16_t*>(
                    static_cast<const std::byte*>(a_sourcePayload) + 2);
                if (flags != 0 && a_sourceCursor) {
                    const auto sourceEntry = *reinterpret_cast<void* const*>(
                        static_cast<const std::byte*>(a_sourceCursor) + 0x18);
                    const auto sourceID = *reinterpret_cast<const ResourceID* const*>(
                        static_cast<const std::byte*>(a_sourceCursor) + 0x10);
                    if (sourceEntry == a_sourcePayload && sourceID) {
                        archiveIndex = GetGeneralEntryIndex(sourceID, a_sourcePayload);
                    }
                }
            }

            PrepareGeneralEntryIndex(a_sourcePayload, archiveIndex);
            const auto result = g_generalInsertEntry(a_index, a_sourceCursor,
                                                     a_destinationID, a_sourcePayload);
            // The tree helper's bool describes how insertion was performed, not
            // whether the entry was accepted.  true means it allocated a fresh
            // node and copied the payload itself; false means this caller merged
            // the payload into the existing node.  Both outcomes retain the
            // source archive index and therefore need the sidecar mapping.
            CommitGeneralEntryIndex(a_destinationID, archiveIndex);
            RecordGeneralEntryCommit(a_destinationID, a_sourcePayload, archiveIndex);
            return result;
        }

        [[nodiscard]] bool GeneralReplicateInsertHook(void* a_registry, void* a_cursor,
                                                       const ResourceID* a_destinationID,
                                                       void* a_sourcePayload) noexcept
        {
            if (!a_sourcePayload) {
                return g_generalLowerInsert(a_registry, a_cursor,
                                            a_destinationID, a_sourcePayload);
            }
            const auto* sourceID = reinterpret_cast<const ResourceID*>(
                static_cast<const std::byte*>(a_sourcePayload) - 0x10);
            const auto archiveIndex = GetGeneralEntryIndex(sourceID, a_sourcePayload);
            PrepareGeneralEntryIndex(a_sourcePayload, archiveIndex);
            const auto result = g_generalLowerInsert(a_registry, a_cursor,
                                                     a_destinationID, a_sourcePayload);
            CommitGeneralEntryIndex(a_destinationID, archiveIndex);
            RecordGeneralEntryCommit(a_destinationID, a_sourcePayload, archiveIndex);
            return result;
        }

        [[nodiscard]] bool GeneralBulkInsertHook(void* a_registry, void* a_cursor,
                                                 const ResourceID* a_destinationID,
                                                 void* a_sourcePayload,
                                                 const std::uint32_t a_archiveIndex) noexcept
        {
            if (a_archiveIndex >= kInvalidArchiveIndex) {
                return true;
            }
            PrepareGeneralEntryIndex(a_sourcePayload, a_archiveIndex);
            const auto result = g_generalLowerInsert(a_registry, a_cursor,
                                                     a_destinationID, a_sourcePayload);
            CommitGeneralEntryIndex(a_destinationID, a_archiveIndex);
            RecordGeneralEntryCommit(a_destinationID, a_sourcePayload, a_archiveIndex);
            return result;
        }

        [[nodiscard]] std::uint32_t GeneralClearHook(void* a_clearSink) noexcept
        {
            auto* index = static_cast<std::byte*>(a_clearSink) + kGeneralIndexFromClearSink;
            auto& count = *reinterpret_cast<std::uint32_t*>(index + kGeneralCountOffset);
            if (count > kNativeArchiveSlots) {
                // The original clear loop directly indexes the native pointer
                // arrays. It must only see their physical 256-element extent.
                count = kNativeArchiveSlots;
            }
            const auto result = g_generalClear(a_clearSink);
            ResetGeneralState(index);
            return result;
        }

        [[nodiscard]] void* GeneralCtorHook(void* a_manager) noexcept
        {
            auto* result = g_generalCtor(a_manager);
            InitializeGeneralState(static_cast<std::byte*>(a_manager) + kGeneralIndexInManagerOffset);
            return result;
        }

        void GeneralDtorHook(void* a_index) noexcept
        {
            ResetGeneralState(a_index);
            g_generalDtor(a_index);
        }

        [[nodiscard]] std::uint32_t TextureClearHook(void* a_clearSink) noexcept
        {
            const auto result = g_textureClear(a_clearSink);
            ResetTextureState(static_cast<std::byte*>(a_clearSink) + kTextureLayerFromClearSink);
            return result;
        }

        [[nodiscard]] void* TextureCtorHook(void* a_layer) noexcept
        {
            auto* result = g_textureCtor(a_layer);
            InitializeTextureState(a_layer);
            return result;
        }

        void TextureDtorHook(void* a_layer) noexcept
        {
            ResetTextureState(a_layer);
            g_textureDtor(a_layer);
        }

        [[nodiscard]] void* TextureAcceptedEntryHook(void* a_destination,
                                                     const void* a_source,
                                                     const std::uint32_t a_archiveIndex,
                                                     const bool a_inserted) noexcept
        {
            // The lower tree insertion returns true after it has copied a fresh
            // node itself.  False identifies an existing-key merge for which
            // the caller performs the explicit copy.  RCX is the retained tree
            // entry in both cases at this hook site.
            auto* retained = a_inserted ? a_destination :
                                          g_textureCopy(a_destination, a_source);
            CommitTextureEntryIndex(retained, a_archiveIndex);
            RecordTextureEntryCommit(retained, a_archiveIndex);
            Dx10Probe::CaptureAcceptedEntry(retained, a_archiveIndex);
            return retained;
        }

        class GeneralEntryIndexStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralEntryIndexStub(const std::uintptr_t a_continue)
            {
                lea(rcx, ptr[rbp - 0x48]);
                mov(edx, r14d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&PrepareGeneralEntryIndex));
                call(rax);
                mov(rax, ptr[rsi + 0x10]);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralAsyncReaderResolveStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralAsyncReaderResolveStub(const std::uintptr_t a_continue)
            {
                mov(rcx, ptr[rbx + 0x20]);
                mov(edx, ptr[rsi + 0x44]);
                shr(edx, 16);
                mov(r8d, 1);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralAsyncReaderResolveDiagnostic));
                call(rax);
                mov(rcx, ptr[rbx + 0x20]);
                mov(rdx, rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralReaderFlagsStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralReaderFlagsStub(const std::uintptr_t a_continue)
            {
                mov(eax, r11d);
                cmp(word[rdi + 2], 0);
                Xbyak::Label haveIndex;
                je(haveIndex);
                mov(eax, ptr[rsp + 0x30]);
                L(haveIndex);
                mov(r8d, eax);
                and_(r8d, 0xFFFF);
                shl(r8d, 16);
                and_(eax, 0xFF);
                and_(ecx, 0xFFFF);
                or_(ecx, eax);
                or_(ecx, r8d);
                mov(ptr[rdx + 0x44], ecx);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralBulkEntryIndexStub final : public Xbyak::CodeGenerator
        {
        public:
            GeneralBulkEntryIndexStub(const std::uintptr_t a_continue,
                                      const std::uintptr_t a_capCleanup)
            {
                mov(r8d, ptr[rsp + 0x50]);
                cmp(r8d, kInvalidArchiveIndex);
                Xbyak::Label accepted;
                jb(accepted);
                mov(r14d, static_cast<std::uint32_t>(RE::BSResource::ErrorCode::kInvalidParam));
                mov(rsi, ptr[rbp - 0x80]);
                mov(r11, a_capCleanup);
                jmp(r11);
                L(accepted);
                lea(rcx, ptr[rsp + 0x28]);
                mov(edx, r8d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&PrepareGeneralEntryIndex));
                call(rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralReaderResolveStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralReaderResolveStub(const std::uintptr_t a_continue)
            {
                mov(rcx, ptr[rbx + 0x20]);
                mov(rdx, ptr[rbx + 0x10]);
                mov(r8, rdi);
                xor_(r9d, r9d);
                lea(rax, ptr[rsp + 0x30]);
                mov(ptr[rsp + 0x20], rax);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralSyncResolveDiagnostic));
                call(rax);
                xor_(ebx, ebx);
                mov(ptr[rsp + 0x98], rbx);
                mov(rdx, rax);
                mov(esi, ebx);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralAsyncResolveStub final : public Xbyak::CodeGenerator
        {
        public:
            GeneralAsyncResolveStub(const std::uintptr_t a_continue,
                                    const std::uintptr_t a_failure)
            {
                mov(rdx, ptr[rcx + 0x10]);
                mov(r8, rsi);
                mov(rcx, ptr[rcx + 0x20]);
                mov(r9d, 1);
                mov(qword[rsp + 0x20], 0);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralAsyncResolveDiagnostic));
                call(rax);
                test(rax, rax);
                Xbyak::Label resolved;
                jnz(resolved);
                mov(r11, a_failure);
                jmp(r11);
                L(resolved);
                xor_(edi, edi);
                mov(ptr[rsp + 0x70], rdi);
                mov(ptr[rsp + 0x80], rdi);
                mov(rcx, rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralReplicateResolveStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralReplicateResolveStub(const std::uintptr_t a_continue)
            {
                mov(rcx, ptr[rsp + 0x60]);
                mov(rdx, rbx);
                mov(r8, rdi);
                xor_(r9d, r9d);
                mov(qword[rsp + 0x20], 0);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralReplicateResolveDiagnostic));
                call(rax);
                xor_(ebx, ebx);
                mov(ptr[rsp + 0xA8], rbx);
                mov(rdx, rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralReplicateInsertStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralReplicateInsertStub(const std::uintptr_t a_continue)
            {
                lea(r9, ptr[rdi + 0x10]);
                lea(r8, ptr[rbp - 0x19]);
                lea(rdx, ptr[rbp - 0x29]);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralReplicateInsertHook));
                call(rax);
                movzx(r9d, al);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class GeneralBulkInsertStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit GeneralBulkInsertStub(const std::uintptr_t a_continue)
            {
                mov(eax, ptr[rsp + 0x50]);
                mov(ptr[rsp + 0x20], rax);
                mov(rax, reinterpret_cast<std::uintptr_t>(&GeneralBulkInsertHook));
                call(rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class TextureArchiveLookupStub final : public Xbyak::CodeGenerator
        {
        public:
            TextureArchiveLookupStub(const std::uintptr_t a_hasEntries,
                                     const std::uintptr_t a_noEntries,
                                     const std::uintptr_t a_capCleanup)
            {
                mov(rcx, r9);
                lea(rdx, ptr[rbx + 0x20]);
                mov(r8d, r12d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&ResolveTextureArchiveIndex));
                call(rax);
                mov(r12d, eax);
                cmp(r12d, kInvalidArchiveIndex);
                Xbyak::Label accepted;
                jb(accepted);
                mov(r11, a_capCleanup);
                jmp(r11);
                L(accepted);
                xor_(r15d, r15d);
                cmp(ptr[rbx + 0x3C], r13d);
                Xbyak::Label hasEntries;
                ja(hasEntries);
                mov(r11, a_noEntries);
                jmp(r11);
                L(hasEntries);
                mov(r11, a_hasEntries);
                jmp(r11);
            }
        };

        class TextureEntryIndexStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit TextureEntryIndexStub(const std::uintptr_t a_continue)
            {
                mov(rcx, ptr[rdi + 0x10]);
                mov(edx, r12d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&PrepareTextureEntryIndex));
                call(rax);
                mov(rax, ptr[rdi + 0x8]);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class TextureArchiveRegisterStub final : public Xbyak::CodeGenerator
        {
        public:
            TextureArchiveRegisterStub(const std::uintptr_t a_nativeContinue,
                                       const std::uintptr_t a_overflowContinue)
            {
                lea(rcx, ptr[rsi - 0x18]);
                mov(edx, ebp);
                lea(r8, ptr[rbx + 0x20]);
                mov(r9d, r15d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&RegisterTextureArchiveDiagnostic));
                call(rax);
                cmp(ebp, kNativeArchiveSlots);
                Xbyak::Label native;
                jb(native);
                mov(r11, a_overflowContinue);
                jmp(r11);
                L(native);
                mov(r11, a_nativeContinue);
                jmp(r11);
            }
        };

        class TextureAcceptedEntryStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit TextureAcceptedEntryStub(const std::uintptr_t a_continue)
            {
                movzx(r9d, al);
                mov(rdx, rbx);
                mov(r8d, r12d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&TextureAcceptedEntryHook));
                call(rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class TextureMetadataUpdateStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit TextureMetadataUpdateStub(const std::uintptr_t a_continue)
            {
                lea(rcx, ptr[rsi - 0x18]);
                mov(edx, ebp);
                mov(r8d, r15d);
                mov(rax, reinterpret_cast<std::uintptr_t>(&UpdateTextureArchiveMetadata));
                call(rax);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class TextureLoadStreamIndexStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit TextureLoadStreamIndexStub(const std::uintptr_t a_continue)
            {
                mov(ptr[rsp + 0x20], rcx);
                mov(ptr[rsp + 0x28], rdx);
                mov(rcx, rdi);
                add(rcx, 0x400);
                mov(rax, reinterpret_cast<std::uintptr_t>(&TextureStreamIndexDiagnostic));
                call(rax);
                mov(esi, eax);
                mov(rcx, ptr[rsp + 0x20]);
                mov(rdx, ptr[rsp + 0x28]);
                mov(eax, 1);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        class TextureLoadMetadataStub final : public Xbyak::CodeGenerator
        {
        public:
            explicit TextureLoadMetadataStub(const std::uintptr_t a_continue)
            {
                push(rdx);
                push(r9);
                push(r10);
                sub(rsp, 0x28);
                mov(r8, ptr[rbx]);
                mov(rcx, ptr[r8 + 0xB0]);
                add(rcx, 0x400);
                mov(rdx, ptr[rbx + 0x8]);
                mov(rax, reinterpret_cast<std::uintptr_t>(&TextureMetadataDiagnostic));
                call(rax);
                add(rsp, 0x28);
                pop(r10);
                pop(r9);
                pop(rdx);
                mov(ptr[rsp + 0x64], eax);
                mov(r8, ptr[rbx]);
                mov(r11, a_continue);
                jmp(r11);
            }
        };

        template <class T>
        [[nodiscard]] bool StageDetour(PatchTransaction& a_transaction,
                                       const std::string_view a_name,
                                       const std::uint32_t a_rva,
                                       const std::span<const std::uint8_t> a_expected,
                                       const std::uintptr_t a_hook,
                                       T& a_original)
        {
            std::uintptr_t gateway{};
            if (!a_transaction.AddDetour(a_name, a_rva, a_expected, a_hook, gateway)) {
                return false;
            }
            a_original = reinterpret_cast<T>(gateway);
            return true;
        }

        [[nodiscard]] bool StageGeneralHooks(PatchTransaction& a_transaction,
                                             const RuntimeHookManifest& a_manifest)
        {
            const auto& hooks = a_manifest.general;
            constexpr auto lookupPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x18
            });
            constexpr auto addDataFilePrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x10
            });
            constexpr auto addEntriesPrologue = std::to_array<std::uint8_t>({
                0x44, 0x89, 0x44, 0x24, 0x18
            });
            constexpr auto insertEntryPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x18
            });
            constexpr auto clearPrologue = std::to_array<std::uint8_t>({
                0x40, 0x53, 0x48, 0x83, 0xEC, 0x20
            });
            constexpr auto dtorPrologue = std::to_array<std::uint8_t>({
                0x40, 0x53, 0x48, 0x83, 0xEC, 0x20
            });
            constexpr auto ctorPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x4C, 0x24, 0x08
            });
            constexpr auto entryIndexWrite = std::to_array<std::uint8_t>({
                0x44, 0x88, 0x75, 0xB8,
                0x48, 0x8B, 0x46, 0x10
            });
            constexpr auto asyncReaderResolve = std::to_array<std::uint8_t>({
                0x48, 0x8B, 0x4B, 0x20,
                0x8B, 0x56, 0x44,
                0x0F, 0xB6, 0xD2,
                0x3B, 0x91, 0x30, 0x1C, 0x00, 0x00,
                0x73, 0x20,
                0x48, 0x8B, 0x94, 0xD1, 0x30, 0x08, 0x00, 0x00
            });
            constexpr auto readerResolve = std::to_array<std::uint8_t>({
                0x48, 0x8B, 0x4B, 0x20,
                0x0F, 0xB6, 0x07,
                0x3B, 0x81, 0x30, 0x1C, 0x00, 0x00,
                0x0F, 0x83, 0x81, 0x01, 0x00, 0x00,
                0x33, 0xDB,
                0x48, 0x89, 0x9C, 0x24, 0x98, 0x00, 0x00, 0x00,
                0x48, 0x8B, 0x54, 0xC1, 0x30,
                0x8B, 0xF3
            });
            constexpr auto asyncResolve = std::to_array<std::uint8_t>({
                0x48, 0x8B, 0x49, 0x20,
                0x0F, 0xB6, 0x06,
                0x3B, 0x81, 0x30, 0x1C, 0x00, 0x00,
                0x0F, 0x83, 0x66, 0x01, 0x00, 0x00,
                0x33, 0xFF,
                0x48, 0x89, 0x7C, 0x24, 0x70,
                0x48, 0x89, 0xBC, 0x24, 0x80, 0x00, 0x00, 0x00,
                0x48, 0x8B, 0x8C, 0xC1, 0x30, 0x08, 0x00, 0x00
            });
            constexpr auto replicateResolve = std::to_array<std::uint8_t>({
                0x0F, 0xB6, 0x07,
                0x48, 0x8B, 0x4C, 0x24, 0x60,
                0x3B, 0x81, 0x30, 0x1C, 0x00, 0x00,
                0x0F, 0x83, 0x92, 0x00, 0x00, 0x00,
                0x33, 0xDB,
                0x48, 0x89, 0x9C, 0x24, 0xA8, 0x00, 0x00, 0x00,
                0x48, 0x8B, 0x54, 0xC1, 0x30
            });
            constexpr auto readerFlagsWrite = std::to_array<std::uint8_t>({
                0x41, 0x0B, 0xCB,
                0x89, 0x4A, 0x44
            });
            constexpr auto bulkEntryIndexWrite = std::to_array<std::uint8_t>({
                0x8B, 0x44, 0x24, 0x50,
                0x88, 0x44, 0x24, 0x28
            });
            constexpr auto bulkIndexTruncation = std::to_array<std::uint8_t>({
                0x45, 0x0F, 0xB6, 0xC9
            });
            constexpr auto bulkLowerInsertCall116236 = std::to_array<std::uint8_t>({
                0xE8, 0x7D, 0x53, 0x00, 0x00
            });
            constexpr auto bulkLowerInsertCall116244 = std::to_array<std::uint8_t>({
                0xE8, 0x2D, 0x53, 0x00, 0x00
            });
            constexpr auto noTruncation = std::to_array<std::uint8_t>({
                0x90, 0x90, 0x90, 0x90
            });
            constexpr auto readerCloneMask = std::to_array<std::uint8_t>({
                0xFF, 0x23, 0x00, 0x00
            });
            constexpr auto extendedReaderCloneMask = std::to_array<std::uint8_t>({
                0xFF, 0x23, 0xFF, 0xFF
            });
            constexpr auto replicateInsert116236 = std::to_array<std::uint8_t>({
                0x4C, 0x8D, 0x4F, 0x10,
                0x4C, 0x8D, 0x45, 0xE7,
                0x48, 0x8D, 0x55, 0xD7,
                0xE8, 0x22, 0x18, 0x00, 0x00,
                0x44, 0x0F, 0xB6, 0xC8
            });
            constexpr auto replicateInsert116244 = std::to_array<std::uint8_t>({
                0x4C, 0x8D, 0x4F, 0x10,
                0x4C, 0x8D, 0x45, 0xE7,
                0x48, 0x8D, 0x55, 0xD7,
                0xE8, 0xF2, 0x17, 0x00, 0x00,
                0x44, 0x0F, 0xB6, 0xC8
            });
            const std::span<const std::uint8_t> bulkLowerInsertCall =
                a_manifest.is116244 ? bulkLowerInsertCall116244 : bulkLowerInsertCall116236;
            const std::span<const std::uint8_t> replicateInsert =
                a_manifest.is116244 ? replicateInsert116244 : replicateInsert116236;

            bool ok = true;
            ok &= StageDetour(a_transaction, "Archive2 name lookup", hooks.lookup,
                              lookupPrologue, reinterpret_cast<std::uintptr_t>(&GeneralLookupHook),
                              g_generalLookup);
            ok &= StageDetour(a_transaction, "Archive2 stream registration", hooks.addDataFile,
                              addDataFilePrologue,
                              reinterpret_cast<std::uintptr_t>(&GeneralAddDataFileHook),
                              g_generalAddDataFile);
            ok &= StageDetour(a_transaction, "Archive2 entry registration bound", hooks.addEntries,
                              addEntriesPrologue,
                              reinterpret_cast<std::uintptr_t>(&GeneralAddEntriesHook),
                              g_generalAddEntries);
            ok &= StageDetour(a_transaction, "Archive2 central entry insertion", hooks.insertEntry,
                              insertEntryPrologue,
                              reinterpret_cast<std::uintptr_t>(&GeneralInsertEntryHook),
                              g_generalInsertEntry);
            ok &= StageDetour(a_transaction, "Archive2 clear", hooks.clear,
                              clearPrologue, reinterpret_cast<std::uintptr_t>(&GeneralClearHook),
                              g_generalClear);
            ok &= StageDetour(a_transaction, "Archive2 non-deleting destructor", hooks.destructor,
                              dtorPrologue, reinterpret_cast<std::uintptr_t>(&GeneralDtorHook),
                              g_generalDtor);
            ok &= StageDetour(a_transaction, "Archive2 manager constructor", hooks.constructor,
                              ctorPrologue, reinterpret_cast<std::uintptr_t>(&GeneralCtorHook),
                              g_generalCtor);
            g_generalLowerInsert = reinterpret_cast<GeneralLowerInsert_t>(
                a_transaction.Address(hooks.lowerInsert));

            GeneralEntryIndexStub entryStub(a_transaction.Address(hooks.entryIndexContinue));
            ok &= a_transaction.AddJump("Archive2 16-bit entry producer", hooks.entryIndexWrite,
                                        entryIndexWrite, a_transaction.StageCode(entryStub));

            GeneralBulkEntryIndexStub bulkEntryStub(
                a_transaction.Address(hooks.bulkEntryIndexContinue),
                a_transaction.Address(hooks.bulkCapCleanup));
            ok &= a_transaction.AddJump("Archive2 bulk 16-bit entry producer",
                                        hooks.bulkEntryIndexWrite,
                                        bulkEntryIndexWrite,
                                        a_transaction.StageCode(bulkEntryStub));

            ok &= a_transaction.AddBytes("Archive2 bulk full registration index",
                                         hooks.bulkIndexTruncation,
                                         bulkIndexTruncation, noTruncation);

            GeneralBulkInsertStub bulkInsertStub(a_transaction.Address(hooks.bulkInsertContinue));
            ok &= a_transaction.AddJump("Archive2 bulk entry insertion", hooks.bulkInsert,
                                        bulkLowerInsertCall,
                                        a_transaction.StageCode(bulkInsertStub));

            GeneralReaderFlagsStub readerRecordStub(a_transaction.Address(hooks.readerFlagsContinue));
            ok &= a_transaction.AddJump("Archive2 ReaderStream full-index propagation",
                                        hooks.readerFlagsWrite,
                                        readerFlagsWrite, a_transaction.StageCode(readerRecordStub));

            ok &= a_transaction.AddBytes("Archive2 ReaderStream clone full index",
                                         hooks.readerCloneMask,
                                         readerCloneMask, extendedReaderCloneMask);

            GeneralAsyncReaderResolveStub asyncReaderStub(
                a_transaction.Address(hooks.asyncReaderContinue));
            ok &= a_transaction.AddJump("Archive2 async reader stream resolve",
                                        hooks.asyncReaderResolve,
                                        asyncReaderResolve, a_transaction.StageCode(asyncReaderStub));

            GeneralReaderResolveStub readerStub(a_transaction.Address(hooks.readerContinue));
            ok &= a_transaction.AddJump("Archive2 reader stream resolve", hooks.readerResolve,
                                        readerResolve, a_transaction.StageCode(readerStub));

            GeneralAsyncResolveStub asyncStub(a_transaction.Address(hooks.asyncContinue),
                                              a_transaction.Address(hooks.asyncFailure));
            ok &= a_transaction.AddJump("Archive2 async retrieve stream resolve",
                                        hooks.asyncResolve,
                                        asyncResolve, a_transaction.StageCode(asyncStub));

            GeneralReplicateResolveStub replicateStub(
                a_transaction.Address(hooks.replicateContinue));
            ok &= a_transaction.AddJump("Archive2 replicate stream resolve",
                                        hooks.replicateResolve,
                                        replicateResolve, a_transaction.StageCode(replicateStub));

            GeneralReplicateInsertStub replicateInsertStub(
                a_transaction.Address(hooks.replicateInsertContinue));
            ok &= a_transaction.AddJump("Archive2 replicated entry full index",
                                        hooks.replicateInsert,
                                        replicateInsert,
                                        a_transaction.StageCode(replicateInsertStub));
            return ok;
        }

        [[nodiscard]] bool StageTextureRegistryHooks(PatchTransaction& a_transaction,
                                                     const RuntimeHookManifest& a_manifest)
        {
            const auto& hooks = a_manifest.texture;
            constexpr auto ctorPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x18
            });
            constexpr auto dtorPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x08
            });
            constexpr auto clearPrologue = std::to_array<std::uint8_t>({
                0x48, 0x89, 0x5C, 0x24, 0x10
            });
            constexpr auto lookupResult = std::to_array<std::uint8_t>({
                0x45, 0x8B, 0xFD,
                0x44, 0x39, 0x6B, 0x3C,
                0x0F, 0x86, 0xB1, 0x01, 0x00, 0x00
            });
            constexpr auto entryIndexWrite = std::to_array<std::uint8_t>({
                0x44, 0x88, 0x60, 0x0C,
                0x48, 0x8B, 0x47, 0x08
            });
            constexpr auto acceptedEntryCommit = std::to_array<std::uint8_t>({
                0x84, 0xC0,
                0x75, 0x08,
                0x48, 0x8B, 0xD3,
                0xE8, 0x98, 0xEA, 0xFF, 0xFF
            });
            constexpr auto truncatedIndex = std::to_array<std::uint8_t>({
                0x41, 0x0F, 0xB6, 0xEC
            });
            constexpr auto fullIndex = std::to_array<std::uint8_t>({
                0x41, 0x8B, 0xEC, 0x90
            });
            constexpr auto newArchiveTables = std::to_array<std::uint8_t>({
                0x48, 0x8D, 0x45, 0x04,
                0x48, 0x8D, 0x04, 0x40,
                0x48, 0x8D, 0x14, 0x86,
                0x8B, 0x43, 0x28,
                0x89, 0x42, 0x08,
                0x8B, 0x4B, 0x24,
                0x48, 0xC1, 0xE1, 0x20,
                0x8B, 0x43, 0x20,
                0x48, 0x0B, 0xC8,
                0x89, 0x0A,
                0x48, 0xC1, 0xE9, 0x20,
                0x89, 0x4A, 0x04,
                0x44, 0x89, 0xBC, 0xAE, 0x30, 0x0C, 0x00, 0x00
            });
            constexpr auto replacementMetadata = std::to_array<std::uint8_t>({
                0x44, 0x89, 0xBC, 0xAE, 0x30, 0x0C, 0x00, 0x00
            });

            bool ok = true;
            ok &= StageDetour(a_transaction, "Texture ArchiveLayer constructor", hooks.constructor,
                              ctorPrologue, reinterpret_cast<std::uintptr_t>(&TextureCtorHook),
                              g_textureCtor);
            ok &= StageDetour(a_transaction, "Texture ArchiveLayer destructor body", hooks.destructor,
                              dtorPrologue, reinterpret_cast<std::uintptr_t>(&TextureDtorHook),
                              g_textureDtor);
            ok &= StageDetour(a_transaction, "Texture ArchiveLayer clear", hooks.clear,
                              clearPrologue, reinterpret_cast<std::uintptr_t>(&TextureClearHook),
                              g_textureClear);
            g_textureCopy = reinterpret_cast<TextureCopy_t>(a_transaction.Address(hooks.copyEntry));

            TextureArchiveLookupStub lookupStub(a_transaction.Address(hooks.lookupHasEntries),
                                                a_transaction.Address(hooks.lookupNoEntries),
                                                a_transaction.Address(hooks.cleanup));
            ok &= a_transaction.AddJump("Texture archive overflow lookup", hooks.lookup,
                                        lookupResult, a_transaction.StageCode(lookupStub));

            TextureEntryIndexStub entryStub(a_transaction.Address(hooks.entryIndexContinue));
            ok &= a_transaction.AddJump("Texture 16-bit entry producer", hooks.entryIndexWrite,
                                        entryIndexWrite, a_transaction.StageCode(entryStub));

            TextureAcceptedEntryStub acceptedEntryStub(
                a_transaction.Address(hooks.acceptedEntryContinue));
            ok &= a_transaction.AddJump("Texture accepted entry full index",
                                        hooks.acceptedEntryCommit,
                                        acceptedEntryCommit,
                                        a_transaction.StageCode(acceptedEntryStub));

            ok &= a_transaction.AddBytes("Texture full registration index",
                                         hooks.indexTruncation,
                                         truncatedIndex, fullIndex);

            TextureArchiveRegisterStub newArchiveStub(
                a_transaction.Address(hooks.archiveTablesNativeContinue),
                a_transaction.Address(hooks.cleanup));
            ok &= a_transaction.AddJump("Texture archive sidecar tables", hooks.archiveTables,
                                        newArchiveTables, a_transaction.StageCode(newArchiveStub));

            TextureMetadataUpdateStub metadataStub(a_transaction.Address(hooks.cleanup));
            ok &= a_transaction.AddJump("Texture replacement metadata sidecar",
                                        hooks.replacementMetadata,
                                        replacementMetadata, a_transaction.StageCode(metadataStub));
            return ok;
        }

        [[nodiscard]] bool StageTextureConsumerHooks(PatchTransaction& a_transaction,
                                                     const RuntimeHookManifest& a_manifest)
        {
            const auto& hooks = a_manifest.texture;
            constexpr auto streamIndex = std::to_array<std::uint8_t>({
                0xB8, 0x01, 0x00, 0x00, 0x00,
                0x0F, 0xB6, 0x72, 0x0C,
                0x48, 0x89, 0x4C, 0x24, 0x20,
                0x48, 0x89, 0x54, 0x24, 0x28
            });
            constexpr auto metadataRead = std::to_array<std::uint8_t>({
                0x4C, 0x8B, 0x03,
                0x48, 0x8B, 0x43, 0x08,
                0x0F, 0xB6, 0x48, 0x0C,
                0x49, 0x8B, 0x80, 0xB0, 0x00, 0x00, 0x00,
                0x8B, 0x8C, 0x88, 0x48, 0x10, 0x00, 0x00,
                0x89, 0x4C, 0x24, 0x64
            });

            TextureLoadStreamIndexStub streamStub(a_transaction.Address(hooks.loadStreamContinue));
            bool ok = a_transaction.AddJump("TextureLoad full stream index", hooks.loadStreamIndex,
                                            streamIndex, a_transaction.StageCode(streamStub));

            TextureLoadMetadataStub metadataStub(a_transaction.Address(hooks.loadMetadataContinue));
            ok &= a_transaction.AddJump("TextureLoad extended archive metadata", hooks.loadMetadata,
                                        metadataRead, a_transaction.StageCode(metadataStub));
            return ok;
        }
    }

    bool Install()
    {
        const auto runtime = REX::FModule::GetExecutingModule().GetFileVersion();
        const auto* manifest = SelectManifest(runtime);
        if (!manifest) {
            Logging::SafeCall([&] {
                logger::critical(
                    "Unsupported Starfield runtime {}; supported runtimes are 1.16.236.0 and 1.16.244.0",
                    runtime.string());
            });
            return false;
        }
        Logging::SafeCall([&] {
            logger::info("Selected exact BA2 hook manifest for Starfield {}", manifest->label);
        });

        PatchTransaction transaction;
        if (!StageGeneralHooks(transaction, *manifest)) {
            Logging::SafeCall([] {
                logger::critical("Could not stage the ordinary Archive2 hook family");
            });
            return false;
        }
        if (!StageTextureRegistryHooks(transaction, *manifest)) {
            Logging::SafeCall([] {
                logger::critical("Could not stage the texture archive-registry hook family");
            });
            return false;
        }
        if (!StageTextureConsumerHooks(transaction, *manifest)) {
            Logging::SafeCall([] {
                logger::critical("Could not stage the texture streaming-consumer hook family");
            });
            return false;
        }

        return transaction.Commit();
    }
}
