#include "Diagnostics.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace BA2Limit::Diagnostic;

#define REQUIRE(expression)                  \
    do {                                     \
        if (!(expression)) {                 \
            return EXIT_FAILURE;             \
        }                                    \
    } while (false)

namespace
{
    std::array<std::atomic<std::uint32_t>, kEventCount> g_firstHits{};
    std::array<std::atomic<std::uint32_t>, kEventCount> g_firstFailures{};
    std::atomic<std::uint32_t> g_completions{};

    void CountNotification(const Notification a_kind, const Event a_event,
                           std::uint32_t, Failure) noexcept
    {
        const auto index = static_cast<std::size_t>(a_event);
        if (index >= kEventCount) {
            return;
        }
        if (a_kind == Notification::kCoverageComplete) {
            g_completions.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto& counters = a_kind == Notification::kFirstHit ? g_firstHits : g_firstFailures;
        counters[index].fetch_add(1, std::memory_order_relaxed);
    }

    void ResetNotifications()
    {
        g_completions.store(0, std::memory_order_relaxed);
        for (auto& value : g_firstHits) {
            value.store(0, std::memory_order_relaxed);
        }
        for (auto& value : g_firstFailures) {
            value.store(0, std::memory_order_relaxed);
        }
    }
}

int main()
{
    static_assert(kEventCount == 10);
    static_assert(!IsOverflowIndex(255));
    static_assert(IsOverflowIndex(256));
    static_assert(IsOverflowIndex(65534));
    static_assert(!IsOverflowIndex(65535));

    Recorder recorder;
    recorder.SetNotificationSink(&CountNotification);

    // Successful-path coverage is opt-in, but detected failures must remain
    // visible in the normal plugin log even without an INI.
    REQUIRE(!recorder.RecordHit(Event::kGeneralArchiveRegistration, 256));
    REQUIRE(recorder.RecordFailure(Event::kGeneralArchiveRegistration, 256,
                                   Failure::kMissingStream));
    REQUIRE(recorder.Capture().totalHits == 0);
    REQUIRE(recorder.Capture().totalFailures == 1);
    REQUIRE(g_firstFailures[static_cast<std::size_t>(
        Event::kGeneralArchiveRegistration)] == 1);

    recorder.Reset();
    recorder.SetEnabled(true);
    ResetNotifications();

    // Native and reserved indices cannot falsely satisfy overflow coverage.
    REQUIRE(!recorder.RecordHit(Event::kGeneralArchiveRegistration, 255));
    REQUIRE(!recorder.RecordHit(Event::kGeneralArchiveRegistration, 65535));
    REQUIRE(recorder.RecordHit(Event::kGeneralArchiveRegistration, 256));
    REQUIRE(!recorder.RecordHit(Event::kGeneralArchiveRegistration, 300));
    REQUIRE(!recorder.RecordHit(Event::kGeneralArchiveRegistration, 65534));

    auto snapshot = recorder.Capture();
    const auto registration = snapshot.events[
        static_cast<std::size_t>(Event::kGeneralArchiveRegistration)];
    REQUIRE(registration.hits == 3);
    REQUIRE(registration.firstIndex == 256);
    REQUIRE(registration.maximumIndex == 65534);
    REQUIRE(g_firstHits[static_cast<std::size_t>(Event::kGeneralArchiveRegistration)] == 1);

    // Failures retain exact first and last details but notify only once.
    REQUIRE(recorder.RecordFailure(Event::kGeneralArchiveRegistration, 65535,
                                   Failure::kInvalidIndex));
    REQUIRE(!recorder.RecordFailure(Event::kGeneralArchiveRegistration, 300,
                                    Failure::kMissingStream));
    snapshot = recorder.Capture();
    const auto failedRegistration = snapshot.events[
        static_cast<std::size_t>(Event::kGeneralArchiveRegistration)];
    REQUIRE(failedRegistration.failures == 2);
    REQUIRE(failedRegistration.firstFailureIndex == 65535);
    REQUIRE(failedRegistration.firstFailure == Failure::kInvalidIndex);
    REQUIRE(failedRegistration.lastFailureIndex == 300);
    REQUIRE(failedRegistration.lastFailure == Failure::kMissingStream);
    REQUIRE(g_firstFailures[static_cast<std::size_t>(Event::kGeneralArchiveRegistration)] == 1);

    // Reset preserves configuration and permits a new first-hit notification.
    recorder.Reset();
    REQUIRE(recorder.IsEnabled());
    REQUIRE(recorder.Capture().totalHits == 0);
    REQUIRE(recorder.RecordHit(Event::kGeneralArchiveRegistration, 257));
    REQUIRE(g_firstHits[static_cast<std::size_t>(Event::kGeneralArchiveRegistration)] == 2);

    // Exercise all ten required live paths and summary completeness.
    recorder.Reset();
    for (std::size_t i = 0; i < kEventCount; ++i) {
        REQUIRE(recorder.RecordHit(static_cast<Event>(i),
                                   static_cast<std::uint32_t>(256 + i)));
    }
    snapshot = recorder.Capture();
    REQUIRE(snapshot.coveredEvents == kEventCount);
    REQUIRE(snapshot.Complete());
    REQUIRE(snapshot.Passed());
    REQUIRE(snapshot.totalHits == kEventCount);
    REQUIRE(g_completions == 1);
    REQUIRE(!recorder.RecordHit(Event::kTextureMetadataResolve, 400));
    REQUIRE(g_completions == 1);
    const auto completeSummary = FormatSummary(snapshot);
    REQUIRE(completeSummary.find("PASS") != std::string::npos);
    REQUIRE(completeSummary.find("10/10") != std::string::npos);
    REQUIRE(completeSummary.find("DX10 metadata resolve") != std::string::npos);

    // Concurrent streaming updates neither lose counts nor duplicate first-hit
    // notifications.  The callback itself uses only atomics as hook logging
    // adapters are required to be noexcept.
    recorder.Reset();
    ResetNotifications();
    constexpr std::size_t kThreadCount = 16;
    constexpr std::size_t kHitsPerThread = 5000;
    std::vector<std::thread> workers;
    for (std::size_t thread = 0; thread < kThreadCount; ++thread) {
        workers.emplace_back([&recorder, thread] {
            for (std::size_t hit = 0; hit < kHitsPerThread; ++hit) {
                const auto index = static_cast<std::uint32_t>(256 + (thread + hit) % 100);
                (void)recorder.RecordHit(Event::kTextureStreamResolve, index);
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    snapshot = recorder.Capture();
    const auto textureStream = snapshot.events[
        static_cast<std::size_t>(Event::kTextureStreamResolve)];
    REQUIRE(textureStream.hits == kThreadCount * kHitsPerThread);
    REQUIRE(textureStream.maximumIndex == 355);
    REQUIRE(g_firstHits[static_cast<std::size_t>(Event::kTextureStreamResolve)] == 1);

    recorder.SetEnabled(false);
    REQUIRE(!recorder.RecordHit(Event::kTextureStreamResolve, 400));
    REQUIRE(recorder.Capture().events[
        static_cast<std::size_t>(Event::kTextureStreamResolve)].hits ==
            kThreadCount * kHitsPerThread);

    return EXIT_SUCCESS;
}
