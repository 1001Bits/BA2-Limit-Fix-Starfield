#include "Logging.h"

#include <spdlog/sinks/sink.h>
#include <spdlog/spdlog.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace
{
    class ThrowingSink final : public spdlog::sinks::sink
    {
    public:
        void log(const spdlog::details::log_msg&) override
        {
            throw 1;
        }

        void flush() override
        {
            throw 2;
        }

        void set_pattern(const std::string&) override {}

        void set_formatter(std::unique_ptr<spdlog::formatter>) override {}
    };
}

int main()
{
    namespace fs = std::filesystem;
    using BA2Limit::Logging::InitializeFileLogger;
    using BA2Limit::Logging::kNoFileLogger;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() /
        ("BA2LimitSF-logging-test-" + std::to_string(unique));
    fs::create_directories(root);

    const auto primary = root / "SFSE" / "Logs" / "BA2LimitSF.log";
    const auto unusedFallback = root / "UnusedDesktop" / "BA2LimitSF.log";
    const std::array primaryCandidates{ primary, unusedFallback };
    bool passed = true;
    const auto require = [&](const bool a_condition, const char* a_message) {
        if (!a_condition) {
            std::fprintf(stderr, "LoggingTests: %s\n", a_message);
            passed = false;
        }
    };

    const auto primarySelected = InitializeFileLogger(primaryCandidates);
    require(primarySelected == 0, "the normal SFSE path was not selected");
    spdlog::info("primary log test");
    BA2Limit::Logging::SafeFlush();
    require(fs::is_regular_file(primary), "the normal log file was not created");
    require(!fs::exists(unusedFallback), "fallback was used despite a valid primary path");

    const auto blocker = root / "not-a-directory";
    {
        std::ofstream file(blocker);
        file << "block directory creation";
    }

    const auto fallback = root / "Desktop" / "BA2LimitSF.log";
    const std::array candidates{
        blocker / "BA2LimitSF.log",
        fallback
    };
    const auto fallbackSelected = InitializeFileLogger(candidates);
    require(fallbackSelected == 1, "the Desktop fallback was not selected");
    spdlog::info("desktop fallback test");
    BA2Limit::Logging::SafeFlush();
    require(fs::is_regular_file(fallback), "the Desktop fallback log was not created");

    // This reaches the file-sink constructor: the parent is valid, but the
    // requested log path is itself an existing directory and cannot be opened
    // as a file.
    const auto openBlocker = root / "existing-directory.log";
    fs::create_directories(openBlocker);
    const auto openFallback = root / "DesktopOpenFailure" / "BA2LimitSF.log";
    const std::array openFailureCandidates{ openBlocker, openFallback };
    const auto openFallbackSelected = InitializeFileLogger(openFailureCandidates);
    require(openFallbackSelected == 1,
            "a file-open failure did not select the Desktop fallback");
    spdlog::info("file-open fallback test");
    BA2Limit::Logging::SafeFlush();
    require(fs::is_regular_file(openFallback),
            "the Desktop fallback after file-open failure was not created");

    const std::array blockedCandidates{
        blocker / "first.log",
        blocker / "second.log"
    };
    const auto noFileSelected = InitializeFileLogger(blockedCandidates);
    require(noFileSelected == kNoFileLogger,
            "an inaccessible primary and fallback did not degrade to no-file logging");

    // Logging must also be harmless if a third-party/custom sink throws a
    // non-standard exception, which spdlog deliberately rethrows.
    const auto throwingSink = std::make_shared<ThrowingSink>();
    spdlog::set_default_logger(std::make_shared<spdlog::logger>(
        "BA2LimitSF-throwing-test", throwingSink));
    bool safeLogReturned = false;
    BA2Limit::Logging::SafeCall([] {
        spdlog::info("throwing sink log test");
    });
    safeLogReturned = true;
    bool safeFlushReturned = false;
    BA2Limit::Logging::SafeFlush();
    safeFlushReturned = true;
    require(safeLogReturned, "SafeCall did not return after a throwing sink");
    require(safeFlushReturned, "SafeFlush did not return after a throwing sink");

    spdlog::shutdown();
    std::error_code ignored;
    fs::remove_all(root, ignored);
    return passed ? 0 : 1;
}
