#include "native-inventory.hpp"
#include <algorithm>
#include <cstring>

namespace sixslots {
namespace {
constexpr std::uintptr_t inventory_offset = 0x408;
constexpr std::uintptr_t equipped_offset = 0x2B0 + 0x6C + 0x7C + 17 * 4;
constexpr std::size_t inventory_header_size = 0x84;
constexpr std::size_t record_size = 0x18;
constexpr std::uint32_t limit = 8192;

template<class T>
T field(std::span<const std::byte> data, std::size_t offset) noexcept {
    T value{};
    std::memcpy(&value, data.data() + offset, sizeof value);
    return value;
}

bool valid_pointer(std::uintptr_t pointer) noexcept {
    return pointer >= 0x10000 && pointer < 0x800000000000;
}
}

std::optional<ItemId> decode_accessory(std::uint32_t game_item) noexcept {
    constexpr auto type_mask = 0xF0000000u;
    constexpr auto accessory = 0x20000000u;
    constexpr auto id_mask = 0x0FFFFFFFu;
    const auto id = game_item & id_mask;
    if ((game_item & type_mask) != accessory || id == id_mask) return std::nullopt;
    return id;
}

std::optional<NativeInventory> read_native_inventory(
    ReadGameMemory read, void* context, std::uintptr_t player_game_data) {
    if (!read || !valid_pointer(player_game_data)) return std::nullopt;
    const auto bag = player_game_data + inventory_offset;
    const auto equip = player_game_data + equipped_offset;
    std::array<std::byte, inventory_header_size> header{};
    std::array<std::uint32_t, 4> equipped{};
    if (!read(context, bag, header) ||
        !read(context, equip, std::as_writable_bytes(std::span(equipped)))) return std::nullopt;
    const auto split = field<std::uint32_t>(header, 0x1C);
    const auto last_index = field<std::int32_t>(header, 0x80);
    if (split > limit || last_index < -1 || last_index >= static_cast<std::int32_t>(limit)) {
        return std::nullopt;
    }
    const auto count = static_cast<std::uint32_t>(last_index + 1);
    const auto first_count = std::min(count, split);
    const std::array pointers{field<std::uintptr_t>(header, 0x50), field<std::uintptr_t>(header, 0x40)};
    const std::array lengths{first_count, count - first_count};
    std::array<std::vector<std::byte>, 2> partitions;
    NativeInventory out{};
    for (std::size_t part = 0; part < partitions.size(); ++part) {
        if (!lengths[part]) continue;
        auto& records = partitions[part];
        records.resize(lengths[part] * record_size);
        if (!valid_pointer(pointers[part]) || !read(context, pointers[part], records)) return std::nullopt;
        for (std::size_t offset = 0; offset < records.size(); offset += record_size) {
            if (!field<std::uint32_t>(records, offset)) continue;
            if (const auto id = decode_accessory(field<std::uint32_t>(records, offset + 4))) {
                out.carried.push_back(*id);
            }
        }
    }
    std::ranges::sort(out.carried);
    const auto duplicates = std::ranges::unique(out.carried);
    out.carried.erase(duplicates.begin(), duplicates.end());
    for (std::size_t slot = 0; slot < equipped.size(); ++slot) {
        const auto id = equipped[slot];
        if (id == 0xFFFFFFFFu) continue;
        if (!std::ranges::binary_search(out.carried, id)) return std::nullopt;
        out.equipped[slot] = id;
    }

    std::array<std::byte, inventory_header_size> header_check{};
    std::array<std::uint32_t, 4> equipped_check{};
    if (!read(context, bag, header_check) || header_check != header ||
        !read(context, equip, std::as_writable_bytes(std::span(equipped_check))) ||
        equipped_check != equipped) return std::nullopt;
    std::vector<std::byte> records_check;
    for (std::size_t part = 0; part < partitions.size(); ++part) {
        if (partitions[part].empty()) continue;
        records_check.resize(partitions[part].size());
        if (!read(context, pointers[part], records_check) ||
            records_check != partitions[part]) return std::nullopt;
    }
    return out;
}

}
