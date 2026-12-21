#pragma once

#include "slots.hpp"

namespace sixslots {

struct NativeInventory {
    Native equipped;
    std::vector<ItemId> carried;

    [[nodiscard]] InventorySnapshot view(std::span<const Talisman> catalogue) const noexcept {
        return {equipped, catalogue, carried};
    }
};

using ReadGameMemory = bool (*)(void*, std::uintptr_t, std::span<std::byte>);

// Layout of the verified 2.7.2.0 EquipGameData inventory. The caller must
// independently validate the executable and the live PlayerGameData owner.
[[nodiscard]] std::optional<NativeInventory> read_native_inventory(
    ReadGameMemory read, void* context, std::uintptr_t player_game_data);

[[nodiscard]] std::optional<ItemId> decode_accessory(std::uint32_t game_item) noexcept;

}
