#include "native-effect-controller.hpp"
#include <algorithm>
#include <limits>
#include <type_traits>

namespace sixslots {

bool NativeEffectController::bind(Owner owner, const Methods& methods, StockOwns stock_owns) noexcept {
    if (native_.table || !owner.player || !owner.manager || !owner.player_data || !stock_owns ||
        std::ranges::find(methods, nullptr) != methods.end()) return false;
    vtable_ = methods;
    stock_detach_ = reinterpret_cast<Detach>(methods[detach_index]);
    stock_resolve_ = reinterpret_cast<Resolve>(methods[effect_index]);
    stock_owns_ = stock_owns;
    vtable_[detach_index] = reinterpret_cast<Method>(&detach_item);
    vtable_[effect_index] = reinterpret_cast<Method>(&resolve_effect);
    vtable_[getter_index] = reinterpret_cast<Method>(&desired_item);
    native_ = {
        vtable_.data(), owner.player, owner.manager, applied_.data(),
        static_cast<std::uint32_t>(applied_.size()), 0, owner.player_data,
    };
    return true;
}

bool NativeEffectController::publish(Owner live, const Extras& desired) noexcept {
    if (!native_.table || live != Owner{native_.player, native_.manager, native_.player_data}) return false;
    std::array<std::int32_t, 2> ids{empty, empty};
    for (std::size_t index = 0; index < ids.size(); ++index) {
        if (!desired[index]) continue;
        if (*desired[index] > static_cast<ItemId>(std::numeric_limits<std::int32_t>::max())) return false;
        ids[index] = static_cast<std::int32_t>(*desired[index]);
    }
    // Moving the same two sources between the added positions does not
    // remove, duplicate or restart their already-applied native effects.
    if (ids[0] == applied_[1] && ids[1] == applied_[0]) {
        applied_ = desired_ = ids;
        return true;
    }
    desired_ = ids;
    const auto update = reinterpret_cast<void (*)(Native*)>(vtable_[update_index]);
    update(&native_);
    return applied_ == desired_;
}

bool NativeEffectController::clear(Owner live) noexcept {
    if (!publish(live, {})) return false;
    abandon();
    return true;
}

bool NativeEffectController::owns_effect(Owner live, std::int32_t effect) noexcept {
    return native_.table && live == Owner{native_.player, native_.manager, native_.player_data} &&
        effect > 0 && supplies_effect(applied_, effect);
}

void NativeEffectController::abandon() noexcept {
    native_ = {};
    desired_.fill(empty);
    applied_.fill(empty);
}

std::int32_t NativeEffectController::desired_item(Native* native, unsigned slot) noexcept {
    static_assert(std::is_standard_layout_v<NativeEffectController>);
    static_assert(offsetof(NativeEffectController, native_) == 0);
    const auto* self = reinterpret_cast<NativeEffectController*>(native);
    return slot < self->desired_.size() ? self->desired_[slot] : empty;
}

std::int32_t NativeEffectController::resolve_effect(Native* native, std::int32_t item, unsigned index) noexcept {
    auto* self = reinterpret_cast<NativeEffectController*>(native);
    const auto effect = self->stock_resolve_(native, item, index);
    if (!self->detaching_ || effect <= 0) return effect;
    if (self->stock_owns_(native->player, effect) || self->supplies_effect(self->desired_, effect)) return empty;
    return effect;
}

bool NativeEffectController::supplies_effect(const std::array<std::int32_t, 2>& items, std::int32_t effect) noexcept {
    for (const auto item : items) {
        if (item == empty) continue;
        for (unsigned candidate_index = 0; candidate_index < 5; ++candidate_index) {
            if (stock_resolve_(&native_, item, candidate_index) == effect) return true;
        }
    }
    return false;
}

void NativeEffectController::detach_item(Native* native, unsigned slot, unsigned char mode) noexcept {
    auto* self = reinterpret_cast<NativeEffectController*>(native);
    const auto previous = self->detaching_;
    self->detaching_ = true;
    self->stock_detach_(native, slot, mode);
    self->detaching_ = previous;
}

}
