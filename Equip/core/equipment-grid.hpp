#pragma once

#include "equipment-cursor.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace sixslots::equipment_grid {
inline constexpr std::int32_t fifth_row = 30;
inline constexpr std::int32_t sixth_row = 31;
inline constexpr std::array<std::int32_t, 30> rows{
     0,  1,  2,  3,  4,
     5,  6,  7,  8,  9,
    10, 11, 15, 16, 17,
    12, 13, 18, fifth_row, sixth_row,
    20, 21, 22, 23, 24,
    25, 26, 27, 28, 29,
};

constexpr bool is_direction(MenuInput input) noexcept {
    return input == MenuInput::up || input == MenuInput::down ||
           input == MenuInput::left || input == MenuInput::right;
}

constexpr std::optional<Slot> extra_slot(std::int32_t row) noexcept {
    if (row == fifth_row) return Slot::fifth;
    if (row == sixth_row) return Slot::sixth;
    return {};
}

constexpr std::int32_t target(std::int32_t row, MenuInput input) noexcept {
    for (std::size_t cell = 0; cell < rows.size(); ++cell) {
        if (rows[cell] != row) continue;
        switch (input) {
            case MenuInput::up: return cell >= 5 ? rows[cell - 5] : row;
            case MenuInput::down: return cell + 5 < rows.size() ? rows[cell + 5] : row;
            case MenuInput::left: return cell % 5 ? rows[cell - 1] : row;
            case MenuInput::right: return cell % 5 < 4 ? rows[cell + 1] : row;
            default: return row;
        }
    }
    return row;
}

static_assert(target(11, MenuInput::down) == 13);
static_assert(target(10, MenuInput::down) == 12);
static_assert(target(17, MenuInput::down) == sixth_row);
static_assert(target(16, MenuInput::down) == fifth_row);
static_assert(target(fifth_row, MenuInput::left) == 18);
static_assert(target(fifth_row, MenuInput::right) == sixth_row);
static_assert(target(sixth_row, MenuInput::down) == 24);
static_assert(target(24, MenuInput::up) == sixth_row);
static_assert(target(9, MenuInput::down) == 17);
}
