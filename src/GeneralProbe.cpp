#include "PCH.h"

#include "GeneralProbe.h"

#include "Diagnostics.h"

#include "REX/FModule.h"

#include <chrono>
#include <thread>

namespace BA2Limit::GeneralProbe
{
    namespace
    {
        std::atomic_bool g_armed{};
        std::atomic_bool g_earlyWorkerScheduled{};

        struct ResourceBinaryStream
        {
            std::uintptr_t vtable;       // 00
            std::uint64_t absolutePos;   // 08
            void* stream;               // 10 - intrusive BSResource::Stream pointer
            void* buffer;               // 18
            std::uint64_t streamPos;     // 20
            std::uint32_t lastError;     // 28 - BSResource::ErrorCode
            bool ownsScratchBuffer;      // 2C
            std::array<std::uint8_t, 3> padding;
        };

        static_assert(sizeof(ResourceBinaryStream) == 0x30);
        static_assert(offsetof(ResourceBinaryStream, stream) == 0x10);
        static_assert(offsetof(ResourceBinaryStream, buffer) == 0x18);
        static_assert(offsetof(ResourceBinaryStream, streamPos) == 0x20);
        static_assert(offsetof(ResourceBinaryStream, lastError) == 0x28);

        using Construct_t = ResourceBinaryStream* (*)(ResourceBinaryStream*, const char*);
        using Destroy_t = void (*)(ResourceBinaryStream*);
        using Read_t = std::uint64_t (*)(ResourceBinaryStream*, void*, std::uint64_t);

        using GuardBytes = std::array<std::uint8_t, 32>;
        using VtableSlots = std::array<std::uint32_t, 7>;

        struct RuntimeFunctions
        {
            std::uint32_t constructRva;
            std::uint32_t destroyRva;
            std::uint32_t readRva;
            std::uint32_t vtableRva;
            GuardBytes constructBytes;
            GuardBytes destroyBytes;
            GuardBytes readBytes;
            VtableSlots vtableSlots;
        };

        constexpr GuardBytes kConstructBytes{
            0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74,
            0x24, 0x18, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x57,
            0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xC2, 0x48,
            0x8B, 0xD9, 0x33, 0xF6, 0x48, 0x89, 0x71, 0x08
        };

        constexpr GuardBytes kReadBytes{
            0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x33, 0xC0,
            0x48, 0x8B, 0xD9, 0x48, 0x8B, 0x49, 0x18, 0x48,
            0x89, 0x44, 0x24, 0x40, 0x48, 0x85, 0xC9, 0x74,
            0x2A, 0x48, 0x8D, 0x44, 0x24, 0x40, 0x4D, 0x8B
        };

        constexpr RuntimeFunctions kFunctions116236{
            .constructRva = 0x2BD2E10,
            .destroyRva = 0x2BD3100,
            .readRva = 0x2BD32A0,
            .vtableRva = 0x4EF3900,
            .constructBytes = kConstructBytes,
            .destroyBytes = {
                0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83,
                0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8D, 0x05,
                0xEC, 0x07, 0x32, 0x02, 0x48, 0x89, 0x01, 0x48,
                0x8B, 0x41, 0x18, 0x48, 0x85, 0xC0, 0x0F, 0x84
            },
            .readBytes = kReadBytes,
            .vtableSlots = {
                0x2BD2EC0, 0x1BC2370, 0x2BD3250, 0x0A7F5E0,
                0x2BD33A0, 0x2BD32A0, 0x2BD3320
            }
        };

        constexpr RuntimeFunctions kFunctions116244{
            .constructRva = 0x2BCEAE0,
            .destroyRva = 0x2BCEDD0,
            .readRva = 0x2BCEF70,
            .vtableRva = 0x4EEF860,
            .constructBytes = kConstructBytes,
            .destroyBytes = {
                0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83,
                0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8D, 0x05,
                0x7C, 0x0A, 0x32, 0x02, 0x48, 0x89, 0x01, 0x48,
                0x8B, 0x41, 0x18, 0x48, 0x85, 0xC0, 0x0F, 0x84
            },
            .readBytes = kReadBytes,
            .vtableSlots = {
                0x2BCEB90, 0x1BBF850, 0x2BCEF20, 0x0A7F140,
                0x2BCF070, 0x2BCEF70, 0x2BCEFF0
            }
        };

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

        [[nodiscard]] bool MatchesBytes(const std::uintptr_t a_base,
                                        const std::uint32_t a_rva,
                                        const GuardBytes& a_expected,
                                        const std::string_view a_name) noexcept
        {
            if (std::memcmp(reinterpret_cast<const void*>(a_base + a_rva),
                            a_expected.data(), a_expected.size()) == 0) {
                return true;
            }
            logger::error("[diag] GNRL probe refused: {} byte guard mismatch at RVA 0x{:X}",
                          a_name, a_rva);
            return false;
        }

        [[nodiscard]] bool ValidateEngineFunctions(const std::uintptr_t a_base,
                                                   const RuntimeFunctions& a_functions) noexcept
        {
            // Validate every target, including the non-deleting destructor body,
            // before constructing an engine object. A partially matching runtime
            // must never reach an indirect call.
            bool valid = MatchesBytes(a_base, a_functions.constructRva,
                                      a_functions.constructBytes, "constructor");
            valid &= MatchesBytes(a_base, a_functions.destroyRva,
                                  a_functions.destroyBytes, "destructor body");
            valid &= MatchesBytes(a_base, a_functions.readRva,
                                  a_functions.readBytes, "DoRead");

            const auto* slots = reinterpret_cast<const std::uintptr_t*>(
                a_base + a_functions.vtableRva);
            for (std::size_t index = 0; index < a_functions.vtableSlots.size(); ++index) {
                if (slots[index] != a_base + a_functions.vtableSlots[index]) {
                    logger::error(
                        "[diag] GNRL probe refused: stream vtable slot {} mismatch at RVA 0x{:X}",
                        index, a_functions.vtableRva + index * sizeof(std::uintptr_t));
                    valid = false;
                }
            }
            return valid;
        }

        class StreamGuard
        {
        public:
            StreamGuard(ResourceBinaryStream& a_stream, const Destroy_t a_destroy) noexcept :
                _stream(std::addressof(a_stream)), _destroy(a_destroy)
            {}

            ~StreamGuard()
            {
                _destroy(_stream);
            }

            StreamGuard(const StreamGuard&) = delete;
            StreamGuard& operator=(const StreamGuard&) = delete;

        private:
            ResourceBinaryStream* _stream;
            Destroy_t _destroy;
        };
    }

    void Arm(const bool a_enabled) noexcept
    {
        g_earlyWorkerScheduled.store(false, std::memory_order_release);
        g_armed.store(a_enabled, std::memory_order_release);
    }

    void NotifyGeneralArchiveRegistered(const std::uint32_t a_archiveIndex) noexcept
    {
        if (!ShouldTriggerEarly(a_archiveIndex) ||
            !g_armed.load(std::memory_order_acquire) ||
            g_earlyWorkerScheduled.exchange(true, std::memory_order_acq_rel)) {
            return;
        }

        try {
            // AddDataFile runs under archive-registration state. Avoid resource
            // lookup on that stack; let the caller release its locks first.
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                Run();
            }).detach();
            logger::info("[diag] GNRL probe scheduled after archive index {} registration",
                         a_archiveIndex);
        } catch (const std::exception& error) {
            g_earlyWorkerScheduled.store(false, std::memory_order_release);
            logger::error("[diag] GNRL probe worker could not start: {}", error.what());
        } catch (...) {
            g_earlyWorkerScheduled.store(false, std::memory_order_release);
            logger::error("[diag] GNRL probe worker could not start");
        }
    }

    void Run() noexcept
    {
        if (!Diagnostic::GetRecorder().IsEnabled() ||
            !g_armed.exchange(false, std::memory_order_acq_rel)) {
            return;
        }

        try {
            const auto module = REX::FModule::GetExecutingModule();
            const auto runtime = module.GetFileVersion();
            const auto* functions = SelectFunctions(runtime);
            if (!functions) {
                logger::error("[diag] GNRL probe refused: unsupported Starfield {}",
                              runtime.string());
                return;
            }

            const auto base = module.GetBaseAddress();
            if (!base || !ValidateEngineFunctions(base, *functions)) {
                return;
            }

            const auto construct = reinterpret_cast<Construct_t>(
                base + functions->constructRva);
            const auto destroy = reinterpret_cast<Destroy_t>(
                base + functions->destroyRva);
            const auto read = reinterpret_cast<Read_t>(base + functions->readRva);

            ResourceBinaryStream stream{};
            const auto* result = construct(std::addressof(stream), kResourcePath.data());
            StreamGuard guard(stream, destroy);

            if (result != std::addressof(stream) ||
                stream.vtable != base + functions->vtableRva) {
                logger::error("[diag] GNRL probe FAILED: constructor result/vtable mismatch");
                return;
            }
            // DoRead's no-buffer path dereferences spStream unconditionally. A
            // missing resource is therefore a logged failure, never a read call.
            if (!stream.stream) {
                logger::error("[diag] GNRL probe FAILED: '{}' was not resolved",
                              kResourcePath);
                return;
            }
            if (stream.lastError != 0) {
                logger::error("[diag] GNRL probe FAILED: '{}' opened with BSResource error {}",
                              kResourcePath, stream.lastError);
                return;
            }

            std::array<char, 64> bytes{};
            const auto bytesRead = read(std::addressof(stream), bytes.data(), bytes.size());
            const auto safeLength = static_cast<std::size_t>((std::min)(
                bytesRead, static_cast<std::uint64_t>(bytes.size())));
            const std::string_view actual(bytes.data(), safeLength);
            const auto actualFnv = Fnv1a64(actual);

            if (bytesRead != kExpectedPayload.size() || !MatchesExpectedPayload(actual) ||
                stream.lastError != 0) {
                logger::error(
                    "[diag] GNRL probe FAILED: '{}' read {} bytes, FNV-1a64=0x{:016X}, error={} "
                    "(expected {} bytes, FNV-1a64=0x{:016X}, SHA-256={})",
                    kResourcePath, bytesRead, actualFnv, stream.lastError,
                    kExpectedPayload.size(), kExpectedFnv1a64, kExpectedSha256);
                return;
            }

            logger::info(
                "[diag] GNRL probe PASS: '{}' read exact {}-byte overflow payload "
                "(FNV-1a64=0x{:016X}, SHA-256={})",
                kResourcePath, bytesRead, actualFnv, kExpectedSha256);
        } catch (const std::exception& error) {
            logger::error("[diag] GNRL probe FAILED with exception: {}", error.what());
        } catch (...) {
            logger::error("[diag] GNRL probe FAILED with an unknown exception");
        }
    }
}
