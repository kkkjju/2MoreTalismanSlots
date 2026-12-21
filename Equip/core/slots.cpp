#include "slots.hpp"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <windows.h>

namespace sixslots {
namespace {
const Talisman* find(std::span<const Talisman> catalogue, ItemId id) {
    const auto it = std::ranges::find(catalogue, id, &Talisman::id);
    return it == catalogue.end() ? nullptr : &*it;
}
constexpr std::array order{Slot::fifth, Slot::sixth};
std::size_t index(Slot slot) { return slot == Slot::fifth ? 0u : 1u; }

Rejection conflicts(const Talisman& candidate, Item other, std::span<const Talisman> catalogue) {
    if (!other) return Rejection::none;
    if (*other == candidate.id) return Rejection::duplicate;
    const auto* item = find(catalogue, *other);
    if (!item) return Rejection::unresolved_native;
    if (candidate.equip_group >= 0 && item->equip_group == candidate.equip_group) {
        return Rejection::incompatible_group;
    }
    return Rejection::none;
}

std::string key_text(CharacterKey key) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(16) << key.save_namespace
        << '-' << std::setw(16) << key.character;
    return out.str();
}
std::filesystem::path state_path(const std::filesystem::path& root, CharacterKey key) {
    return root / (key_text(key) + ".erslots");
}

bool parse_item(std::string_view text, Item& item) {
    if (text == "-") {
        item.reset();
        return true;
    }
    ItemId id{};
    const auto status = std::from_chars(text.data(), text.data() + text.size(), id);
    if (status.ec != std::errc{} || status.ptr != text.data() + text.size()) return false;
    item = id;
    return true;
}
std::string format_item(Item item) { return item ? std::to_string(*item) : "-"; }
}

Change equip(Extras old, Slot slot, Item item, const InventorySnapshot& inventory) {
    const auto target = index(slot);
    if (!item) {
        old[target].reset();
        return {old, Rejection::none};
    }
    const auto* row = find(inventory.catalogue, *item);
    if (!row || std::ranges::find(inventory.carried, *item) == inventory.carried.end()) {
        return {old, Rejection::unavailable};
    }
    for (const auto native : inventory.native) {
        const auto result = conflicts(*row, native, inventory.catalogue);
        if (result != Rejection::none) return {old, result};
    }
    const auto result = conflicts(*row, old[1u - target], inventory.catalogue);
    if (result != Rejection::none) return {old, result};
    old[target] = item;
    return {old, Rejection::none};
}

EquipmentChoice choose_equipment(Extras old, std::size_t target, Item item,
                                 const InventorySnapshot& inventory) {
    EquipmentChoice result{inventory.native, old, Rejection::none};
    const auto reject = [&](Rejection reason) { return EquipmentChoice{inventory.native, old, reason}; };
    std::array<Item, 6> all{};
    std::ranges::copy(inventory.native, all.begin());
    std::ranges::copy(old, all.begin() + inventory.native.size());
    if (target >= all.size()) return reject(Rejection::unavailable);
    if (item && std::ranges::find(inventory.carried, *item) == inventory.carried.end()) {
        return reject(Rejection::unavailable);
    }
    const auto source = item ? std::ranges::find(all, item) : all.end();
    if (source == all.end()) all[target] = item;
    else std::swap(*source, all[target]);

    for (std::size_t entry = 0; entry < all.size(); ++entry) {
        if (!all[entry]) continue;
        const auto* row = find(inventory.catalogue, *all[entry]);
        if (!row) return reject(Rejection::unresolved_native);
        for (std::size_t prior = 0; prior < entry; ++prior) {
            const auto reason = conflicts(*row, all[prior], inventory.catalogue);
            if (reason != Rejection::none) return reject(reason);
        }
    }
    std::ranges::copy_n(all.begin(), result.native.size(), result.native.begin());
    std::ranges::copy_n(all.begin() + result.native.size(), result.extras.size(), result.extras.begin());
    return result;
}

Extras reconcile(Extras saved, const InventorySnapshot& inventory) {
    Extras kept{};
    for (const auto slot : order) {
        auto action = equip(kept, slot, saved[index(slot)], inventory);
        if (action.accepted()) kept = action.extras;
    }
    return kept;
}

std::optional<std::uint64_t> added_mass_mg(const Extras& extra, std::span<const Talisman> catalogue) {
    const auto sources = effect_sources(extra, catalogue);
    if (!sources) return std::nullopt;
    std::uint64_t mass = 0;
    for (const auto& source : *sources) mass += source.talisman.weight_mg;
    return mass;
}

std::optional<std::vector<Source>> effect_sources(
    const Extras& extra, std::span<const Talisman> catalogue) {
    std::vector<Source> sources;
    for (const auto slot : order) {
        const auto item = extra[index(slot)];
        if (!item) continue;
        const auto* row = find(catalogue, *item);
        if (!row) return std::nullopt;
        if (!sources.empty() && conflicts(*row, sources.front().talisman.id, catalogue) != Rejection::none) {
            return std::nullopt;
        }
        sources.push_back({slot, *row});
    }
    return sources;
}

Saved load(const std::filesystem::path& root, CharacterKey key, const Native* observed) {
    const auto path = state_path(root, key);
    std::error_code ec;
    const auto length = std::filesystem::file_size(path, ec);
    if (ec == std::errc::no_such_file_or_directory) return {ReadStatus::absent, {}};
    if (ec) return {ReadStatus::io_error, {}};
    if (length > 128) return {ReadStatus::malformed, {}};
    std::ifstream file(path, std::ios::binary);
    if (!file) return {ReadStatus::io_error, {}};
    std::string header, identity, fifth, sixth, extra;
    if (!std::getline(file, header) || !std::getline(file, identity) ||
        !std::getline(file, fifth) || !std::getline(file, sixth) ||
        identity != key_text(key)) return {ReadStatus::malformed, {}};
    Extras out;
    if (!parse_item(fifth, out[0]) || !parse_item(sixth, out[1])) return {ReadStatus::malformed, {}};
    if (header == "ER6 SWAP 1") {
        std::string witness, original;
        Item native_before;
        if (!observed || !std::getline(file, witness) || !std::getline(file, original) ||
            witness.size() != 2 || witness[0] < '0' || witness[0] > '3' ||
            witness[1] < '0' || witness[1] > '1' || !parse_item(original, native_before)) {
            return {ReadStatus::malformed, {}};
        }
        const auto seen = (*observed)[witness[0] - '0'];
        auto& item = out[witness[1] - '0'];
        if (native_before == item) return {ReadStatus::malformed, {}};
        if (seen == item) item = native_before;  // the stock job completed
        else if (seen != native_before) item.reset();  // ambiguous: keep the other slot
    } else if (header != "ER6 1") {
        return {ReadStatus::malformed, {}};
    }
    if (std::getline(file, extra) || !file.eof()) return {ReadStatus::malformed, {}};
    return {ReadStatus::loaded, out};
}

static bool write_record(const std::filesystem::path& root, CharacterKey key, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) return false;
    const auto path = state_path(root, key);
    static std::atomic_uint32_t sequence{0};
    auto temp = path;
    temp += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++sequence);
    const HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const DWORD size = static_cast<DWORD>(data.size());
    const bool stored = WriteFile(file, data.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    const bool moved = stored && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!moved) std::filesystem::remove(temp, ec);
    return moved;
}

bool store(const std::filesystem::path& root, CharacterKey key, const Extras& extra) {
    return write_record(root, key, "ER6 1\n" + key_text(key) + "\n" +
        format_item(extra[0]) + "\n" + format_item(extra[1]) + "\n");
}

bool prepare_swap(const std::filesystem::path& root, CharacterKey key, const Extras& before,
                  Slot extra_slot, std::size_t native_slot, Item native_before) {
    const auto extra = index(extra_slot);
    if (native_slot >= Native{}.size() || native_before == before[extra]) return false;
    return write_record(root, key, "ER6 SWAP 1\n" + key_text(key) + "\n" +
        format_item(before[0]) + "\n" + format_item(before[1]) + "\n" +
        std::to_string(native_slot) + std::to_string(extra) + "\n" + format_item(native_before) + "\n");
}

std::optional<UiTarget> added_focus(UiTarget from, Direction dir) {
    if (from == UiTarget::armor_anchor && dir == Direction::right) return UiTarget::fifth;
    if (from == UiTarget::talisman_anchor && dir == Direction::right) return UiTarget::sixth;
    if (from == UiTarget::ammunition_anchor && dir == Direction::down) return UiTarget::fifth;
    if (from == UiTarget::consumable_anchor && dir == Direction::up) return UiTarget::sixth;
    if (from == UiTarget::fifth && dir == Direction::up) return UiTarget::ammunition_anchor;
    if (from == UiTarget::sixth && dir == Direction::down) return UiTarget::consumable_anchor;
    if (from == UiTarget::fifth && dir == Direction::down) return UiTarget::sixth;
    if (from == UiTarget::sixth && dir == Direction::up) return UiTarget::fifth;
    if (from == UiTarget::fifth && dir == Direction::left) return UiTarget::armor_anchor;
    if (from == UiTarget::sixth && dir == Direction::left) return UiTarget::talisman_anchor;
    return std::nullopt;
}
}

