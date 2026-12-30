#include "Dx10Probe.h"

#include <cstddef>
#include <cstdint>
#include <iostream>

namespace
{
    using BA2Limit::Dx10Probe::EntryBytes;

    constexpr void WriteU16(EntryBytes& a_bytes, const std::size_t a_offset,
                            const std::uint16_t a_value) noexcept
    {
        a_bytes[a_offset] = static_cast<std::uint8_t>(a_value);
        a_bytes[a_offset + 1] = static_cast<std::uint8_t>(a_value >> 8);
    }

    constexpr void WriteU32(EntryBytes& a_bytes, const std::size_t a_offset,
                            const std::uint32_t a_value) noexcept
    {
        a_bytes[a_offset] = static_cast<std::uint8_t>(a_value);
        a_bytes[a_offset + 1] = static_cast<std::uint8_t>(a_value >> 8);
        a_bytes[a_offset + 2] = static_cast<std::uint8_t>(a_value >> 16);
        a_bytes[a_offset + 3] = static_cast<std::uint8_t>(a_value >> 24);
    }

    constexpr void WriteU64(EntryBytes& a_bytes, const std::size_t a_offset,
                            const std::uint64_t a_value) noexcept
    {
        WriteU32(a_bytes, a_offset, static_cast<std::uint32_t>(a_value));
        WriteU32(a_bytes, a_offset + 4,
                 static_cast<std::uint32_t>(a_value >> 32));
    }

    [[nodiscard]] constexpr EntryBytes MakeTargetEntry(
        const std::uint32_t a_logicalIndex) noexcept
    {
        using namespace BA2Limit::Dx10Probe;

        EntryBytes result{};
        WriteU32(result, 0, kTargetEntryID.file);
        WriteU32(result, 4, kTargetEntryID.extension);
        WriteU32(result, 8, kTargetEntryID.directory);
        result[kEntryArchiveIndexOffset] =
            static_cast<std::uint8_t>(a_logicalIndex);
        result[kEntryChunkCountOffset] = 1;
        WriteU16(result, kEntryChunkHeaderSizeOffset, kExpectedChunkHeaderSize);
        WriteU64(result, kFirstChunkOffset, kExpectedDataOffset);
        WriteU32(result, kFirstChunkOffset + 8, kExpectedPackedSize);
        WriteU32(result, kFirstChunkOffset + 12, kExpectedUnpackedSize);
        WriteU16(result, kFirstChunkOffset + 16, kExpectedFirstMip);
        WriteU16(result, kFirstChunkOffset + 18, kExpectedLastMip);
        WriteU32(result, kFirstChunkOffset + 20, kExpectedChunkMarker);
        return result;
    }
}

int main()
{
    using namespace BA2Limit::Dx10Probe;

    static_assert(kEntrySize == 0x38);
    static_assert(kFirstChunkOffset + kExpectedChunkHeaderSize == kEntrySize);
    static_assert(kExpectedChunkBytes.size() == kExpectedUnpackedSize);
    static_assert(kExpectedArchiveLength == 148);
    static_assert(kExpectedDataOffset + kExpectedUnpackedSize <=
                  kExpectedArchiveLength);
    static_assert(FitsArchiveBounds(kExpectedDataOffset,
                                    kExpectedUnpackedSize));
    static_assert(!FitsArchiveBounds(kExpectedArchiveLength - 1, 2));

    constexpr std::uint32_t targetIndex = 260;
    constexpr auto target = MakeTargetEntry(targetIndex);
    static_assert(ReadEntryID(target) == kTargetEntryID);
    static_assert(MatchesTargetEntryLayout(target));
    static_assert(MatchesTargetEntry(target, targetIndex));
    static_assert(MatchesExpectedChunk(kExpectedChunkBytes));

    if (!MatchesTargetEntry(target, targetIndex) ||
        MatchesTargetEntry(target, targetIndex - 1) ||
        MatchesTargetEntry(target, BA2Limit::kNativeArchiveSlots - 1)) {
        std::cerr << "target contract mismatch\n";
        return 1;
    }

    constexpr std::uint32_t alternateIndex = 259;
    constexpr auto alternateTarget = MakeTargetEntry(alternateIndex);
    static_assert(MatchesTargetEntry(alternateTarget, alternateIndex));
    if (!MatchesTargetEntry(alternateTarget, alternateIndex) ||
        MatchesTargetEntry(alternateTarget, targetIndex)) {
        std::cerr << "dynamic target index contract mismatch\n";
        return 1;
    }

    auto modified = target;
    modified[0] ^= 1;
    if (MatchesTargetEntry(modified, targetIndex)) {
        std::cerr << "modified ResourceID was accepted\n";
        return 1;
    }

    modified = target;
    modified[kEntryArchiveIndexOffset] ^= 1;
    if (MatchesTargetEntry(modified, targetIndex)) {
        std::cerr << "modified low archive index was accepted\n";
        return 1;
    }

    modified = target;
    modified[kEntryChunkCountOffset] = 2;
    if (MatchesTargetEntryLayout(modified) ||
        MatchesTargetEntry(modified, targetIndex)) {
        std::cerr << "modified chunk count was accepted\n";
        return 1;
    }

    modified = target;
    modified[kFirstChunkOffset] ^= 1;
    if (MatchesTargetEntry(modified, targetIndex)) {
        std::cerr << "modified data offset was accepted\n";
        return 1;
    }

    modified = target;
    modified[kFirstChunkOffset + 20] ^= 1;
    if (MatchesTargetEntry(modified, targetIndex)) {
        std::cerr << "modified BAADF00D marker was accepted\n";
        return 1;
    }

    auto chunk = kExpectedChunkBytes;
    chunk.back() ^= 1;
    if (MatchesExpectedChunk(chunk)) {
        std::cerr << "modified payload was accepted\n";
        return 1;
    }

    return 0;
}
