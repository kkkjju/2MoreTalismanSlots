#include "save-identity.hpp"

#include <algorithm>
#include <cstring>

namespace sixslots {
namespace {
constexpr std::size_t entry_count = 12;
constexpr std::size_t character_count = 10;
constexpr std::size_t table_start = 0x40;
constexpr std::size_t entry_stride = 0x20;
constexpr std::size_t preview_offset = 0x196E;
constexpr std::size_t preview_stride = 0x24C;
constexpr std::size_t name_units = 16;
constexpr std::size_t profile_size = preview_offset + preview_stride * (character_count - 1) + name_units * 2;

template<class T>
T field(std::span<const std::byte> bytes, std::size_t offset) {
    T value{};
    std::memcpy(&value, bytes.data() + offset, sizeof value);
    return value;
}

bool read_block(std::istream& file, std::uint64_t offset, std::span<std::byte> buffer) {
    return file.seekg(static_cast<std::streamoff>(offset)) &&
        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
}
}

std::optional<CharacterKey> identify_saved_character(std::istream& file, std::uint64_t expected_account,
                                                      std::u16string_view name) {
    if (!expected_account || name.empty() || name.size() > name_units ||
        std::ranges::any_of(name, [](char16_t ch) { return ch < 0x20 || ch == 0xFFFF; })) return {};

    std::array<std::byte, table_start + entry_stride * entry_count> header{};
    if (!file.seekg(0, std::ios::end)) return {};
    const auto length = file.tellg();
    if (length < static_cast<std::streamoff>(header.size()) || !read_block(file, 0, header) ||
        std::memcmp(header.data(), "BND4", 4) != 0 || field<std::uint32_t>(header, 0x0C) != entry_count ||
        field<std::uint64_t>(header, 0x10) != table_start || field<std::uint64_t>(header, 0x20) != entry_stride) return {};

    struct Block { std::uint64_t start; std::uint64_t length; };
    const auto block = [&](std::size_t index) -> Block {
        const auto offset = table_start + entry_stride * index;
        if (field<std::uint32_t>(header, offset) != 0x50) return {};
        return {field<std::uint32_t>(header, offset + 0x10), field<std::uint64_t>(header, offset + 8)};
    };
    const auto inside = [&](Block entry) {
        return entry.start >= header.size() && entry.start <= static_cast<std::uint64_t>(length) &&
            entry.length <= static_cast<std::uint64_t>(length) - entry.start;
    };
    const auto profile = block(character_count);
    std::array<std::byte, profile_size> previews{};
    if (!inside(profile) || profile.length != 0x60010 || !read_block(file, profile.start, previews) ||
        field<std::uint64_t>(previews, 0x14) != expected_account) return {};

    std::optional<std::size_t> match;
    for (std::size_t i = 0; i < character_count; ++i) {
        const auto at = preview_offset + i * preview_stride;
        std::array<char16_t, name_units> preview{};
        std::memcpy(preview.data(), previews.data() + at, sizeof preview);
        const std::u16string_view value(preview.data(),
            static_cast<std::size_t>(std::ranges::find(preview, u'\0') - preview.begin()));
        if (value != name) continue;
        if (match) return {};
        match = i;
    }
    if (!match) return {};
    const auto character = block(*match);
    if (!inside(character) || character.length != 0x280010 || character.start + character.length > profile.start) return {};
    std::vector<std::byte> payload(static_cast<std::size_t>(character.length));
    if (!read_block(file, character.start, payload)) return {};
    std::array<char16_t, name_units + 1> terminated{};
    std::ranges::copy(name, terminated.begin());
    if (std::ranges::search(payload, std::as_bytes(std::span(terminated).first(name.size() + 1))).empty()) return {};

    std::uint64_t identity = 14695981039346656037ull;
    for (auto byte : std::as_bytes(std::span(name.data(), name.size()))) {
        identity = (identity ^ std::to_integer<unsigned>(byte)) * 1099511628211ull;
    }
    identity = (identity ^ (*match + 1)) * 1099511628211ull;
    return CharacterKey{expected_account, identity};
}
}
