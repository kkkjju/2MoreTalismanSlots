#pragma once
namespace sixslots {
struct CancelGuard {
    void* closed{};
    void cancel(void* dialog) noexcept { closed=dialog; }
    bool blocked(void* dialog) const noexcept { return dialog && closed==dialog; }
    void grid_ready() noexcept { closed=nullptr; }
};
}
