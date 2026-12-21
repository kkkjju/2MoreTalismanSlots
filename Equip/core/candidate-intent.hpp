#pragma once
#include <cstdint>
#include <optional>

namespace sixslots {
// The stock job can be constructed as the borrowed tab opens or closes.
// Require a distinct press in this list, after the opener has been released.
struct CandidateIntent {
    void* page{};
    unsigned tab{};
    bool released{};
    std::uint64_t valid_until{};

    void sample(void* current, unsigned slot, std::uint64_t now, bool ready,
                bool down, bool back) noexcept {
        if (!current || !slot || slot > 6 || !ready || back) { *this = {}; return; }
        if (page != current || tab != slot) *this = {current, slot};
        if (!down) released = true;
        else if (released) {
            released = false;
            valid_until = now + 120; // allow a short delay in the game's input queue
        }
    }
    bool take(void* current, unsigned slot, std::uint64_t now) noexcept {
        bool ok = current && page == current && tab == slot && valid_until && now <= valid_until;
        valid_until = 0;
        return ok;
    }
};

// Restore focus if the native list sets its backing row after the first refresh.
// Stop as soon as the user takes control, even during loading retries.
struct OpeningSelection {
    std::optional<std::int32_t> expected{};
    std::uint64_t until{};
    void track(std::int32_t row, std::uint64_t now) noexcept {
        if (!expected) until = now + 500;
        expected = row;
    }
    bool repair(std::int32_t current, std::uint64_t now, bool manual) noexcept {
        if (manual || now >= until) expected.reset();
        return expected && current >= 0 && current != *expected;
    }
};
}
