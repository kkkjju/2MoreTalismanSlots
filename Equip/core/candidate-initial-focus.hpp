#pragma once

#include <cstdint>

namespace sixslots {

// A candidate view may accept inputs before its item rows have been populated.
// Only initialization is retried; normal cursor movement belongs to the game.
struct CandidateInitialFocus {
    bool pending{};
    std::uint64_t retry_at{};
    std::uint64_t deadline{};

    void start() noexcept { *this = {true, 0, 0}; }
    void cancel() noexcept { *this = {}; }

    template<class Select>
    void when_ready(std::uint64_t now, Select select) {
        if (!pending || now < retry_at) return;
        if (deadline && now >= deadline) { cancel(); return; }
        if (select()) { cancel(); return; }
        if (!deadline) deadline = now + 1000;
        retry_at = now + 40;
    }
};

}
