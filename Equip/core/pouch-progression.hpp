#pragma once
#include "equipment-grid.hpp"
#include <algorithm>
#include <optional>
#include <cstdint>

namespace sixslots::pouch_progression {
inline constexpr std::uint32_t trina_pouch_id = 4'466'608;
inline constexpr std::uint32_t ansbach_pouch_id = 4'466'609;

static_assert(trina_pouch_id <= 0xFFFFFF && ansbach_pouch_id <= 0xFFFFFF);

struct Status {
    unsigned native{};
    bool trina{};
    bool ansbach{};
    bool fixed_six{};
    constexpr bool operator==(const Status&) const = default;
    constexpr unsigned dlc() const noexcept { return unsigned(trina) + unsigned(ansbach); }
    constexpr unsigned available() const noexcept { return fixed_six ? 6u : 1 + native + dlc(); }
};

inline constexpr Status fixed_slots{0u, false, false, true};

constexpr unsigned native_capacity(unsigned stock, unsigned dlc, bool player, bool fixed_six) noexcept {
    if (!player) return stock;
    if (fixed_six) return 4u;
    return dlc ? std::min(stock + dlc, 4u) : stock;
}

constexpr std::optional<Status> status_from_game(unsigned native, unsigned trina, unsigned ansbach) noexcept {
    if (native > 3 || trina > 1 || ansbach > 1) return {};
    return Status{native, trina == 1, ansbach == 1};
}

constexpr bool row_available(int row, unsigned available) noexcept {
    if (row >= 15 && row <= 18) return unsigned(row - 14) <= available;
    if (row == equipment_grid::fifth_row) return available >= 5;
    if (row == equipment_grid::sixth_row) return available >= 6;
    return true;
}

constexpr int grid_target(int start, MenuInput input, unsigned available) noexcept {
    auto current = start;
    for (;;) {
        const auto next = equipment_grid::target(current, input);
        if (next == current) return start;
        if (row_available(next, available)) return next;
        current = next;
    }
}

// The base game already handles moves wholly inside its own available tabs.
constexpr std::optional<unsigned> shoulder_target(unsigned slot, bool right, unsigned available) noexcept {
    if (slot == 4 && right && available >= 5) return 5;
    if (slot == 1 && !right && available >= 5) return available;
    if (slot == 5 && available >= 5) return right ? (available == 6 ? 6u : 1u) : 4u;
    if (slot == 6 && available == 6) return right ? 1u : 5u;
    return {};
}

constexpr Extras mask_locked(Extras saved, unsigned available) noexcept {
    if (available < 6) saved[1].reset();
    if (available < 5) saved[0].reset();
    return saved;
}

constexpr Extras preserve_dormant(Extras equipped, const Extras& previous, unsigned available) noexcept {
    if (available < 6) equipped[1] = previous[1];
    if (available < 5) equipped[0] = previous[0];
    return equipped;
}
}
