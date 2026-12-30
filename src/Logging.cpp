#include "Logging.h"

#include "REX/W32/OLE32.h"
#include "REX/W32/SHELL32.h"
#include "SFSE/Logger.h"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/msvc_sink.h>
#include <spdlog/spdlog.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace BA2Limit::Logging
{
    namespace
    {
        constexpr std::string_view kLoggerName = "BA2LimitSF";
        constexpr std::string_view kLogPattern = "[%Y-%m-%d %T.%e] [%l] %v";
        constexpr REX::W32::GUID kDesktopFolder{
            0xB4BFCC3Au,
            0xDB2Cu,
            0x424Cu,
            { 0xB0u, 0x29u, 0x7Fu, 0xE9u, 0x9Au, 0x87u, 0xC6u, 0x41u }
        };

        void ConfigureAndInstall(std::shared_ptr<spdlog::logger> a_logger)
        {
            a_logger->set_level(spdlog::level::info);
            a_logger->flush_on(spdlog::level::info);
            a_logger->set_pattern(std::string(kLogPattern));
            spdlog::set_default_logger(std::move(a_logger));
        }

        [[nodiscard]] spdlog::sink_ptr InstallDebuggerFallback() noexcept
        {
            try {
                auto sink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
                ConfigureAndInstall(std::make_shared<spdlog::logger>(
                    std::string(kLoggerName), sink));
                return sink;
            } catch (...) {
                // spdlog supplies a default logger. If even the debugger sink
                // cannot be allocated, retain that logger and continue startup.
                return {};
            }
        }

        [[nodiscard]] std::optional<std::filesystem::path> DesktopDirectory() noexcept
        {
            try {
                wchar_t* buffer{};
                const auto result = REX::W32::SHGetKnownFolderPath(
                    kDesktopFolder, REX::W32::KF_FLAG_DEFAULT, nullptr,
                    std::addressof(buffer));
                const std::unique_ptr<wchar_t[], decltype(&REX::W32::CoTaskMemFree)>
                    knownPath(buffer, REX::W32::CoTaskMemFree);
                if (!knownPath || result != 0) {
                    return std::nullopt;
                }
                return std::filesystem::path(knownPath.get());
            } catch (...) {
                return std::nullopt;
            }
        }

        void BestEffortWarning(const std::string_view a_message) noexcept
        {
            try {
                if (const auto log = spdlog::default_logger()) {
                    log->warn(a_message);
                }
            } catch (...) {
            }
        }
    }

    std::size_t InitializeFileLogger(
        const std::span<const std::filesystem::path> a_candidates) noexcept
    {
        const auto debuggerSink = InstallDebuggerFallback();

        for (std::size_t index = 0; index < a_candidates.size(); ++index) {
            try {
                const auto& path = a_candidates[index];
                if (path.empty()) {
                    continue;
                }

                const auto parent = path.parent_path();
                if (!parent.empty()) {
                    std::error_code error;
                    std::filesystem::create_directories(parent, error);
                    if (error) {
                        continue;
                    }
                }

                auto fileSink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
                    path.string(), true);
                if (debuggerSink) {
                    const std::array<spdlog::sink_ptr, 2> sinks{ debuggerSink, fileSink };
                    ConfigureAndInstall(std::make_shared<spdlog::logger>(
                        std::string(kLoggerName), sinks.begin(), sinks.end()));
                } else {
                    ConfigureAndInstall(std::make_shared<spdlog::logger>(
                        std::string(kLoggerName), fileSink));
                }
                return index;
            } catch (...) {
                // Try the next path. File creation/opening is observability only
                // and must never prevent the archive-limit hooks from loading.
            }
        }

        return kNoFileLogger;
    }

    void SafeFlush() noexcept
    {
        try {
            if (const auto log = spdlog::default_logger()) {
                log->flush();
            }
        } catch (...) {
        }
    }

    void Initialize() noexcept
    {
        try {
            std::array<std::filesystem::path, 2> candidates{};
            try {
                if (auto directory = SFSE::log::log_directory()) {
                    candidates[0] = *directory / "BA2LimitSF.log";
                }
            } catch (...) {
            }
            if (auto desktop = DesktopDirectory()) {
                candidates[1] = *desktop / "BA2LimitSF.log";
            }

            const auto selected = InitializeFileLogger(candidates);
            if (selected == 1) {
                BestEffortWarning(
                    "The normal SFSE log path was unavailable; logging to Desktop\\BA2LimitSF.log");
            } else if (selected == kNoFileLogger) {
                BestEffortWarning(
                    "No writable BA2LimitSF log path was available; continuing without a file log");
            }
        } catch (...) {
            // This is the outer fail-safe. Core initialization must continue even
            // if path construction, allocation, or logger setup unexpectedly fails.
        }
    }
}
