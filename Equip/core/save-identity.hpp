#pragma once

#include "slots.hpp"
#include <istream>
#include <string_view>

namespace sixslots {
// This profile applies to the unencrypted PC BND4 save container. A display
// name must match exactly one preview and be present in that character block.
[[nodiscard]] std::optional<CharacterKey> identify_saved_character(
    std::istream& file, std::uint64_t expected_account, std::u16string_view active_name);
}
