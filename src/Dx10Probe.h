#pragma once

#include "ArchiveState.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace BA2Limit::Dx10Probe
{
    inline constexpr ResourceID kTargetEntryID{
        .file = 0x49D1CDF5,
        .extension = 0x00736464,
        .directory = 0xA612E971
    };

    inline constexpr std::size_t kEntrySize = 0x38;
    inline constexpr std::size_t kEntryArchiveIndexOffset = 0x0C;
    inline constexpr std::size_t kEntryChunkCountOffset = 0x0D;
    inline constexpr std::size_t kEntryChunkHeaderSizeOffset = 0x0E;
    inline constexpr std::size_t kFirstChunkOffset = 0x20;

    inline constexpr std::uint64_t kExpectedDataOffset = 0x50;
    inline constexpr std::uint32_t kExpectedPackedSize = 0;
    inline constexpr std::uint32_t kExpectedUnpackedSize = 24;
    inline constexpr std::uint16_t kExpectedFirstMip = 0;
    inline constexpr std::uint16_t kExpectedLastMip = 2;
    inline constexpr std::uint32_t kExpectedChunkMarker = 0xBAADF00D;
    inline constexpr std::uint16_t kExpectedChunkHeaderSize = 0x18;
    inline constexpr std::uint32_t kExpectedArchiveLength = 148;

    using EntryBytes = std::array<std::uint8_t, kEntrySize>;
    using ChunkBytes = std::array<std::uint8_t, kExpectedUnpackedSize>;

    inline constexpr ChunkBytes kExpectedChunkBytes{
        0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
        0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
        0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00
    };
    inline constexpr std::string_view kExpectedChunkSha256 =
        "4551E900E76EEA6B3B18E22E4E0E1DA4EF024C8923F3531FE140FE92A164B906";

    [[nodiscard]] constexpr std::uint16_t ReadU16(
        const EntryBytes& a_bytes, const std::size_t a_offset) noexcept
    {
        return static_cast<std::uint16_t>(a_bytes[a_offset]) |
               static_cast<std::uint16_t>(
                   static_cast<std::uint16_t>(a_bytes[a_offset + 1]) << 8);
    }

    [[nodiscard]] constexpr std::uint32_t ReadU32(
        const EntryBytes& a_bytes, const std::size_t a_offset) noexcept
    {
        return static_cast<std::uint32_t>(a_bytes[a_offset]) |
               (static_cast<std::uint32_t>(a_bytes[a_offset + 1]) << 8) |
               (static_cast<std::uint32_t>(a_bytes[a_offset + 2]) << 16) |
               (static_cast<std::uint32_t>(a_bytes[a_offset + 3]) << 24);
    }

    [[nodiscard]] constexpr std::uint64_t ReadU64(
        const EntryBytes& a_bytes, const std::size_t a_offset) noexcept
    {
        return static_cast<std::uint64_t>(ReadU32(a_bytes, a_offset)) |
               (static_cast<std::uint64_t>(ReadU32(a_bytes, a_offset + 4)) << 32);
    }

    [[nodiscard]] constexpr ResourceID ReadEntryID(const EntryBytes& a_bytes) noexcept
    {
        return ResourceID{
            .file = ReadU32(a_bytes, 0),
            .extension = ReadU32(a_bytes, 4),
            .directory = ReadU32(a_bytes, 8)
        };
    }

    [[nodiscard]] constexpr bool MatchesTargetEntryLayout(
        const EntryBytes& a_bytes) noexcept
    {
        return ReadEntryID(a_bytes) == kTargetEntryID &&
               a_bytes[kEntryChunkCountOffset] == 1 &&
               ReadU16(a_bytes, kEntryChunkHeaderSizeOffset) ==
                   kExpectedChunkHeaderSize &&
               ReadU64(a_bytes, kFirstChunkOffset) == kExpectedDataOffset &&
               ReadU32(a_bytes, kFirstChunkOffset + 8) == kExpectedPackedSize &&
               ReadU32(a_bytes, kFirstChunkOffset + 12) == kExpectedUnpackedSize &&
               ReadU16(a_bytes, kFirstChunkOffset + 16) == kExpectedFirstMip &&
               ReadU16(a_bytes, kFirstChunkOffset + 18) == kExpectedLastMip &&
               ReadU32(a_bytes, kFirstChunkOffset + 20) == kExpectedChunkMarker;
    }

    [[nodiscard]] constexpr bool MatchesTargetEntry(
        const EntryBytes& a_bytes, const std::uint32_t a_logicalIndex) noexcept
    {
        return a_logicalIndex >= kNativeArchiveSlots &&
               a_logicalIndex < kInvalidArchiveIndex &&
               MatchesTargetEntryLayout(a_bytes) &&
               a_bytes[kEntryArchiveIndexOffset] ==
                   static_cast<std::uint8_t>(a_logicalIndex);
    }

    [[nodiscard]] constexpr bool MatchesExpectedChunk(
        const ChunkBytes& a_bytes) noexcept
    {
        return a_bytes == kExpectedChunkBytes;
    }

    [[nodiscard]] constexpr bool FitsArchiveBounds(
        const std::uint64_t a_offset, const std::uint64_t a_length,
        const std::uint64_t a_archiveLength = kExpectedArchiveLength) noexcept
    {
        return a_offset <= a_archiveLength &&
               a_length <= a_archiveLength - a_offset;
    }

    // This probe is test-only and remains inert unless both
    // Diagnostics.Enabled and Diagnostics.ProbeTexture are set.
    void Arm(bool a_enabled) noexcept;
    void CaptureAcceptedEntry(const void* a_entry,
                              std::uint32_t a_archiveIndex) noexcept;
    void NotifyTextureArchiveRegistered(void* a_layer,
                                        std::uint32_t a_archiveIndex,
                                        const ResourceID* a_archiveID,
                                        std::uint32_t a_metadata) noexcept;
}
