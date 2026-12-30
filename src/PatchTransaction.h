#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Xbyak
{
    class CodeGenerator;
}

namespace BA2Limit
{
    class PatchTransaction
    {
    public:
        PatchTransaction();

        PatchTransaction(const PatchTransaction&) = delete;
        PatchTransaction& operator=(const PatchTransaction&) = delete;

        [[nodiscard]] std::uintptr_t Address(std::uint32_t a_rva) const noexcept;
        [[nodiscard]] std::uintptr_t StageCode(const Xbyak::CodeGenerator& a_code);

        bool AddBytes(std::string_view a_name, std::uint32_t a_rva,
                      std::span<const std::uint8_t> a_expected,
                      std::span<const std::uint8_t> a_replacement);

        bool AddJump(std::string_view a_name, std::uint32_t a_rva,
                     std::span<const std::uint8_t> a_expected,
                     std::uintptr_t a_destination);

        // Creates a callable gateway containing the displaced instructions and
        // stages a jump from the function entry to a replacement function.
        // Displaced bytes must not contain RIP-relative operands or branches.
        bool AddDetour(std::string_view a_name, std::uint32_t a_rva,
                       std::span<const std::uint8_t> a_expected,
                       std::uintptr_t a_replacement,
                       std::uintptr_t& a_gateway);

        [[nodiscard]] bool Preflight() const;
        [[nodiscard]] bool Commit();
        [[nodiscard]] std::size_t SiteCount() const noexcept { return _sites.size(); }

    private:
        struct Site
        {
            std::string name;
            std::uintptr_t address{};
            std::vector<std::uint8_t> expected;
            std::vector<std::uint8_t> replacement;
        };

        [[nodiscard]] static bool BuildNearJump(std::uintptr_t a_source,
                                                std::uintptr_t a_destination,
                                                std::span<std::uint8_t> a_output);
        [[nodiscard]] std::uintptr_t StageAbsoluteJump(std::uintptr_t a_destination);
        [[nodiscard]] bool HasOverlap(std::uintptr_t a_address, std::size_t a_size) const;

        std::uintptr_t _moduleBase{};
        std::vector<Site> _sites;
    };
}
