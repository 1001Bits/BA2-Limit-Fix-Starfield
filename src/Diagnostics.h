#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace BA2Limit::Diagnostic
{
    inline constexpr std::uint32_t kFirstOverflowIndex = 0x100;
    inline constexpr std::uint32_t kInvalidArchiveIndex = 0xFFFF;
    inline constexpr std::uint32_t kNoArchiveIndex = 0xFFFFFFFF;

    enum class Event : std::uint8_t
    {
        kGeneralArchiveRegistration,
        kGeneralEntryCommit,
        kGeneralSyncResolve,
        kGeneralAsyncResolve,
        kGeneralAsyncReaderResolve,
        kGeneralReplicateResolve,
        kTextureArchiveRegistration,
        kTextureEntryCommit,
        kTextureStreamResolve,
        kTextureMetadataResolve,
        kCount
    };

    inline constexpr std::size_t kEventCount = static_cast<std::size_t>(Event::kCount);

    enum class Failure : std::uint8_t
    {
        kNone,
        kInvalidIndex,
        kMissingOwner,
        kMissingEntry,
        kMissingSlot,
        kMissingStream,
        kIndexMismatch,
        kRegistrationRejected,
        kAsyncStreamCreation,
        kCount
    };

    enum class Notification : std::uint8_t
    {
        kFirstHit,
        kFirstFailure,
        kCoverageComplete
    };

    using NotificationSink = void (*)(Notification, Event, std::uint32_t, Failure) noexcept;

    struct EventSnapshot
    {
        std::uint64_t hits{};
        std::uint64_t failures{};
        std::uint32_t firstIndex{ kNoArchiveIndex };
        std::uint32_t maximumIndex{ kNoArchiveIndex };
        std::uint32_t firstFailureIndex{ kNoArchiveIndex };
        std::uint32_t lastFailureIndex{ kNoArchiveIndex };
        Failure firstFailure{ Failure::kNone };
        Failure lastFailure{ Failure::kNone };

        [[nodiscard]] constexpr bool Covered() const noexcept { return hits != 0; }
    };

    struct Snapshot
    {
        bool enabled{};
        std::uint32_t coverageMask{};
        std::array<EventSnapshot, kEventCount> events{};
        std::uint64_t totalHits{};
        std::uint64_t totalFailures{};
        std::size_t coveredEvents{};

        [[nodiscard]] constexpr bool Complete() const noexcept
        {
            return coveredEvents == kEventCount;
        }

        [[nodiscard]] constexpr bool Passed() const noexcept
        {
            return Complete() && totalFailures == 0;
        }
    };

    // Allocation-free, lock-free-in-practice counters for hot hook paths.  A
    // sink is optional and receives only the first hit and first failure for
    // each event, keeping diagnostic logging bounded during streaming.
    class Recorder
    {
    public:
        Recorder() noexcept = default;
        Recorder(const Recorder&) = delete;
        Recorder& operator=(const Recorder&) = delete;

        void SetEnabled(bool a_enabled) noexcept;
        [[nodiscard]] bool IsEnabled() const noexcept;
        void SetNotificationSink(NotificationSink a_sink) noexcept;

        // Successful hits are opt-in and indices outside [256, 65534] are
        // ignored. Failures are always retained/notified so the normal plugin
        // log cannot silently hide a detected overflow fault.
        // Returns true only for the first recorded hit/failure for this event.
        [[nodiscard]] bool RecordHit(Event a_event, std::uint32_t a_archiveIndex) noexcept;
        [[nodiscard]] bool RecordFailure(Event a_event, std::uint32_t a_archiveIndex,
                                         Failure a_failure) noexcept;

        // Reset only clears observations; enabled state and the sink remain.
        void Reset() noexcept;
        [[nodiscard]] Snapshot Capture() const noexcept;

    private:
        struct EventCounters
        {
            std::atomic<std::uint64_t> hits{};
            std::atomic<std::uint64_t> failures{};
            std::atomic<std::uint32_t> firstIndex{ kNoArchiveIndex };
            std::atomic<std::uint32_t> maximumIndex{ kNoArchiveIndex };
            std::atomic<std::uint64_t> firstFailure{};
            std::atomic<std::uint64_t> lastFailure{};
        };

        std::atomic<bool> _enabled{};
        std::atomic<NotificationSink> _sink{};
        std::atomic<std::uint32_t> _coverageMask{};
        std::atomic<bool> _coverageCompleteNotified{};
        std::atomic<std::uint64_t> _totalFailures{};
        std::array<EventCounters, kEventCount> _events{};
    };

    [[nodiscard]] Recorder& GetRecorder() noexcept;
    [[nodiscard]] constexpr bool IsOverflowIndex(const std::uint32_t a_index) noexcept
    {
        return a_index >= kFirstOverflowIndex && a_index < kInvalidArchiveIndex;
    }
    [[nodiscard]] std::string_view EventName(Event a_event) noexcept;
    [[nodiscard]] std::string_view FailureName(Failure a_failure) noexcept;
    [[nodiscard]] std::string FormatSummary(const Snapshot& a_snapshot);
}
