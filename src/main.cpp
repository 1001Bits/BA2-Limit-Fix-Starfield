#include "PCH.h"

#include "Diagnostics.h"
#include "Dx10Probe.h"
#include "GeneralProbe.h"
#include "Hooks.h"
#include "Logging.h"

namespace
{
    // SFSE's branch trampoline is a single 64 KiB pool shared by SFSE itself
    // and every loaded plugin.  Reserving the full pool leaves no room for
    // SFSE's own hooks.  The current 16 stubs, 10 gateways, and 10 islands use
    // exactly 1,098 bytes, so 4 KiB retains over 3.7x headroom.
    constexpr std::size_t kTrampolineSize = 1u << 12;

    std::atomic_bool g_diagnosticCompletionReported{};
    std::atomic_bool g_diagnosticPassReported{};
    std::atomic_bool g_diagnosticFailureAfterPassReported{};

    [[nodiscard]] std::string DiagnosticIniPath()
    {
        std::array<char, 1024> path{};
        const auto module = REX::W32::GetModuleHandleA("BA2LimitSF.dll");
        const auto length = module ?
            REX::W32::GetModuleFileNameA(module, path.data(),
                                         static_cast<std::uint32_t>(path.size())) : 0;
        if (length > 0 && length < path.size()) {
            std::string result(path.data(), length);
            const auto extension = result.find_last_of('.');
            if (extension != std::string::npos) {
                result.resize(extension);
            }
            result += ".ini";
            return result;
        }
        return "Data/SFSE/Plugins/BA2LimitSF.ini";
    }

    [[nodiscard]] bool ConfigureDiagnostics() noexcept
    {
        try {
            bool enabled{};
            char environment[8]{};
            const auto length = REX::W32::GetEnvironmentVariableA(
                "BA2LIMITSF_DIAGNOSTICS", environment,
                static_cast<std::uint32_t>(std::size(environment)));
            if (length == 1 && (environment[0] == '0' || environment[0] == '1')) {
                enabled = environment[0] == '1';
            } else {
                const auto ini = DiagnosticIniPath();
                enabled = REX::W32::GetPrivateProfileIntA(
                    "Diagnostics", "Enabled", 0, ini.c_str()) != 0;
            }

            auto& recorder = BA2Limit::Diagnostic::GetRecorder();
            recorder.Reset();
            recorder.SetEnabled(enabled);
            return enabled;
        } catch (...) {
            BA2Limit::Diagnostic::GetRecorder().SetEnabled(false);
            return false;
        }
    }

    [[nodiscard]] bool ConfigureGeneralProbe(const bool a_diagnosticsEnabled) noexcept
    {
        if (!a_diagnosticsEnabled) {
            return false;
        }
        try {
            char environment[8]{};
            const auto length = REX::W32::GetEnvironmentVariableA(
                "BA2LIMITSF_PROBE_GENERAL", environment,
                static_cast<std::uint32_t>(std::size(environment)));
            if (length == 1 && (environment[0] == '0' || environment[0] == '1')) {
                return environment[0] == '1';
            }
            const auto ini = DiagnosticIniPath();
            return REX::W32::GetPrivateProfileIntA(
                "Diagnostics", "ProbeGeneral", 0, ini.c_str()) != 0;
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] bool ConfigureTextureProbe(const bool a_diagnosticsEnabled) noexcept
    {
        if (!a_diagnosticsEnabled) {
            return false;
        }
        try {
            char environment[8]{};
            const auto length = REX::W32::GetEnvironmentVariableA(
                "BA2LIMITSF_PROBE_TEXTURE", environment,
                static_cast<std::uint32_t>(std::size(environment)));
            if (length == 1 && (environment[0] == '0' || environment[0] == '1')) {
                return environment[0] == '1';
            }
            const auto ini = DiagnosticIniPath();
            return REX::W32::GetPrivateProfileIntA(
                "Diagnostics", "ProbeTexture", 0, ini.c_str()) != 0;
        } catch (...) {
            return false;
        }
    }

    void DiagnosticNotification(const BA2Limit::Diagnostic::Notification a_notification,
                                const BA2Limit::Diagnostic::Event a_event,
                                const std::uint32_t a_archiveIndex,
                                const BA2Limit::Diagnostic::Failure a_failure) noexcept
    {
        try {
            if (a_notification == BA2Limit::Diagnostic::Notification::kCoverageComplete) {
                const auto snapshot = BA2Limit::Diagnostic::GetRecorder().Capture();
                if (!g_diagnosticCompletionReported.exchange(true, std::memory_order_acq_rel)) {
                    if (snapshot.Passed()) {
                        g_diagnosticPassReported.store(true, std::memory_order_release);
                        logger::info("[diag] PASS: all {} overflow paths were exercised with zero failures",
                                     BA2Limit::Diagnostic::kEventCount);
                    } else {
                        logger::error("[diag] FAILED: all paths were exercised, but {} failures were recorded",
                                      snapshot.totalFailures);
                    }
                }
                return;
            }

            if (a_notification == BA2Limit::Diagnostic::Notification::kFirstHit) {
                logger::info("[diag] HIT '{}' at full archive index {}",
                             BA2Limit::Diagnostic::EventName(a_event), a_archiveIndex);
            } else {
                logger::error("[diag] FAILURE '{}' at index {}: {}",
                              BA2Limit::Diagnostic::EventName(a_event), a_archiveIndex,
                              BA2Limit::Diagnostic::FailureName(a_failure));
            }

            if (a_notification == BA2Limit::Diagnostic::Notification::kFirstFailure &&
                       g_diagnosticPassReported.load(std::memory_order_acquire) &&
                       !g_diagnosticFailureAfterPassReported.exchange(
                           true, std::memory_order_acq_rel)) {
                logger::critical("[diag] FAILED AFTER PASS: a later overflow operation recorded an error");
            }
        } catch (...) {
            // Diagnostics must never throw through a generated hook or game frame.
        }
    }

    void LogDiagnosticCheckpoint(const std::string_view a_checkpoint) noexcept
    {
        if (!BA2Limit::Diagnostic::GetRecorder().IsEnabled()) {
            return;
        }
        try {
            logger::info("[diag] checkpoint {}\n{}", a_checkpoint,
                         BA2Limit::Diagnostic::FormatSummary(
                             BA2Limit::Diagnostic::GetRecorder().Capture()));
        } catch (...) {
            // Checkpoint formatting is diagnostic-only and must remain non-fatal.
        }
    }

    void LogArchiveRegistrationCounts(const std::string_view a_checkpoint) noexcept
    {
        try {
            const auto counts = BA2Limit::CaptureArchiveRegistrationCounts();
            const auto generalOverflow = counts.general > BA2Limit::kNativeArchiveSlots ?
                counts.general - BA2Limit::kNativeArchiveSlots : 0;
            const auto textureOverflow = counts.texture > BA2Limit::kNativeArchiveSlots ?
                counts.texture - BA2Limit::kNativeArchiveSlots : 0;
            logger::info(
                "BA2 archive registry at {}: GNRL={} ({} overflow), DX10={} ({} overflow)",
                a_checkpoint, counts.general, generalOverflow,
                counts.texture, textureOverflow);
        } catch (...) {
            // Status logging must never interfere with engine messaging.
        }
    }

    void DiagnosticMessageHandler(SFSE::MessagingInterface::Message* a_message) noexcept
    {
        if (a_message && a_message->type == SFSE::MessagingInterface::kPostDataLoad) {
            BA2Limit::GeneralProbe::Run();
            LogArchiveRegistrationCounts("kPostDataLoad");
            LogDiagnosticCheckpoint("kPostDataLoad");
        }
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
    SFSE::Init(a_sfse, {
        .log = false,
        .trampoline = true,
        .trampolineSize = kTrampolineSize,
    });
    BA2Limit::Logging::Initialize();

    BA2Limit::Logging::SafeCall([] {
        logger::info("BA2LimitSF v{}", SFSE::GetPluginVersion().string());
    });
    const auto diagnosticsEnabled = ConfigureDiagnostics();
    const auto generalProbeEnabled = ConfigureGeneralProbe(diagnosticsEnabled);
    const auto textureProbeEnabled = ConfigureTextureProbe(diagnosticsEnabled);
    BA2Limit::GeneralProbe::Arm(generalProbeEnabled);
    BA2Limit::Dx10Probe::Arm(textureProbeEnabled);
    // Successful-path coverage is opt-in, but first failures are always
    // notified so the normal log cannot silently hide a detected BA2 fault.
    BA2Limit::Diagnostic::GetRecorder().SetNotificationSink(&DiagnosticNotification);
    if (diagnosticsEnabled) {
        BA2Limit::Logging::SafeCall([] {
            logger::warn("[diag] ENABLED: recording overflow archive indices 256..65534");
        });
        if (generalProbeEnabled) {
            BA2Limit::Logging::SafeCall([] {
                logger::warn("[diag] GNRL probe ARMED for '{}' after GNRL registration "
                             "(kPostDataLoad fallback)",
                             BA2Limit::GeneralProbe::kResourcePath);
            });
        }
        if (textureProbeEnabled) {
            BA2Limit::Logging::SafeCall([] {
                logger::warn(
                    "[diag] DX10 headless probe ARMED for the exact T259.ba2 entry; "
                    "its PASS is separate from live TextureLoad consumer-hook coverage");
            });
        }
    }
    const auto runtime = REX::FModule::GetExecutingModule().GetFileVersion();
    BA2Limit::Logging::SafeCall([&] {
        logger::info("{} v{} loading for Starfield {}",
                     SFSE::GetPluginName(), SFSE::GetPluginVersion().string(), runtime.string());
    });

    if (!BA2Limit::Install()) {
        BA2Limit::Logging::SafeCall([] {
            logger::critical("BA2 limit extension was not installed; no game code was left patched");
        });
        return false;
    }

    const auto& trampoline = REL::GetTrampoline();
    BA2Limit::Logging::SafeCall([&] {
        logger::info("BA2 trampoline usage: {} / {} bytes",
                     trampoline.allocated_size(), trampoline.capacity());
        logger::info("BA2 archive limit extended: native 256 slots; valid logical indices 0..65534");
    });
    const auto messaging = SFSE::GetMessagingInterface();
    if (!messaging || !messaging->RegisterListener(&DiagnosticMessageHandler)) {
        BA2Limit::Logging::SafeCall([] {
            logger::warn("Could not register the kPostDataLoad archive-summary listener");
        });
    }
    return true;
}

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData data{};
    data.PluginName("BA2LimitSF");
    data.PluginVersion(REL::Version{ 1, 0, 0 });
    data.AuthorName("1001Bits");
    // Each supported runtime has an exact-RVA manifest that verifies every
    // original byte; no Address Library IDs are resolved at runtime.
    data.UsesAddressLibrary(false);
    data.UsesSigScanning(false);
    data.IsLayoutDependent(true);
    data.HasNoStructUse(false);
    data.MinimumRequiredXSEVersion(SFSE::SFSE_PACK_LATEST);
    data.CompatibleVersions({ SFSE::RUNTIME_SF_1_16_236,
                              SFSE::RUNTIME_SF_1_16_244 });
    return data;
}();
