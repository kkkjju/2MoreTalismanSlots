#pragma once

#include "slots.hpp"

namespace sixslots {

enum class MenuInput { up, down, left, right, confirm, back, remove };
enum class CursorAction { native, keep_focus, focus_native, open_candidates, remove_item };

struct CursorResult {
    CursorAction action;
    std::optional<Slot> slot;
    std::optional<UiTarget> native_target;
};

// Called by the equipment window on a debounced input press. The host supplies
// the stock row anchor and only calls while its page owns input.
class EquipmentCursor {
public:
    [[nodiscard]] CursorResult input(MenuInput button, std::optional<UiTarget> native_focus) noexcept;
    [[nodiscard]] CursorResult hover(std::optional<Slot> target) noexcept;
    [[nodiscard]] CursorResult click(Slot target) noexcept;
    void candidates_closed() noexcept;
    void page_closed() noexcept;
    [[nodiscard]] std::optional<Slot> extra_focus() const noexcept { return extra_; }

private:
    std::optional<Slot> extra_;
    bool candidate_open_{};
};

}
