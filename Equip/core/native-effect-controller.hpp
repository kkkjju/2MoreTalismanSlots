#pragma once

#include "slots.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace sixslots {

// Layout for the pinned MSVC x64 equipment controller. This object is owned by
// the mod and must never be delivered to a game destructor or stored in a
// native player controller field.
class NativeEffectController {
public:
    using Method = void (*)();
    using Methods = std::array<Method, 12>;
    using StockOwns = bool (*)(void*, std::int32_t) noexcept;

    struct Owner {
        void* player;
        void* manager;
        void* player_data;
        bool operator==(const Owner&) const = default;
    };

    struct Native {
        Method* table{};
        void* player{};
        void* manager{};
        std::int32_t* applied{};
        std::uint32_t count{};
        std::uint32_t padding{};
        void* player_data{};
    };

    NativeEffectController() = default;
    NativeEffectController(const NativeEffectController&) = delete;
    NativeEffectController& operator=(const NativeEffectController&) = delete;

    bool bind(Owner owner, const Methods& methods, StockOwns stock_owns) noexcept;
    bool publish(Owner live, const Extras& desired) noexcept;
    bool clear(Owner live) noexcept;
    [[nodiscard]] bool owns_effect(Owner live, std::int32_t effect) noexcept;
    void abandon() noexcept;

private:
    static_assert(sizeof(Native) == 0x30);
    static_assert(offsetof(Native, applied) == 0x18);
    static_assert(offsetof(Native, player_data) == 0x28);

    static std::int32_t desired_item(Native* native, unsigned slot) noexcept;
    static std::int32_t resolve_effect(Native* native, std::int32_t item, unsigned index) noexcept;
    static void detach_item(Native* native, unsigned slot, unsigned char mode) noexcept;
    bool supplies_effect(const std::array<std::int32_t, 2>& items, std::int32_t effect) noexcept;
    static constexpr std::int32_t empty = -1;
    static constexpr std::size_t update_index = 0x10 / 8;
    static constexpr std::size_t detach_index = 0x28 / 8;
    static constexpr std::size_t effect_index = 0x38 / 8;
    static constexpr std::size_t getter_index = 0x40 / 8;
    static_assert(sizeof(Method) == 8);
    Native native_;
    Methods vtable_;
    using Detach = void (*)(Native*, unsigned, unsigned char);
    using Resolve = std::int32_t (*)(Native*, std::int32_t, unsigned);
    Detach stock_detach_{};
    Resolve stock_resolve_{};
    StockOwns stock_owns_{};
    bool detaching_{};
    std::array<std::int32_t, 2> desired_{empty, empty};
    std::array<std::int32_t, 2> applied_{empty, empty};
};

}
