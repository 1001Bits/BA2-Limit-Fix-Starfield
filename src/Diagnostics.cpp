#include "Diagnostics.h"

#include <algorithm>
#include <bit>
#include <sstream>

namespace BA2Limit::Diagnostic
{
    namespace
    {
        constexpr auto kEventNames = std::to_array<std::string_view>({
            "GNRL archive registration",
            "GNRL accepted entry",
            "GNRL synchronous resolve",
            "GNRL asynchronous resolve",
            "GNRL async-reader resolve",
            "GNRL replication resolve",
            "DX10 archive registration",
            "DX10 accepted entry",
            "DX10 stream selection",
            "DX10 metadata resolve"
        });

        constexpr auto kFailureNames = std::to_array<std::string_view>({
            "none",
            "invalid archive index",
            "missing owner",
            "missing entry",
            "missing sidecar slot",
            "missing stream",
            "full index mismatch",
            "registration rejected",
            "async stream creation failed"
        });

        static_assert(kEventNames.size() == kEventCount);
        static_assert(kFailureNames.size() == static_cast<std::size_t>(Failure::kCount));

        [[nodiscard]] constexpr std::size_t ToIndex(const Event a_event) noexcept
        {
            return static_cast<std::size_t>(a_event);
        }

        [[nodiscard]] constexpr bool IsEvent(const Event a_event) noexcept
        {
            return ToIndex(a_event) < kEventCount;
        }

        [[nodiscard]] constexpr std::uint64_t PackFailure(const std::uint32_t a_index,
                                                          const Failure a_failure) noexcept
        {
            return (static_cast<std::uint64_t>(a_index) << 32) |
                   static_cast<std::uint8_t>(a_failure);
        }

        void UnpackFailure(const std::uint64_t a_packed, std::uint32_t& a_index,
                           Failure& a_failure) noexcept
        {
            if (a_packed == 0) {
                a_index = kNoArchiveIndex;
                a_failure = Failure::kNone;
                return;
            }
            a_index = static_cast<std::uint32_t>(a_packed >> 32);
            a_failure = static_cast<Failure>(a_packed & 0xFF);
        }
    }

    void Recorder::SetEnabled(const bool a_enabled) noexcept
    {
        _enabled.store(a_enabled, std::memory_order_release);
    }

    bool Recorder::IsEnabled() const noexcept
    {
        return _enabled.load(std::memory_order_acquire);
    }

    void Recorder::SetNotificationSink(const NotificationSink a_sink) noexcept
    {
        _sink.store(a_sink, std::memory_order_release);
    }

    bool Recorder::RecordHit(const Event a_event, const std::uint32_t a_archiveIndex) noexcept
    {
        if (!IsEnabled() || !IsEvent(a_event) || !IsOverflowIndex(a_archiveIndex)) {
            return false;
        }

        auto& counters = _events[ToIndex(a_event)];
        auto expected = kNoArchiveIndex;
        const auto first = counters.firstIndex.compare_exchange_strong(
            expected, a_archiveIndex, std::memory_order_acq_rel, std::memory_order_relaxed);

        auto maximum = counters.maximumIndex.load(std::memory_order_relaxed);
        while ((maximum == kNoArchiveIndex || maximum < a_archiveIndex) &&
               !counters.maximumIndex.compare_exchange_weak(
                   maximum, a_archiveIndex, std::memory_order_relaxed,
                   std::memory_order_relaxed)) {
        }
        counters.hits.fetch_add(1, std::memory_order_relaxed);

        if (first) {
            constexpr auto completeMask =
                (std::uint32_t{ 1 } << kEventCount) - std::uint32_t{ 1 };
            const auto mask = _coverageMask.fetch_or(
                std::uint32_t{ 1 } << ToIndex(a_event),
                std::memory_order_seq_cst) |
                (std::uint32_t{ 1 } << ToIndex(a_event));
            if (const auto sink = _sink.load(std::memory_order_acquire)) {
                sink(Notification::kFirstHit, a_event, a_archiveIndex, Failure::kNone);
            }
            if (mask == completeMask &&
                !_coverageCompleteNotified.exchange(true, std::memory_order_acq_rel)) {
                if (const auto sink = _sink.load(std::memory_order_acquire)) {
                    sink(Notification::kCoverageComplete, a_event, a_archiveIndex,
                         Failure::kNone);
                }
            }
        }
        return first;
    }

    bool Recorder::RecordFailure(const Event a_event, const std::uint32_t a_archiveIndex,
                                 Failure a_failure) noexcept
    {
        if (!IsEvent(a_event)) {
            return false;
        }
        if (a_failure <= Failure::kNone || a_failure >= Failure::kCount) {
            a_failure = Failure::kRegistrationRejected;
        }

        auto& counters = _events[ToIndex(a_event)];
        const auto packed = PackFailure(a_archiveIndex, a_failure);
        auto expected = std::uint64_t{};
        const auto first = counters.firstFailure.compare_exchange_strong(
            expected, packed, std::memory_order_acq_rel, std::memory_order_relaxed);
        counters.lastFailure.store(packed, std::memory_order_release);
        counters.failures.fetch_add(1, std::memory_order_relaxed);
        // This process-wide sticky count and coverage completion use the same
        // sequentially-consistent order. A completion snapshot must therefore
        // see every failure ordered before it; a later failure emits the
        // separate FAILED-AFTER-PASS notification.
        _totalFailures.fetch_add(1, std::memory_order_seq_cst);

        if (first) {
            if (const auto sink = _sink.load(std::memory_order_acquire)) {
                sink(Notification::kFirstFailure, a_event, a_archiveIndex, a_failure);
            }
        }
        return first;
    }

    void Recorder::Reset() noexcept
    {
        _coverageMask.store(0, std::memory_order_release);
        _coverageCompleteNotified.store(false, std::memory_order_release);
        _totalFailures.store(0, std::memory_order_seq_cst);
        for (auto& counters : _events) {
            counters.hits.store(0, std::memory_order_relaxed);
            counters.failures.store(0, std::memory_order_relaxed);
            counters.firstIndex.store(kNoArchiveIndex, std::memory_order_relaxed);
            counters.maximumIndex.store(kNoArchiveIndex, std::memory_order_relaxed);
            counters.firstFailure.store(0, std::memory_order_relaxed);
            counters.lastFailure.store(0, std::memory_order_relaxed);
        }
    }

    Snapshot Recorder::Capture() const noexcept
    {
        Snapshot result{};
        result.enabled = IsEnabled();
        result.coverageMask = _coverageMask.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < _events.size(); ++i) {
            const auto& counters = _events[i];
            auto& event = result.events[i];
            event.hits = counters.hits.load(std::memory_order_relaxed);
            event.failures = counters.failures.load(std::memory_order_relaxed);
            event.firstIndex = counters.firstIndex.load(std::memory_order_relaxed);
            event.maximumIndex = counters.maximumIndex.load(std::memory_order_relaxed);
            UnpackFailure(counters.firstFailure.load(std::memory_order_acquire),
                          event.firstFailureIndex, event.firstFailure);
            UnpackFailure(counters.lastFailure.load(std::memory_order_acquire),
                          event.lastFailureIndex, event.lastFailure);
            result.totalHits += event.hits;
        }
        result.totalFailures = _totalFailures.load(std::memory_order_seq_cst);
        result.coveredEvents = std::popcount(result.coverageMask);
        return result;
    }

    Recorder& GetRecorder() noexcept
    {
        static Recorder recorder;
        return recorder;
    }

    std::string_view EventName(const Event a_event) noexcept
    {
        return IsEvent(a_event) ? kEventNames[ToIndex(a_event)] : "invalid event";
    }

    std::string_view FailureName(const Failure a_failure) noexcept
    {
        const auto index = static_cast<std::size_t>(a_failure);
        return index < kFailureNames.size() ? kFailureNames[index] : "unknown failure";
    }

    std::string FormatSummary(const Snapshot& a_snapshot)
    {
        std::ostringstream output;
        output << "BA2 overflow diagnostics: "
               << (a_snapshot.Passed() ? "PASS" :
                   (a_snapshot.Complete() ? "FAILED" : "INCOMPLETE")) << " ("
               << a_snapshot.coveredEvents << '/' << kEventCount << " paths, hits="
               << a_snapshot.totalHits << ", failures=" << a_snapshot.totalFailures << ')';

        for (std::size_t i = 0; i < a_snapshot.events.size(); ++i) {
            const auto& event = a_snapshot.events[i];
            output << "\n  " << EventName(static_cast<Event>(i)) << ": ";
            if (!event.Covered()) {
                output << "UNSEEN";
            } else {
                output << "hits=" << event.hits << ", first=" << event.firstIndex
                       << ", max=" << event.maximumIndex;
            }
            if (event.failures != 0) {
                output << ", failures=" << event.failures << ", first_failure="
                       << FailureName(event.firstFailure) << '@' << event.firstFailureIndex
                       << ", last_failure=" << FailureName(event.lastFailure) << '@'
                       << event.lastFailureIndex;
            }
        }
        return output.str();
    }
}
