#include "equipment-cursor.hpp"

namespace sixslots {
namespace {
UiTarget target_for(Slot slot) noexcept {
    return slot == Slot::fifth ? UiTarget::fifth : UiTarget::sixth;
}

std::optional<Direction> direction(MenuInput button) noexcept {
    switch (button) {
        case MenuInput::up: return Direction::up;
        case MenuInput::down: return Direction::down;
        case MenuInput::left: return Direction::left;
        case MenuInput::right: return Direction::right;
        default: return std::nullopt;
    }
}
}

CursorResult EquipmentCursor::input(MenuInput button, std::optional<UiTarget> native_focus) noexcept {
    if (candidate_open_) return {CursorAction::native, {}, {}};
    if (!extra_) {
        const auto movement = direction(button);
        if (native_focus && movement) {
            const auto next = added_focus(*native_focus, *movement);
            if (next == UiTarget::fifth) extra_ = Slot::fifth;
            else if (next == UiTarget::sixth) extra_ = Slot::sixth;
        }
        return {extra_ ? CursorAction::keep_focus : CursorAction::native, extra_, {}};
    }
    if (button == MenuInput::confirm) {
        candidate_open_ = true;
        return {CursorAction::open_candidates, extra_, {}};
    }
    if (button == MenuInput::remove) return {CursorAction::remove_item, extra_, {}};
    if (button == MenuInput::back) {
        extra_.reset();
        return {CursorAction::native, {}, {}};
    }
    const auto requested = direction(button);
    const auto next = requested ? added_focus(target_for(*extra_), *requested) : std::nullopt;
    if (!next) return {CursorAction::keep_focus, extra_, {}};
    if (*next == UiTarget::fifth || *next == UiTarget::sixth) {
        extra_ = *next == UiTarget::fifth ? Slot::fifth : Slot::sixth;
        return {CursorAction::keep_focus, extra_, {}};
    }
    extra_.reset();
    return {CursorAction::focus_native, {}, next};
}

void EquipmentCursor::candidates_closed() noexcept { candidate_open_ = false; }

CursorResult EquipmentCursor::hover(std::optional<Slot> target) noexcept {
    if (candidate_open_) return {CursorAction::native, {}, {}};
    extra_ = target;
    return {target ? CursorAction::keep_focus : CursorAction::native, target, {}};
}

CursorResult EquipmentCursor::click(Slot target) noexcept {
    if (candidate_open_) return {CursorAction::native, {}, {}};
    extra_ = target;
    candidate_open_ = true;
    return {CursorAction::open_candidates, target, {}};
}

void EquipmentCursor::page_closed() noexcept {
    candidate_open_ = false;
    extra_.reset();
}

}
