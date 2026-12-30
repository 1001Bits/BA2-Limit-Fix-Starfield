#pragma once

#include <cstdint>
#include <string_view>

namespace BA2Limit::GeneralProbe
{
    inline constexpr std::uint32_t kEarlyTriggerArchiveIndex = 0x104;
    inline constexpr std::string_view kResourcePath = "ba2limitsf/f258.txt";
    inline constexpr std::string_view kExpectedPayload =
        "BA2LimitSF GNRL boundary filler 258\r\n";
    inline constexpr std::uint64_t kExpectedFnv1a64 = 0xEC19F81FEED3A667;
    inline constexpr std::string_view kExpectedSha256 =
        "9A7630AA6F251D91C8699CB39CB5B1B9753B56027C0BC67A69FE840A777D64ED";

    [[nodiscard]] constexpr std::uint64_t Fnv1a64(const std::string_view a_bytes) noexcept
    {
        auto result = std::uint64_t{ 0xCBF29CE484222325 };
        for (const auto value : a_bytes) {
            result ^= static_cast<std::uint8_t>(value);
            result *= std::uint64_t{ 0x100000001B3 };
        }
        return result;
    }

    [[nodiscard]] constexpr bool MatchesExpectedPayload(
        const std::string_view a_bytes) noexcept
    {
        return a_bytes == kExpectedPayload && Fnv1a64(a_bytes) == kExpectedFnv1a64;
    }

    static_assert(kExpectedPayload.size() == 37);
    static_assert(Fnv1a64(kExpectedPayload) == kExpectedFnv1a64);

    [[nodiscard]] constexpr bool ShouldTriggerEarly(
        const std::uint32_t a_archiveIndex) noexcept
    {
        return a_archiveIndex >= kEarlyTriggerArchiveIndex && a_archiveIndex < 0xFFFF;
    }

    // Test-only synchronous engine read. The implementation remains inert unless
    // both Diagnostics.Enabled and ProbeGeneral are set.
    void Arm(bool a_enabled) noexcept;
    void NotifyGeneralArchiveRegistered(std::uint32_t a_archiveIndex) noexcept;
    void Run() noexcept;
}
