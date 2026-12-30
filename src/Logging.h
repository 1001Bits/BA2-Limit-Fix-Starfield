#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <utility>

namespace BA2Limit::Logging
{
    inline constexpr std::size_t kNoFileLogger = static_cast<std::size_t>(-1);

    // Installs a debugger-only logger first, then tries each file path in order.
    // Failure is deliberately non-fatal: kNoFileLogger means the debugger-only
    // logger (or spdlog's existing default logger) remains active.
    [[nodiscard]] std::size_t InitializeFileLogger(
        std::span<const std::filesystem::path> a_candidates) noexcept;

    // Keep argument evaluation as well as the logger call inside the catch.
    // This is used around startup/patching messages so observability can never
    // change whether the archive-limit hooks install or fail closed.
    template <class F>
    void SafeCall(F&& a_function) noexcept
    {
        try {
            std::forward<F>(a_function)();
        } catch (...) {
        }
    }

    void SafeFlush() noexcept;

    // Tries the normal SFSE log directory, then Desktop\BA2LimitSF.log.
    // No logging failure is allowed to escape into the plugin entry point.
    void Initialize() noexcept;
}
