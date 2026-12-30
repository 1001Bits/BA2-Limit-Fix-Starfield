#include "PCH.h"

#include "Logging.h"
#include "PatchTransaction.h"

#include "REX/FModule.h"

namespace BA2Limit
{
    PatchTransaction::PatchTransaction() :
        _moduleBase(REX::FModule::GetExecutingModule().GetBaseAddress())
    {}

    std::uintptr_t PatchTransaction::Address(const std::uint32_t a_rva) const noexcept
    {
        return _moduleBase + a_rva;
    }

    std::uintptr_t PatchTransaction::StageCode(const Xbyak::CodeGenerator& a_code)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(REL::GetTrampoline().allocate(a_code));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(address), a_code.getSize());
        return address;
    }

    bool PatchTransaction::AddBytes(const std::string_view a_name, const std::uint32_t a_rva,
                                    const std::span<const std::uint8_t> a_expected,
                                    const std::span<const std::uint8_t> a_replacement)
    {
        if (a_expected.empty() || a_expected.size() != a_replacement.size()) {
            Logging::SafeCall([&] {
                logger::error("Patch '{}': expected/replacement sizes differ", a_name);
            });
            return false;
        }

        const auto address = Address(a_rva);
        if (HasOverlap(address, a_expected.size())) {
            Logging::SafeCall([&] {
                logger::error("Patch '{}': target overlaps another staged site", a_name);
            });
            return false;
        }

        _sites.push_back(Site{
            std::string(a_name),
            address,
            { a_expected.begin(), a_expected.end() },
            { a_replacement.begin(), a_replacement.end() },
        });
        return true;
    }

    bool PatchTransaction::AddJump(const std::string_view a_name, const std::uint32_t a_rva,
                                   const std::span<const std::uint8_t> a_expected,
                                   const std::uintptr_t a_destination)
    {
        if (a_expected.size() < 5) {
            Logging::SafeCall([&] {
                logger::error("Patch '{}': a near jump requires at least five bytes", a_name);
            });
            return false;
        }
        std::vector<std::uint8_t> replacement(a_expected.size(), REL::NOP);
        if (!BuildNearJump(Address(a_rva), a_destination, replacement)) {
            Logging::SafeCall([&] {
                logger::error("Patch '{}': trampoline destination is outside rel32 range", a_name);
            });
            return false;
        }
        return AddBytes(a_name, a_rva, a_expected, replacement);
    }

    bool PatchTransaction::AddDetour(const std::string_view a_name, const std::uint32_t a_rva,
                                     const std::span<const std::uint8_t> a_expected,
                                     const std::uintptr_t a_replacement,
                                     std::uintptr_t& a_gateway)
    {
        if (a_expected.size() < 5) {
            Logging::SafeCall([&] {
                logger::error("Detour '{}': displaced instruction span is under five bytes", a_name);
            });
            return false;
        }

        const auto source = Address(a_rva);
        const auto gatewaySize = a_expected.size() + 5;
        auto* gateway = static_cast<std::uint8_t*>(REL::GetTrampoline().allocate(gatewaySize));
        std::memcpy(gateway, a_expected.data(), a_expected.size());
        if (!BuildNearJump(reinterpret_cast<std::uintptr_t>(gateway) + a_expected.size(),
                           source + a_expected.size(),
                           std::span(gateway + a_expected.size(), 5))) {
            Logging::SafeCall([&] {
                logger::error("Detour '{}': gateway continuation is outside rel32 range", a_name);
            });
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), gateway, gatewaySize);
        a_gateway = reinterpret_cast<std::uintptr_t>(gateway);

        const auto island = StageAbsoluteJump(a_replacement);
        return AddJump(a_name, a_rva, a_expected, island);
    }

    bool PatchTransaction::Preflight() const
    {
        bool valid = true;
        for (const auto& site : _sites) {
            if (std::memcmp(reinterpret_cast<const void*>(site.address),
                            site.expected.data(), site.expected.size()) != 0) {
                Logging::SafeCall([&] {
                    logger::critical("Patch preflight mismatch at '{}' (RVA 0x{:X})",
                                     site.name, site.address - _moduleBase);
                });
                valid = false;
            }
        }
        return valid;
    }

    bool PatchTransaction::Commit()
    {
        if (!Preflight()) {
            Logging::SafeCall([] {
                logger::critical("Patch preflight failed; zero Starfield instructions were changed");
            });
            return false;
        }

        std::size_t committed = 0;
        for (; committed < _sites.size(); ++committed) {
            const auto& site = _sites[committed];
            if (!REL::WriteSafe(site.address, site.replacement.data(), site.replacement.size())) {
                // WriteSafe can report failure after memcpy if restoring the
                // original page protection fails. Include this site in the
                // rollback scan instead of assuming it was never modified.
                Logging::SafeCall([&] {
                    logger::critical("Failed to write patch '{}'; rolling back up to {} sites",
                                     site.name, committed + 1);
                });
                break;
            }
        }

        if (committed == _sites.size()) {
            FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
            Logging::SafeCall([&] {
                logger::info("Committed {} verified BA2-limit hook sites", committed);
            });
            return true;
        }

        bool rollbackSucceeded = true;
        const auto rollbackEnd = (std::min)(committed + 1, _sites.size());
        for (auto index = rollbackEnd; index > 0; --index) {
            const auto& site = _sites[index - 1];
            if (std::memcmp(reinterpret_cast<const void*>(site.address),
                            site.expected.data(), site.expected.size()) == 0) {
                continue;
            }
            const auto restored = REL::WriteSafe(site.address, site.expected.data(),
                                                  site.expected.size());
            rollbackSucceeded &= restored &&
                std::memcmp(reinterpret_cast<const void*>(site.address),
                            site.expected.data(), site.expected.size()) == 0;
        }
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        if (!rollbackSucceeded) {
            Logging::SafeCall([] {
                logger::critical("BA2-limit patch rollback failed; terminating unsafe process state");
            });
            Logging::SafeFlush();
            TerminateProcess(GetCurrentProcess(), ERROR_INVALID_STATE);
            std::unreachable();
        }
        return false;
    }

    bool PatchTransaction::BuildNearJump(const std::uintptr_t a_source,
                                         const std::uintptr_t a_destination,
                                         const std::span<std::uint8_t> a_output)
    {
        if (a_output.size() < 5) {
            return false;
        }
        const auto displacement = static_cast<std::int64_t>(a_destination) -
                                  static_cast<std::int64_t>(a_source + 5);
        if (displacement < std::numeric_limits<std::int32_t>::min() ||
            displacement > std::numeric_limits<std::int32_t>::max()) {
            return false;
        }
        a_output[0] = 0xE9;
        const auto relative = static_cast<std::int32_t>(displacement);
        std::memcpy(a_output.data() + 1, std::addressof(relative), sizeof(relative));
        return true;
    }

    std::uintptr_t PatchTransaction::StageAbsoluteJump(const std::uintptr_t a_destination)
    {
        Xbyak::CodeGenerator code;
        code.mov(code.rax, a_destination);
        code.jmp(code.rax);
        return StageCode(code);
    }

    bool PatchTransaction::HasOverlap(const std::uintptr_t a_address, const std::size_t a_size) const
    {
        const auto end = a_address + a_size;
        return std::ranges::any_of(_sites, [&](const Site& a_site) {
            const auto otherEnd = a_site.address + a_site.expected.size();
            return a_address < otherEnd && a_site.address < end;
        });
    }
}
