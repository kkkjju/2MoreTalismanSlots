#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace sixslots {
using ItemId = std::uint32_t;
using Item = std::optional<ItemId>;
enum class Slot : std::uint8_t { fifth, sixth };
using Native = std::array<Item, 4>;
using Extras = std::array<Item, 2>;

struct Talisman {
    ItemId id;
    std::uint32_t weight_mg;
    std::int32_t equip_group;
    std::int32_t reference_id;
    std::uint8_t reference_type;
    std::array<std::int32_t, 4> resident_effects;
};
enum class Rejection { none, unavailable, duplicate, incompatible_group, unresolved_native };
struct Change {
    Extras extras;
    Rejection reason;
    [[nodiscard]] bool accepted() const noexcept { return reason == Rejection::none; }
};

struct InventorySnapshot {
    Native native;
    std::span<const Talisman> catalogue;
    std::span<const ItemId> carried;
};

struct EquipmentChoice {
    Native native;
    Extras extras;
    Rejection reason;
    [[nodiscard]] bool accepted() const noexcept { return reason == Rejection::none; }
};

// The native array is only a read-only input. A native game adapter must provide
// a consistent inventory snapshot and refresh it before committing a command.
[[nodiscard]] Change equip(Extras old, Slot slot, Item item, const InventorySnapshot& inventory);
// target is the zero-based slot across the stock and supplemental arrays.
[[nodiscard]] EquipmentChoice choose_equipment(
    Extras old, std::size_t target, Item item, const InventorySnapshot& inventory);
[[nodiscard]] Extras reconcile(Extras saved, const InventorySnapshot& inventory);
[[nodiscard]] std::optional<std::uint64_t> added_mass_mg(
    const Extras& extra, std::span<const Talisman> catalogue);

// Returned descriptors belong to specific source slots. The game adapter owns
// conditional-effect semantics, effect stacking, weight updates and rollback.
struct Source {
    Slot slot;
    Talisman talisman;
};
[[nodiscard]] std::optional<std::vector<Source>> effect_sources(
    const Extras& extra, std::span<const Talisman> catalogue);

// The caller supplies a save identity plus character identity stable across reloads.
struct CharacterKey {
    std::uint64_t save_namespace;
    std::uint64_t character;
    bool operator==(const CharacterKey&) const = default;
};
enum class ReadStatus { loaded, absent, malformed, io_error };
struct Saved {
    ReadStatus status;
    Extras extra;
};
[[nodiscard]] Saved load(const std::filesystem::path& root, CharacterKey key,
                         const Native* observed = nullptr);
[[nodiscard]] bool store(const std::filesystem::path& root, CharacterKey key, const Extras& extra);
// Publish before dispatching the stock equip job. On reload the stock slot
// tells us which side of the interrupted exchange the game actually saved.
[[nodiscard]] bool prepare_swap(const std::filesystem::path& root, CharacterKey key,
                                const Extras& before, Slot extra_slot,
                                std::size_t native_slot, Item native_before);

// No hard-coded indices for directions in the original equipment menu.
enum class Direction { up, right, down, left };
enum class UiTarget { armor_anchor, talisman_anchor, ammunition_anchor, consumable_anchor, fifth, sixth };
[[nodiscard]] std::optional<UiTarget> added_focus(UiTarget from, Direction direction);
}

