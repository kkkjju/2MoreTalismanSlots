#include "../core/cancel.hpp"
#include "../core/candidate-intent.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>
#include "../core/equipment-grid.hpp"
#include "../core/grid-icon-state.hpp"
#include "../core/candidate-initial-focus.hpp"
#include "../core/native-effect-controller.hpp"
#include "../core/native-inventory.hpp"
#include "../core/save-identity.hpp"
#include "../core/pouch-progression.hpp"

namespace {
static_assert(sizeof(void*) == 8);

using Frame = void (*)(void*, float, unsigned char*);
// MSVC passes the MenuJob reference-pointer return in caller storage, followed
// by the addresses of the two non-trivial value arguments and the dialog.
using OpenCandidateJob = void* (*)(void*, void*, void*, void*, void*);
constexpr std::uint32_t kTimeStamp = 0x6AABF7E7;
constexpr std::uint32_t kImageSize = 0x5DFD600;
constexpr std::uintptr_t kEquipDialogFrame = 0x8DE950;
constexpr std::uintptr_t kEquipDialogVtableFrame = 0x2AF2B18 + 0x10;
constexpr std::uintptr_t kStayStepUpdate = 0xAEA700;
constexpr std::uintptr_t kStayStepVtableUpdate = 0x2B616D8 + 0x10;
constexpr std::uintptr_t kCandidateJob = 0x804730;
constexpr std::uintptr_t kCandidateVtableJob = 0x2AC1A10 + 0x10;
constexpr std::uintptr_t kCandidateFrame = 0x746870;
constexpr std::uintptr_t kCandidateFrameEntry = 0x2AF3F10 + 0x10;
constexpr std::uintptr_t kCandidateDialogTable = 0x2AF3F10;
constexpr std::uintptr_t kCandidateTabView = 0xC80;
constexpr std::uintptr_t kCompactTabTable = 0x2AF37F0;
constexpr std::uintptr_t kFullTabTable = 0x2AF3B10;
constexpr std::uintptr_t kNativeRowIndex = 0xD4;
constexpr std::uintptr_t kGridSlotTitle = 0xE1D8;
constexpr std::uintptr_t kGridItemName = 0xE238;
constexpr std::uintptr_t kOpenStockCandidate = 0x8DE800;
constexpr std::uintptr_t kGameDataMan = 0x3D64FB8;
constexpr std::uintptr_t kPlayerData = 0x08;
constexpr std::uintptr_t kEquippedAccessories = 0x2B0 + 0x6C + 0x7C + 17 * 4;
constexpr std::uintptr_t kDialogRowIndex = 0xA38 + kNativeRowIndex;
constexpr std::uintptr_t kDialogRows = 0x2550;
constexpr std::uintptr_t kRowStride = 0x58;
constexpr std::uintptr_t kMovieContext = 0x120;
constexpr std::uintptr_t kSceneProxyTable = 0x2A99BE0;
constexpr std::array<const char*, 2> kSlotPaths{
    "ItemList/BackItemList/ExtraTalisman_5",
    "ItemList/BackItemList/ExtraTalisman_6",
};
constexpr std::array<const char*, 2> kCursorPaths{
    "ItemList/ItemList/ExtraFocus_5",
    "ItemList/ItemList/ExtraFocus_6",
};
constexpr std::array<const char*, 2> kIconPaths{
    "ItemList/ItemList/ExtraIcon_5",
    "ItemList/ItemList/ExtraIcon_6",
};
constexpr std::array<const char*, 2> kIconImagePaths{
    "ItemList/ItemList/ExtraIcon_5/IconImage",
    "ItemList/ItemList/ExtraIcon_6/IconImage",
};
constexpr std::uintptr_t kEquippedMarkTable = 0x29E78C0;
constexpr std::uintptr_t kEquippedMarkPaint = 0x84FB00;
constexpr std::uintptr_t kNextItemPartTable = 0x2AA58C8;
constexpr std::uintptr_t kMenuSoundDispatch = 0x816200;

std::uintptr_t game_base;
Frame original_frame;
Frame original_candidate_frame;
using RefreshCandidateTab = void (*)(void*);
RefreshCandidateTab original_compact_tab_refresh;
RefreshCandidateTab original_full_tab_refresh;
using StayUpdate = void (*)(void*, void*);
StayUpdate original_stay_update;
OpenCandidateJob original_candidate;
using PaintEquipped = void* (*)(void*, void*);
PaintEquipped original_equipped_mark;
using MenuActionPressed = bool (*)(void*, void*);
MenuActionPressed original_menu_action_pressed;
HANDLE log_file = INVALID_HANDLE_VALUE;
SRWLOCK log_lock = SRWLOCK_INIT;
SRWLOCK weight_lock = SRWLOCK_INIT;
bool focus_trial{};
bool candidate_trial{};
bool extra_trial{};
bool cross_swap_trial{};
bool trace_candidate_shoulders{};
bool candidate_auto_return{};
bool candidate_shoulder_navigation{};
std::filesystem::path test_state_root;
bool fixed_six_slots{};
std::atomic<DWORD> last_equipment_thread{};
std::atomic<std::uint64_t> last_equipment_tick{};

struct MenuSound {
    std::int32_t id, priority, kind, reserved;
    const void* name;
};
static_assert(sizeof(MenuSound) == 0x18);
using PlayMenuSound = void (*)(const MenuSound*);

template <class T>
bool read(std::uintptr_t location, T& out) noexcept {
    SIZE_T count = 0;
    return location >= 0x10000 &&
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(location), &out, sizeof out, &count) &&
        count == sizeof out;
}

template <std::size_t N>
bool matches(std::uintptr_t location, const std::array<std::uint8_t, N>& expected) noexcept {
    std::array<std::uint8_t, N> observed{};
    return read(location, observed) && observed == expected;
}

void output(const char* text, DWORD size) noexcept {
    if (log_file == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(log_file, text, size, &written, nullptr);
}

template <std::size_t N>
void output(const char (&text)[N]) noexcept {
    output(text, static_cast<DWORD>(N - 1));
}

enum class EquipmentSound { equip, remove, tab, grid_move };

void play_equipment_sound(EquipmentSound action) noexcept {
    constexpr std::array<std::uint8_t, 12> entry{
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x83, 0x39, 0x00, 0x48, 0x8B, 0xD9,
    };
    if (!matches(game_base + kMenuSoundDispatch, entry)) return;

    // These descriptors were observed on a stock talisman confirmation,
    // stock grid removal, talisman tab navigation, and grid cursor movement.
    const auto cue = [action] {
        switch (action) {
        case EquipmentSound::equip: return std::pair{40400, std::uintptr_t{0x2AD2FE0}};
        case EquipmentSound::remove: return std::pair{40700, std::uintptr_t{0x2AAC550}};
        case EquipmentSound::tab: return std::pair{500, std::uintptr_t{0x2A96710}};
        case EquipmentSound::grid_move: return std::pair{0, std::uintptr_t{0x2A96700}};
        }
        return std::pair{0, std::uintptr_t{0}};
    }();
    if (!cue.second) return;
    const MenuSound request{cue.first, 0, 1, 0, reinterpret_cast<const void*>(game_base + cue.second)};
    reinterpret_cast<PlayMenuSound>(game_base + kMenuSoundDispatch)(&request);
    if (log_file == INVALID_HANDLE_VALUE) return;
    char line[64]{};
    const auto length = std::snprintf(line, sizeof line, "Equipment audio: stock cue %d requested.\r\n", cue.first);
    if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
}

struct Observed {
    std::int32_t row{-1};
    std::int32_t slot{-1};
    std::array<std::uint32_t, 4> talismans{};
    bool items_valid{};
    bool operator==(const Observed&) const = default;
};

Observed observe(void* dialog) noexcept;
bool stock_menu_busy(void* dialog) noexcept;
unsigned available_slots() noexcept;
bool supplemental_unlocked(sixslots::Slot slot) noexcept;
bool change_trial_slot(sixslots::Slot slot, sixslots::Item item, bool persist = true) noexcept;
void restore_trial_slots(bool from_world = false) noexcept;
void finish_native_swap() noexcept;
void debounce_candidate_confirmation(void* dialog, bool committed) noexcept;
sixslots::Extras visible_items() noexcept;
std::optional<sixslots::Talisman> accessory_data(sixslots::ItemId item) noexcept;
std::optional<std::uint16_t> accessory_icon(sixslots::ItemId item) noexcept;

using ResolveClip = void* (*)(void*, void*, const char*, ...);
using ClipExists = bool (*)(void*);
using ReleaseValue = void (*)(void*);
using SetVisible = void (*)(void*, unsigned char);
using GetMember = void* (*)(void*, void*, const char* const*);
using SetMember = bool (*)(void*, void*, const char*, const void*, bool);

bool number_member(void* value, const char* name, double& number) noexcept {
    alignas(16) std::byte result[0x30]{};
    constexpr std::array<std::uint8_t, 6> signature{0x48, 0x89, 0x54, 0x24, 0x10, 0x53};
    if (!matches(game_base + 0xD82DE0, signature)) return false;
    const auto get_member = reinterpret_cast<GetMember>(game_base + 0xD82DE0);
    if (get_member(value, result, &name) != result) return false;
    std::uint32_t type{};
    std::memcpy(&type, result + 0x20, sizeof type);
    bool numeric = true;
    switch (type & 0x8F) {
        case 3: {
            std::int32_t integer{};
            std::memcpy(&integer, result + 0x28, sizeof integer);
            number = integer;
            break;
        }
        case 4: {
            std::uint32_t integer{};
            std::memcpy(&integer, result + 0x28, sizeof integer);
            number = integer;
            break;
        }
        case 5:
            std::memcpy(&number, result + 0x28, sizeof number);
            break;
        default:
            numeric = false;
    }
    reinterpret_cast<ReleaseValue>(game_base + 0xD82CF0)(result);
    return numeric && std::isfinite(number);
}

struct GridPoint { double x, y; };

std::optional<GridPoint> client_mouse_position() noexcept {
    const auto window = GetForegroundWindow();
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    RECT client{};
    POINT cursor{};
    if (pid != GetCurrentProcessId() || !GetClientRect(window, &client) ||
        !GetCursorPos(&cursor) || !ScreenToClient(window, &cursor)) return {};
    const double width = client.right - client.left;
    const double height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return {};
    constexpr double stage_width = 1920.0;
    constexpr double stage_height = 1080.0;
    const auto scale = std::min(width / stage_width, height / stage_height);
    return GridPoint{(cursor.x - width / 2.0) / scale + stage_width / 2.0,
                     (cursor.y - height / 2.0) / scale + stage_height / 2.0};
}

struct MouseGridTarget {
    std::optional<sixslots::Slot> extra;
    std::int32_t stock_row{-1};
};

MouseGridTarget mouse_grid_target() noexcept {
    const auto point = client_mouse_position();
    if (!point) return {};

    constexpr std::array column_centers{175.65, 295.30, 414.95, 534.60, 654.35};
    constexpr std::array row_centers{247.95, 374.05, 500.15, 626.30, 752.40, 878.50};
    const auto within_cell = [](double center, double coordinate) {
        return std::abs(coordinate - center) <= 55.5;
    };
    const auto column = std::ranges::find_if(column_centers, [&](double x) { return within_cell(x, point->x); });
    const auto row = std::ranges::find_if(row_centers, [&](double y) { return within_cell(y, point->y); });
    if (column == column_centers.end() || row == row_centers.end()) return {};
    const auto cell = static_cast<std::size_t>((row - row_centers.begin()) * 5 + (column - column_centers.begin()));
    const auto native_row = sixslots::equipment_grid::rows[cell];
    const auto extra = sixslots::equipment_grid::extra_slot(native_row);
    return {extra, extra ? -1 : native_row};
}

struct CursorOpacity {
    const char* member{};
    double original{};
};

bool set_display_alpha(void* value, const char* member, double alpha) noexcept {
    constexpr std::uint32_t display_object = 0x0A;
    auto* address = static_cast<std::byte*>(value);
    std::uint32_t flags{};
    std::uintptr_t object{}, table{}, setter{}, payload{};
    if (!read(reinterpret_cast<std::uintptr_t>(address + 0x20), flags) ||
        (flags & 0x8F) != display_object ||
        !read(reinterpret_cast<std::uintptr_t>(address + 0x18), object) ||
        !read(reinterpret_cast<std::uintptr_t>(address + 0x28), payload) || !payload ||
        !read(object, table) || !read(table + 0x28, setter) ||
        setter < game_base + 0x1000 || setter >= game_base + 0x29B0000) return false;
    alignas(16) std::byte property[0x30]{};
    constexpr std::uint32_t number_type = 5;
    std::memcpy(property + 0x20, &number_type, sizeof number_type);
    std::memcpy(property + 0x28, &alpha, sizeof alpha);
    return reinterpret_cast<SetMember>(setter)(
        reinterpret_cast<void*>(object), reinterpret_cast<void*>(payload), member, property, true);
}

bool set_cursor_opacity(void* value, CursorOpacity& opacity, bool restore) noexcept {
    if (!restore) {
        for (const auto name : {"alpha", "_alpha"}) {
            if (number_member(value, name, opacity.original)) {
                opacity.member = name;
                break;
            }
        }
    }
    if (!opacity.member) return false;
    const bool ok = set_display_alpha(value, opacity.member, restore ? opacity.original : 0.0);
    if (!ok || restore) opacity = {};
    return ok;
}

bool set_movie_frame(void* scene, const char* frame) noexcept {
    constexpr std::array<std::uint8_t, 10> entry{0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x83, 0xEC, 0x28, 0x48};
    if (!matches(game_base + 0x74ACE0, entry)) return false;
    __try {
        reinterpret_cast<void (*)(void*, const char*)>(game_base + 0x74ACE0)(&scene, frame);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool inspect_clip(void* root, const char* name, std::optional<bool> visible,
                  std::optional<std::uint16_t> icon = {}, CursorOpacity* opacity = nullptr,
                  bool restore_opacity = false) noexcept {
    alignas(16) std::byte storage[0x60]{};
    bool constructed = false;
    bool found = false;
    __try {
        const auto resolve = reinterpret_cast<ResolveClip>(game_base + 0x74B5F0);
        const auto exists = reinterpret_cast<ClipExists>(game_base + 0x734450);
        constructed = resolve(root, storage, name) == storage;
        found = constructed && exists(storage);
        if (found && icon) {
            alignas(16) std::byte descriptor[0x40]{};
            constexpr std::array<std::uint8_t, 8> builder_entry{0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83};
            constexpr std::array<std::uint8_t, 8> apply_entry{0x40, 0x55, 0x56, 0x57, 0x48, 0x8D, 0xAC, 0x24};
            const auto build = reinterpret_cast<void* (*)(void*, std::int32_t)>(game_base + 0x73E6E0);
            const auto apply = reinterpret_cast<void (*)(void*, const void*)>(game_base + 0x74CFC0);
            std::int32_t encoded{};
            std::uint32_t value_type{};
            std::memcpy(&value_type, storage + 0x48, sizeof value_type);
            found = (value_type & 0x8F) == 0x0A &&
                matches(game_base + 0x73E6E0, builder_entry) && matches(game_base + 0x74CFC0, apply_entry) &&
                build(descriptor, *icon) == descriptor;
            std::memcpy(&encoded, descriptor + 0x3C, sizeof encoded);
            found = found && encoded == *icon;
            if (found) {
                apply(storage, descriptor);
                reinterpret_cast<SetVisible>(game_base + 0x734640)(storage, 1);
            }
        }
        if (visible && found) {
            reinterpret_cast<SetVisible>(game_base + 0x734640)(storage, static_cast<unsigned char>(*visible));
        }
        if (found && opacity) found = set_cursor_opacity(storage + 0x28, *opacity, restore_opacity);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        found = false;
    }
    if (constructed) {
        __try {
            reinterpret_cast<ReleaseValue>(game_base + 0xD82CF0)(storage + 0x28);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            found = false;
        }
    }
    return found;
}

using MenuText = std::array<wchar_t, 128>;

struct FocusTrial {
    sixslots::EquipmentCursor cursor;
    void* page{};
    WORD previous{};
    std::optional<sixslots::Slot> highlighted;
    std::uint64_t last_frame{};
    std::uint64_t retry_grid_clips_at{};
    bool resolved{};
    bool mouse_down{};
    std::optional<POINT> mouse_position;
    std::int32_t hidden_native_row{-1};
    bool grid_exit_sound{};
    std::array<CursorOpacity, 30> stock_cursor_opacity;
    std::optional<sixslots::Slot> grid_title_slot;
    sixslots::Item grid_title_item;
    std::int32_t grid_title_stock_row{-1};
    MenuText grid_slot_text{};
    MenuText grid_item_text{};
    std::array<sixslots::GridIconState, 2> grid_icons{};
    bool refresh_icons{};
    WORD repeat_direction{};
    std::uint64_t repeat_at{};
    bool grid_mouse_handoff{};
    void* candidate_page{};
    std::uint64_t open_requested{};
    std::optional<sixslots::Slot> requested_slot;
    void* confirming_page{};
    std::uint64_t confirmed_at{};
    sixslots::CancelGuard cancel_guard{};
    sixslots::CandidateIntent intent{};
    sixslots::OpeningSelection opening{};
    std::optional<POINT> list_mouse{};
    WORD candidate_buttons{};
    WORD handled_candidate_shoulders{};
    std::array<std::uint64_t, 2> candidate_shoulder_repeat_at{};
    sixslots::CandidateInitialFocus candidate_initial_focus;
    bool close_after_commit{};
    bool dispatched_menu_back{};
    std::optional<unsigned> shoulder_destination;
    std::uint64_t title_checked_at{};
};

thread_local FocusTrial focus;
thread_local void* equipment_candidate_input{};
thread_local void* cancelled_candidate_frame{};
thread_local WORD observed_candidate_shoulder{};
struct ShoulderInputFrame {
    void* dialog{};
    unsigned tab{};
    WORD held{};
    WORD handled_before_frame{};
    std::uint64_t now{};
    std::array<std::uint64_t, 2> repeat_at{};
};
thread_local ShoulderInputFrame shoulder_input{};
constexpr std::uint64_t candidate_initial_repeat_delay = 300;
constexpr std::uint64_t candidate_repeat_interval = 95;

void read_wide_text(std::uintptr_t source, MenuText& label) noexcept {
    for (std::size_t i = 0; i + 1 < label.size(); ++i) {
        if (!read(source + i * sizeof(wchar_t), label[i]) || !label[i]) break;
    }
}

bool read_menu_text(std::uintptr_t field, MenuText& label) noexcept {
    alignas(16) std::byte result[0x30]{};
    std::uintptr_t object{}, table{}, getter{};
    if (!read(field, object) || !read(object, table) ||
        table < game_base + 0x29B0000 || table >= game_base + 0x3400000 ||
        !read(table + 8, getter) || getter < game_base + 0x1000 || getter >= game_base + 0x29B0000) return false;
    const char* name = "text";
    __try {
        const auto get_value = reinterpret_cast<void* (*)(void*)>(getter);
        auto* value = get_value(reinterpret_cast<void*>(object));
        if (!value) return false;
        const auto get_member = reinterpret_cast<GetMember>(game_base + 0xD82DE0);
        if (get_member(value, result, &name) != result) return false;
        std::uint32_t type{};
        std::uintptr_t string{};
        std::memcpy(&type, result + 0x20, sizeof type);
        std::memcpy(&string, result + 0x28, sizeof string);
        if ((type & 0x40) && !read(string, string)) string = 0;
        const auto kind = type & 0x8F;
        if (string && kind == 6) {
            std::array<char, 384> utf8{};
            std::size_t length = 0;
            while (length < utf8.size() && read(string + length, utf8[length]) && utf8[length]) ++length;
            if (length && length < utf8.size() && !utf8[length]) {
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), -1,
                    label.data(), static_cast<int>(label.size()));
            }
        } else if (string && kind == 7) {
            read_wide_text(string, label);
        }
        reinterpret_cast<ReleaseValue>(game_base + 0xD82CF0)(result);
        return kind == 6 || kind == 7;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool retitle_candidate_field(std::uintptr_t field, wchar_t slot) noexcept {
    // Retain the localized label on the game's own TextField.
    MenuText label{};
    if (!read_menu_text(field, label)) return false;
    __try {
        const std::wstring_view title(label.data());
        if (!title.empty() && title.back() >= L'1' && title.back() <= L'6' && title.back() != slot &&
            (title.substr(0, title.size() - 1) == L"탈리스만 " || title.substr(0, title.size() - 1) == L"Talisman ")) {
            label[title.size() - 1] = slot;
            reinterpret_cast<void (*)(void*, const wchar_t*)>(game_base + 0x74B300)(
                reinterpret_cast<void*>(field), label.data());
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

void update_candidate_title(void* dialog, unsigned slot) noexcept {
    std::uintptr_t view{}, table{};
    if (!read(reinterpret_cast<std::uintptr_t>(dialog) + kCandidateTabView, view) || !read(view, table)) return;
    const auto digit = static_cast<wchar_t>(L'0' + slot);
    bool updated = false;
    if (table == game_base + kCompactTabTable) {
        updated = retitle_candidate_field(view + 0x1010, digit);
    } else if (table == game_base + kFullTabTable) {
        const bool first = retitle_candidate_field(view + 0xD8, digit);
        const bool second = retitle_candidate_field(view + 0x138, digit);
        updated = first || second;
    }
    if (updated) output("Candidate title: updated without changing the dialog.\r\n");
}

void restore_supplemental_tab_title(void* view) noexcept {
    if (!focus.candidate_page || !focus.requested_slot) return;
    std::uintptr_t current_view{};
    if (!read(reinterpret_cast<std::uintptr_t>(focus.candidate_page) + kCandidateTabView, current_view) ||
        current_view != reinterpret_cast<std::uintptr_t>(view)) return;
    update_candidate_title(focus.candidate_page, *focus.requested_slot == sixslots::Slot::fifth ? 5u : 6u);
}

void refresh_compact_tab(void* view) noexcept {
    original_compact_tab_refresh(view);
    restore_supplemental_tab_title(view);
}

void refresh_full_tab(void* view) noexcept {
    original_full_tab_refresh(view);
    restore_supplemental_tab_title(view);
}

unsigned stock_talisman_tab(void* dialog) noexcept {
    std::uintptr_t view{}, table{}, rows{};
    if (!dialog || !read(reinterpret_cast<std::uintptr_t>(dialog) + kCandidateTabView, view) ||
        !read(view, table) || !read(view + 0x10, rows) || !rows) return 0;
    // Both stock tab layouts resolve the active equipment row from their own
    // selection index. The grid behind the candidate list can still point to
    // the row from which the player originally opened the list.
    std::uintptr_t selection{};
    if (table == game_base + kCompactTabTable) selection = 0x78;
    else if (table == game_base + kFullTabTable) selection = 0x190;
    else return 0;
    std::int32_t row{}, slot{};
    if (!read(view + selection + kNativeRowIndex, row) || row < 0 || row >= 30) return 0;
    rows = (rows + 7) & ~std::uintptr_t{7};
    if (!read(rows + static_cast<std::uintptr_t>(row) * kRowStride + 4, slot) || slot < 17 || slot > 20) return 0;
    return static_cast<unsigned>(slot - 16);
}

unsigned active_talisman_tab(void* dialog) noexcept {
    if (focus.candidate_page == dialog && focus.requested_slot) {
        return *focus.requested_slot == sixslots::Slot::fifth ? 5u : 6u;
    }
    return stock_talisman_tab(dialog);
}

std::optional<unsigned> shoulder_destination(unsigned slot, bool right) noexcept {
    return sixslots::pouch_progression::shoulder_target(slot, right, available_slots());
}

bool menu_action_pressed(void* binding, void* input) noexcept {
    constexpr std::uint32_t candidate_back = 0x25;
    const bool pressed = original_menu_action_pressed(binding, input);
    std::uint32_t action{};
    if ((!observed_candidate_shoulder && !shoulder_input.dialog && !equipment_candidate_input) ||
        !read(reinterpret_cast<std::uintptr_t>(binding) + 8, action)) return pressed;
    if (pressed && observed_candidate_shoulder) {
        char line[100]{};
        const int length = std::snprintf(line, sizeof line, "Candidate shoulder: button=%04X action=%02X\r\n",
            static_cast<unsigned>(observed_candidate_shoulder), static_cast<unsigned>(action));
        if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
    }
    if (shoulder_input.dialog) {
        if (pressed && action == candidate_back && shoulder_input.tab >= 5 && !focus.close_after_commit)
            focus.cancel_guard.cancel(shoulder_input.dialog);
        if (focus.cancel_guard.blocked(shoulder_input.dialog) && (action == 0x27 || action == 0x28)) return false;
        constexpr std::uint32_t left_shoulder = 0x27, right_shoulder = 0x28;
        if (action == left_shoulder || action == right_shoulder) {
            const bool right = action == right_shoulder;
            const auto next = shoulder_destination(shoulder_input.tab, right);
            const WORD button = right ? XINPUT_GAMEPAD_RIGHT_SHOULDER : XINPUT_GAMEPAD_LEFT_SHOULDER;
            const auto index = static_cast<std::size_t>(right);
            const bool held_after_press = (shoulder_input.held & shoulder_input.handled_before_frame & button) != 0;
            // Repeat only at a mod-managed transition. Stock-to-stock movement
            // keeps the game's own input and repeat behavior.
            const bool repeat = next && held_after_press && shoulder_input.now >= shoulder_input.repeat_at[index];
            if (!pressed && !repeat) return false;
            if (!focus.shoulder_destination) {
                if (next && held_after_press && !repeat) return false;
                if (shoulder_input.tab) {
                    focus.handled_candidate_shoulders |= button;
                    if (!held_after_press) {
                        focus.candidate_shoulder_repeat_at[index] = shoulder_input.now + candidate_initial_repeat_delay;
                    } else if (next) {
                        focus.candidate_shoulder_repeat_at[index] = shoulder_input.now + candidate_repeat_interval;
                    }
                }
                focus.shoulder_destination = next;
            }
            if (focus.shoulder_destination) {
                // When returning to a different backing slot, the stock
                // shoulder action wraps between its first and last tabs.
                return *focus.shoulder_destination < 5 &&
                    stock_talisman_tab(shoulder_input.dialog) != *focus.shoulder_destination;
            }
        }
    }
    if (!equipment_candidate_input || !focus.close_after_commit ||
        equipment_candidate_input != focus.confirming_page) return pressed;

    if (action != candidate_back) return pressed;
    // The native selector found this same action on an ordinary Q press,
    // then ran its registered close callback and the normal fade-out.
    if (!focus.dispatched_menu_back) {
        focus.dispatched_menu_back = true;
        AcquireSRWLockExclusive(&log_lock);
        output("Candidate trial: requested the stock candidate close after commit.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
    }
    return true;
}

struct CandidatePaint {
    sixslots::Extras equipped;
    sixslots::Native native{};
    std::optional<std::size_t> target{};
    std::array<sixslots::Talisman, 6> equipped_rows{};
    std::size_t equipped_count{};
    std::uint8_t mark{1};
};

thread_local CandidatePaint paint;
struct CandidatePaintCache {
    struct ItemState { sixslots::ItemId id{}; bool occupied{}; bool blocked{}; };
    void* dialog{};
    sixslots::Extras equipped{};
    sixslots::Native native{};
    std::optional<std::size_t> target;
    CandidatePaint state{};
    std::array<ItemState, 256> items{};
};
thread_local CandidatePaintCache candidate_cache;

struct CandidatePaintScope {
    CandidatePaint previous = paint;
    explicit CandidatePaintScope(CandidatePaint current) noexcept { paint = current; }
    ~CandidatePaintScope() { paint = previous; }
};

bool check_candidate_group(sixslots::ItemId id) {
    using namespace sixslots;
    if (!paint.target || !paint.equipped_count) return false;
    const auto count = paint.equipped_count;
    const auto existing = std::span{paint.equipped_rows}.first(count);
    const auto selected = std::ranges::find(existing, id, &Talisman::id);
    std::optional<Talisman> candidate;
    if (selected == existing.end()) candidate = accessory_data(id);
    if (selected == existing.end() && !candidate) return false;

    std::array<Talisman, 7> catalogue{};
    std::ranges::copy(existing, catalogue.begin());
    if (candidate) catalogue[count] = *candidate;
    const std::array carried{id};
    const InventorySnapshot inventory{paint.native, std::span{catalogue}.first(count + candidate.has_value()), carried};
    const auto choice = choose_equipment(paint.equipped, *paint.target, id, inventory);
    return choice.reason == Rejection::incompatible_group || choice.reason == Rejection::duplicate;
}

bool blocked_candidate(sixslots::ItemId id) {
    auto& cached = candidate_cache.items[id % candidate_cache.items.size()];
    if (!cached.occupied || cached.id != id) {
        cached = {id, true, check_candidate_group(id)};
    }
    return cached.blocked;
}

void sync_candidate_grayout(void* scene, sixslots::ItemId id) noexcept {
    if (!blocked_candidate(id)) return;
    const auto address = reinterpret_cast<std::uintptr_t>(scene);
    std::uintptr_t table{}, object{};
    if (!read(address, table) || table != game_base + kSceneProxyTable ||
        !read(address + 0x50, object) || !object) return;
    // Stock repaint can reset a cell's timeline without changing its item
    // or clip identity. Cache the rule result, then apply it on each repaint.
    set_movie_frame(scene, "Grayout");
}

void* equipped_mark(void* context, void* scene) {
    if (!paint.target && !paint.equipped[0] && !paint.equipped[1]) return original_equipped_mark(context, scene);
    const auto address = reinterpret_cast<std::uintptr_t>(context);
    std::uintptr_t sibling{};
    std::uint8_t native_mark{};
    std::uint32_t encoded{};
    if (!read(address + 0x10, sibling) || sibling != game_base + kNextItemPartTable ||
        !read(address + 8, native_mark) || !read(address + 0x44, encoded)) {
        return original_equipped_mark(context, scene);
    }
    const auto item = sixslots::decode_accessory(encoded);
    if (item && paint.target && paint.equipped_count) sync_candidate_grayout(scene, *item);
    if (!item || native_mark || std::ranges::find(paint.equipped, item) == paint.equipped.end()) {
        return original_equipped_mark(context, scene);
    }
    struct Marker {
        std::uintptr_t table;
        std::uint8_t kind;
    } marker{game_base + kEquippedMarkTable, paint.mark};
    // The original renderer reads the kind and consumes the scene proxy. Give
    // it a render-only marker, leaving the selection and inventory data intact.
    original_equipped_mark(&marker, scene);
    return context;
}

struct CandidateRows {
    static constexpr std::uintptr_t stride = 0xD8;
    std::uintptr_t view{}, begin{}, end{};
};

std::optional<CandidateRows> candidate_rows(void* dialog) noexcept {
    CandidateRows rows;
    std::uintptr_t list{};
    if (!read(reinterpret_cast<std::uintptr_t>(dialog) + 0x1F38, rows.view) || !rows.view ||
        !read(rows.view + 0x878, list) || !list ||
        !read(list + 0x18, rows.begin) || !read(list + 0x20, rows.end) || rows.end < rows.begin) {
        return std::nullopt;
    }
    const auto size = rows.end - rows.begin;
    if (size % CandidateRows::stride || size / CandidateRows::stride > 8192) return std::nullopt;
    return rows;
}

CandidatePaint candidate_paint(void* dialog) noexcept {
    CandidatePaint state{};
    state.equipped = visible_items();
    const auto stock = observe(focus.page);
    const auto tab = active_talisman_tab(dialog);
    if (tab >= 5 || (tab && (state.equipped[0] || state.equipped[1]))) {
        state.target = tab - 1;
    }
    if (state.target && stock.items_valid) {
        std::ranges::transform(stock.talismans, state.native.begin(), [](std::uint32_t id) -> sixslots::Item {
            return id && id != UINT32_MAX ? sixslots::Item{id} : std::nullopt;
        });
    }
    if (dialog && candidate_cache.dialog == dialog && candidate_cache.target == state.target &&
        candidate_cache.equipped == state.equipped && candidate_cache.native == state.native) return candidate_cache.state;
    candidate_cache = {};
    candidate_cache.dialog = dialog;
    candidate_cache.target = state.target;
    candidate_cache.equipped = state.equipped;
    candidate_cache.native = state.native;
    if (state.target && stock.items_valid) {
        const auto add_row = [&](sixslots::Item item) {
            if (item) {
                if (const auto row = accessory_data(*item)) state.equipped_rows[state.equipped_count++] = *row;
            }
        };
        for (const auto item : state.native) add_row(item);
        for (const auto item : state.equipped) add_row(item);
    }
    candidate_cache.state = state;
    if (!dialog || (!state.equipped[0] && !state.equipped[1])) return state;
    const auto rows = candidate_rows(dialog);
    if (!rows) return state;
    for (auto row = rows->begin; row < rows->end; row += CandidateRows::stride) {
        std::uint8_t flag{};
        std::uint32_t encoded{};
        if (!read(row + 0x10, flag) || !flag || flag > 14 || !read(row + 0x4C, encoded)) continue;
        if (sixslots::decode_accessory(encoded)) {
            state.mark = flag;
            break;
        }
    }
    candidate_cache.state = state;
    return state;
}

constexpr WORD kGridDirections = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN |
    XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT;

std::optional<sixslots::MenuInput> grid_input(bool& available, std::uint64_t now) noexcept {
    XINPUT_STATE input{};
    DWORD process{};
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    available = process == GetCurrentProcessId();
    if (!available) {
        focus.previous = 0;
        focus.repeat_direction = 0;
        focus.repeat_at = 0;
        return std::nullopt;
    }
    XInputGetState(0, &input);
    WORD buttons = input.Gamepad.wButtons;
    constexpr std::pair<int, int> keyboard[] = {
        {VK_ESCAPE, XINPUT_GAMEPAD_B}, {'Q', XINPUT_GAMEPAD_B},
        {'E', XINPUT_GAMEPAD_A}, {VK_RETURN, XINPUT_GAMEPAD_A}, {'R', XINPUT_GAMEPAD_X},
        {VK_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT}, {VK_LEFT, XINPUT_GAMEPAD_DPAD_LEFT},
        {VK_UP, XINPUT_GAMEPAD_DPAD_UP}, {VK_DOWN, XINPUT_GAMEPAD_DPAD_DOWN},
    };
    for (const auto [key, button] : keyboard) {
        if (GetAsyncKeyState(key) & 0x8000) buttons |= static_cast<WORD>(button);
    }
    const auto pressed = buttons & ~focus.previous;
    focus.previous = buttons;
    const WORD held = buttons & kGridDirections;
    WORD direction{};
    if (held != focus.repeat_direction) {
        focus.repeat_direction = held;
        focus.repeat_at = now + 300;
        direction = held;
    } else if (held && now >= focus.repeat_at) {
        focus.repeat_at = now + 95;
        direction = held;
    }
    using sixslots::MenuInput;
    if (pressed & XINPUT_GAMEPAD_B) return MenuInput::back;
    if (pressed & XINPUT_GAMEPAD_A) return MenuInput::confirm;
    if (pressed & XINPUT_GAMEPAD_X) return MenuInput::remove;
    if (direction & XINPUT_GAMEPAD_DPAD_RIGHT) return MenuInput::right;
    if (direction & XINPUT_GAMEPAD_DPAD_LEFT) return MenuInput::left;
    if (direction & XINPUT_GAMEPAD_DPAD_UP) return MenuInput::up;
    if (direction & XINPUT_GAMEPAD_DPAD_DOWN) return MenuInput::down;
    return std::nullopt;
}

void selected_candidate(void* dialog) noexcept {
    if (log_file == INVALID_HANDLE_VALUE) return;
    const auto rows = candidate_rows(dialog);
    std::int32_t index{};
    std::array<std::uint32_t, 3> fields{};
    const bool valid = rows && read(rows->view + 0x184, index) && index >= 0 &&
        static_cast<std::uintptr_t>(index) < (rows->end - rows->begin) / CandidateRows::stride &&
        read(rows->begin + static_cast<std::uintptr_t>(index) * CandidateRows::stride + 0x48, fields);
    AcquireSRWLockExclusive(&log_lock);
    if (valid) {
        char line[135]{};
        const auto length = std::snprintf(line, sizeof line,
            "Candidate trial: index=%d fields48=%08lX,%08lX,%08lX\r\n", index,
            static_cast<unsigned long>(fields[0]), static_cast<unsigned long>(fields[1]),
            static_cast<unsigned long>(fields[2]));
        if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
    } else {
        output("Candidate trial: selected row was unavailable.\r\n");
    }
    ReleaseSRWLockExclusive(&log_lock);
}

void* find_candidate(const CandidateRows& rows, sixslots::ItemId id, std::int32_t* index = nullptr) noexcept {
    for (auto row = rows.begin; row < rows.end; row += CandidateRows::stride) {
        std::uint32_t encoded{};
        if (!read(row + 0x4C, encoded)) return nullptr;
        if (sixslots::decode_accessory(encoded) == id) {
            if (index) *index = static_cast<std::int32_t>((row - rows.begin) / CandidateRows::stride);
            return reinterpret_cast<void*>(row);
        }
    }
    return nullptr;
}

bool focus_equipped_candidate(void* dialog, unsigned tab) noexcept {
    if (tab < 1 || tab > 6) return true;
    sixslots::Item equipped;
    if (tab >= 5) {
        equipped = visible_items()[tab - 5];
    } else {
        const auto stock = observe(focus.page);
        if (stock.items_valid && stock.talismans[tab - 1] && stock.talismans[tab - 1] != UINT32_MAX) {
            equipped = stock.talismans[tab - 1];
        }
    }
    if (!equipped && tab < 5) return true;

    std::int32_t index{};
    const auto rows = candidate_rows(dialog);
    if (!rows || rows->begin == rows->end) return false;
    if (equipped && !find_candidate(*rows, *equipped, &index)) return false;
    if (!equipped) {
        // Row zero is the upper left item. A view may expose its allocation
        // before the first item has been populated.
        std::uint32_t first{};
        if (!read(rows->begin + 0x4C, first) || !sixslots::decode_accessory(first)) return false;
    }
    const auto view = rows->view;
    constexpr std::array<std::uint8_t, 10> select_entry{
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10};
    constexpr std::array<std::uint8_t, 7> details_entry{0x48, 0x8B, 0xC4, 0x55, 0x57, 0x41, 0x56};
    if (!matches(game_base + 0x73A040, select_entry) || !matches(game_base + 0x8ED8E0, details_entry)) return true;
    // Match the stock list's programmatic selection. The silent flag keeps
    // the existing shoulder transition as the only source of a movement sound.
    reinterpret_cast<bool (*)(void*, std::int32_t, bool)>(game_base + 0x73A040)(
        reinterpret_cast<void*>(view + 0xB0), index, true);
    std::int32_t selected{};
    if (read(view + 0x184, selected) && selected == index) {
        reinterpret_cast<void (*)(void*)>(game_base + 0x8ED8E0)(reinterpret_cast<void*>(view));
        if (tab >= 5) focus.opening.track(index, GetTickCount64());
        char line[112]{};
        const auto length = std::snprintf(line, sizeof line,
            "Candidate equipped focus: slot=%u item=%u row=%d.\r\n", tab,
            static_cast<unsigned>(equipped.value_or(0)), index);
        if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
        return true;
    }
    return false;
}

void candidate_frame(void* dialog, float delta, unsigned char* gate) noexcept {
    const auto now = GetTickCount64();
    std::uintptr_t table{};
    const bool candidate = candidate_trial && read(reinterpret_cast<std::uintptr_t>(dialog), table) &&
        table == game_base + kCandidateDialogTable;
    if (candidate && focus.open_requested) {
        if (!focus.candidate_page && now - focus.open_requested <= 3000) {
            focus.candidate_page = dialog;
            focus.candidate_initial_focus.start();
            focus.title_checked_at = 0;
            AcquireSRWLockExclusive(&log_lock);
            if (focus.requested_slot == sixslots::Slot::fifth) {
                output("Candidate trial: native item list opened for supplemental slot 5.\r\n");
            } else {
                output("Candidate trial: native item list opened for supplemental slot 6.\r\n");
            }
            ReleaseSRWLockExclusive(&log_lock);
        }
    }
    const auto previous_shoulder = observed_candidate_shoulder;
    bool controller_cancel = false;
    bool manual_selection = false;
    bool decide_down = false;
    WORD shoulder_edges{}, shoulder_held{};
    if (candidate) {
        XINPUT_STATE controller{};
        if (XInputGetState(0, &controller) == ERROR_SUCCESS) {
            constexpr WORD shoulders = XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER;
            constexpr WORD buttons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | shoulders;
            const WORD active = controller.Gamepad.wButtons & buttons;
            const WORD edges = active & ~focus.candidate_buttons;
            focus.candidate_buttons = active;
            controller_cancel = (active & XINPUT_GAMEPAD_B) != 0;
            shoulder_edges = edges & shoulders;
            shoulder_held = active & shoulders;
            focus.handled_candidate_shoulders &= shoulder_held;
            if (trace_candidate_shoulders) observed_candidate_shoulder = shoulder_edges;
            if (log_file != INVALID_HANDLE_VALUE && (edges & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B))) {
                char line[128]{};
                unsigned char enabled{};
                read(reinterpret_cast<std::uintptr_t>(gate), enabled);
                const int length = std::snprintf(line, sizeof line, "%llu candidate input A=%u B=%u gate=%u supplemental=%u\r\n",
                    static_cast<unsigned long long>(now), static_cast<unsigned>((edges & XINPUT_GAMEPAD_A) != 0),
                    static_cast<unsigned>((edges & XINPUT_GAMEPAD_B) != 0), static_cast<unsigned>(enabled),
                    static_cast<unsigned>(focus.candidate_page == dialog));
                AcquireSRWLockExclusive(&log_lock);
                if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
                ReleaseSRWLockExclusive(&log_lock);
            }
        } else {
            focus.candidate_buttons = 0;
        }
        const auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        const auto& pad = controller.Gamepad;
        decide_down = (pad.wButtons & XINPUT_GAMEPAD_A) || key('E') || key(VK_RETURN) || key(VK_LBUTTON);
        controller_cancel = controller_cancel || key('Q') || key(VK_ESCAPE) || key(VK_RBUTTON);
        const bool moved = (pad.wButtons & (kGridDirections | XINPUT_GAMEPAD_LEFT_THUMB)) ||
            std::abs(int(pad.sThumbLX)) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE ||
            std::abs(int(pad.sThumbLY)) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE ||
            pad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD || pad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ||
            key(VK_LEFT) || key(VK_RIGHT) || key(VK_UP) || key(VK_DOWN) ||
            key(VK_PRIOR) || key(VK_NEXT) || key('W') || key('S') || key('A') || key('D');
        POINT mouse{};
        if (GetCursorPos(&mouse)) {
            manual_selection = focus.list_mouse && (mouse.x != focus.list_mouse->x || mouse.y != focus.list_mouse->y);
            focus.list_mouse = mouse;
        }
        manual_selection = manual_selection || moved || shoulder_held || controller_cancel;
    }
    const CandidatePaintScope mark{candidate ? candidate_paint(dialog) : CandidatePaint{}};
    unsigned char input_enabled{};
    const auto previous_input = equipment_candidate_input;
    const auto previous_shoulder_input = shoulder_input;
    const auto original_stock_tab = candidate ? stock_talisman_tab(dialog) : 0u;
    if (candidate_shoulder_navigation && candidate && focus.page &&
        read(reinterpret_cast<std::uintptr_t>(gate), input_enabled) && input_enabled && !stock_menu_busy(dialog)) {
        shoulder_input = {dialog, active_talisman_tab(dialog), shoulder_held, focus.handled_candidate_shoulders,
            now, focus.candidate_shoulder_repeat_at};
    }
    const auto since_confirmation = now - focus.confirmed_at;
    if (candidate_auto_return && candidate && focus.candidate_page == dialog && focus.confirming_page == dialog &&
        focus.close_after_commit && since_confirmation >= 50 && since_confirmation <= 1500 &&
        read(reinterpret_cast<std::uintptr_t>(gate), input_enabled) && input_enabled &&
        !stock_menu_busy(dialog)) {
        equipment_candidate_input = dialog;
    }
    const bool ready = candidate && focus.page &&
        read(reinterpret_cast<std::uintptr_t>(gate), input_enabled) && input_enabled && !stock_menu_busy(dialog);
    if (candidate) {
        DWORD owner{};
        GetWindowThreadProcessId(GetForegroundWindow(), &owner);
        const auto tab = active_talisman_tab(dialog);
        const bool usable = ready && owner == GetCurrentProcessId() && !shoulder_held &&
            !focus.cancel_guard.blocked(dialog) && !(tab >= 5 && focus.candidate_initial_focus.pending);
        focus.intent.sample(dialog, tab, now, usable, decide_down, controller_cancel);
        if (focus.intent.valid_until && now <= focus.intent.valid_until) manual_selection = true;
    }
    // Block new equip jobs during the frame that handles controller cancellation.
    const auto previous_cancel = cancelled_candidate_frame;
    if (candidate && controller_cancel && active_talisman_tab(dialog))
        cancelled_candidate_frame = dialog;
    if (candidate && controller_cancel && active_talisman_tab(dialog) >= 5) focus.cancel_guard.cancel(dialog);
    original_candidate_frame(dialog, delta, gate);
    if (candidate && focus.cancel_guard.blocked(dialog)) focus.shoulder_destination.reset();
    cancelled_candidate_frame = previous_cancel;
    if (candidate) finish_native_swap();
    if (shoulder_input.dialog == dialog && !focus.shoulder_destination && shoulder_input.tab &&
        shoulder_input.tab <= 4 && shoulder_input.tab != stock_talisman_tab(dialog)) {
        // Follow a stock repeat at the same cadence when the next step crosses
        // into the extra tabs. Keep the initial delay on the first press.
        const WORD repeating = shoulder_input.held & shoulder_input.handled_before_frame;
        if (repeating & XINPUT_GAMEPAD_LEFT_SHOULDER) focus.candidate_shoulder_repeat_at[0] = now + candidate_repeat_interval;
        if (repeating & XINPUT_GAMEPAD_RIGHT_SHOULDER) focus.candidate_shoulder_repeat_at[1] = now + candidate_repeat_interval;
    }
    if (candidate && focus.shoulder_destination) {
        const auto target = *focus.shoulder_destination;
        focus.shoulder_destination.reset();
        focus.candidate_initial_focus.cancel();
        focus.intent = {};
        focus.opening = {};
        if (target >= 5) {
            focus.candidate_page = dialog;
            focus.open_requested = now;
            focus.requested_slot = target == 5 ? sixslots::Slot::fifth : sixslots::Slot::sixth;
        } else if (stock_talisman_tab(dialog) == target) {
            focus.candidate_page = nullptr;
            focus.open_requested = 0;
            focus.requested_slot.reset();
            focus.cursor.candidates_closed();
        }
        candidate_cache.dialog = nullptr;
        const auto active = active_talisman_tab(dialog);
        if (target == active) {
            focus.confirming_page = nullptr;
            focus.confirmed_at = 0;
            constexpr std::array<std::uint8_t, 8> refresh_entry{0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x81, 0xEC};
            // Run the same content refresh the stock shoulder callback uses
            // while preserving its open candidate dialog and native tab index.
            if (matches(game_base + 0x8F8410, refresh_entry)) {
                const CandidatePaintScope refreshed{candidate_paint(dialog)};
                reinterpret_cast<void (*)(void*, int)>(game_base + 0x8F8410)(dialog, 1);
                if (!focus_equipped_candidate(dialog, active) && target >= 5) {
                    focus.candidate_initial_focus.start();
                }
            }
            update_candidate_title(dialog, active);
            if (stock_talisman_tab(dialog) == original_stock_tab) {
                play_equipment_sound(EquipmentSound::tab);
            }
            char line[100]{};
            const auto length = std::snprintf(line, sizeof line,
                "Candidate shoulder: active slot %u in the same dialog.\r\n", active);
            if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
        }
        focus.title_checked_at = now;
    } else if (ready && focus.candidate_page == dialog && focus.requested_slot &&
               !focus.cancel_guard.blocked(dialog) && focus.confirming_page != dialog) {
        auto& pending = focus.candidate_initial_focus;
        const auto tab = active_talisman_tab(dialog);
        if (manual_selection && pending.retry_at) pending.cancel();
        if (pending.pending) {
            pending.when_ready(now, [&] { return focus_equipped_candidate(dialog, tab); });
        }
        if (manual_selection) focus.opening = {};
        if (focus.opening.expected) {
            const auto rows = candidate_rows(dialog);
            std::int32_t selected = -1;
            if (rows) read(rows->view + 0x184, selected);
            if (focus.opening.repair(selected, now, manual_selection))
                focus_equipped_candidate(dialog, tab);
        }
    }
    if (candidate && focus.candidate_page == dialog && focus.requested_slot) {
        const auto after_frame = GetTickCount64();
        const bool confirming = focus.confirming_page == dialog && after_frame - focus.confirmed_at < 750;
        if (confirming || after_frame - focus.title_checked_at >= 125) {
            focus.title_checked_at = after_frame;
            update_candidate_title(dialog, active_talisman_tab(dialog));
        }
    }
    observed_candidate_shoulder = previous_shoulder;
    shoulder_input = previous_shoulder_input;
    if (equipment_candidate_input == dialog && focus.dispatched_menu_back) focus.close_after_commit = false;
    equipment_candidate_input = previous_input;
}

bool open_candidate(void* dialog, const Observed& observed, sixslots::Slot slot, std::uint64_t now) noexcept {
    constexpr LONG accessory_row = 18;
    if (!candidate_trial || !supplemental_unlocked(slot) || observed.row < 0 || observed.row >= 30 || observed.slot < 0) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    const auto rows = (address + kDialogRows + 7) & ~std::uintptr_t{7};
    std::int32_t native_slot{};
    if (!read(rows + accessory_row * kRowStride + 4, native_slot) || native_slot != 20) return false;

    // The stock opener copies the current row to the selector request. Borrow
    // the fourth talisman row just for that synchronous construction, then
    // restore the original UI focus. The native equip job remains blocked.
    auto* row = reinterpret_cast<volatile LONG*>(address + kDialogRowIndex);
    if (InterlockedCompareExchange(row, accessory_row, observed.row) != observed.row) return false;
    focus.intent = {};
    focus.opening = {};
    focus.list_mouse.reset();
    focus.open_requested = now;
    focus.requested_slot = slot;
    const CandidatePaintScope mark{candidate_paint(nullptr)};
    reinterpret_cast<void (*)(void*)>(game_base + kOpenStockCandidate)(dialog);
    InterlockedCompareExchange(row, observed.row, accessory_row);
    return true;
}

bool focus_native_row(void* dialog, std::int32_t row, std::optional<std::int32_t> expected_slot = {}) noexcept {
    if (row < 0 || row >= 30) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    const auto rows = (address + kDialogRows + 7) & ~std::uintptr_t{7};
    std::int32_t slot{};
    if (!read(rows + static_cast<std::uintptr_t>(row) * kRowStride + 4, slot) || slot < 0 ||
        (expected_slot && slot != *expected_slot)) return false;
    if (observe(dialog).row == row) return true;
    constexpr std::array<std::uint8_t, 9> set_entry{0x48, 0x89, 0x5C, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10};
    constexpr std::array<std::uint8_t, 8> update_entry{0x48, 0x8B, 0xC4, 0x55, 0x48, 0x8D, 0x68, 0xB8};
    if (!matches(game_base + 0x73CF10, set_entry) || !matches(game_base + 0x8E1740, update_entry)) return false;
    reinterpret_cast<std::int32_t (*)(void*, std::int32_t)>(game_base + 0x73CF10)(
        reinterpret_cast<void*>(address + 0xA38), row);
    if (observe(dialog).row != row) return false;
    reinterpret_cast<void (*)(void*)>(game_base + 0x8E1740)(dialog);
    return true;
}

bool stock_menu_busy(void* dialog) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    std::uintptr_t current{}, queued{};
    // The stock equipment frame considers its job queue inactive only when
    // both pointers are empty. A delayed frame must not release the grid.
    return read(address + 0x10, current) && read(address + 0x40, queued) && (current || queued);
}

void resolve_grid_clips(void* root, std::uint64_t now) noexcept {
    if (focus.resolved || focus.open_requested || now < focus.retry_grid_clips_at) return;
    const bool first_attempt = focus.retry_grid_clips_at == 0;
    focus.retry_grid_clips_at = now + 125;

    // Scaleform can populate these clips after the first equipment frame.
    // Keep stock input until both supplemental rows are ready.
    std::uintptr_t table{};
    if (read(reinterpret_cast<std::uintptr_t>(root), table) && table == game_base + kSceneProxyTable) {
        const bool fifth_cursor = inspect_clip(root, kCursorPaths[0], false);
        const bool sixth_cursor = inspect_clip(root, kCursorPaths[1], false);
        focus.resolved = fifth_cursor && sixth_cursor &&
            inspect_clip(root, kSlotPaths[0], {}) && inspect_clip(root, kSlotPaths[1], {});
        if (focus.resolved) {
            focus.grid_icons = {};
            focus.highlighted.reset();
        }
    }
    if (focus.resolved) output("Focus trial: both slot backgrounds and cursors resolved.\r\n");
    else if (first_attempt) output("Focus trial: equipment clips not ready; retrying.\r\n");
}

bool focus_frame(void* dialog, unsigned char* gate) noexcept {
    if (!focus_trial) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    auto* root = reinterpret_cast<void*>(address + kMovieContext);
    unsigned char input_gate{};
    const auto now = GetTickCount64();
    if (focus.page != dialog || (!focus.open_requested && now - focus.last_frame > 1500)) {
        focus = {};
        focus.page = dialog;
    }
    resolve_grid_clips(root, now);
    focus.last_frame = now;
    bool available{};
    const auto input = grid_input(available, now);
    const bool mouse_down = available && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    const bool clicked = mouse_down && !focus.mouse_down;
    focus.mouse_down = mouse_down;
    if (!mouse_down) focus.grid_mouse_handoff = false;
    POINT mouse{};
    bool mouse_moved = false;
    if (available && GetCursorPos(&mouse)) {
        mouse_moved = focus.mouse_position &&
            (mouse.x != focus.mouse_position->x || mouse.y != focus.mouse_position->y);
        focus.mouse_position = mouse;
    } else {
        focus.mouse_position.reset();
    }
    if (!focus.resolved) return false;
    if (!available) focus.cursor.page_closed();
    if (stock_menu_busy(dialog) || !read(reinterpret_cast<std::uintptr_t>(gate), input_gate) || !input_gate) return false;
    focus.intent = {};
    focus.opening = {};
    focus.list_mouse.reset();
    if (focus.open_requested) {
        focus.open_requested = 0;
        focus.cancel_guard.grid_ready();
        focus.refresh_icons = true;
        focus.candidate_page = nullptr;
        focus.candidate_initial_focus.cancel();
        focus.confirming_page = nullptr;
        focus.confirmed_at = 0;
        focus.close_after_commit = false;
        focus.dispatched_menu_back = false;
        focus.requested_slot.reset();
        candidate_cache.dialog = nullptr;
        focus.cursor.candidates_closed();
        AcquireSRWLockExclusive(&log_lock);
        output("Candidate trial: returned to the equipment page.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
    }

    using namespace sixslots;
    namespace grid = sixslots::equipment_grid;
    const auto observed = observe(dialog);
    const auto previous_slot = focus.cursor.extra_focus();
    const auto count = available_slots();
    if (previous_slot && !supplemental_unlocked(*previous_slot)) {
        focus.cursor.page_closed();
        return true;
    }
    const auto current_row = previous_slot == Slot::fifth ? grid::fifth_row :
        previous_slot == Slot::sixth ? grid::sixth_row : observed.row;
    bool consume = previous_slot.has_value() || focus.grid_mouse_handoff ||
        (focus.previous & kGridDirections) != 0;
    CursorResult result{CursorAction::native, previous_slot, {}};
    if (clicked || (mouse_moved && !input)) {
        const auto pointer = mouse_grid_target();
        if ((pointer.extra && !supplemental_unlocked(*pointer.extra)) ||
            (pointer.stock_row >= 0 && !pouch_progression::row_available(pointer.stock_row, count))) {
            if (clicked) focus.grid_mouse_handoff = true;
            return true;
        }
        if (pointer.extra) {
            if (clicked) focus.grid_mouse_handoff = true;
            result = clicked ? focus.cursor.click(*pointer.extra) : focus.cursor.hover(pointer.extra);
            consume = true;
        } else if (pointer.stock_row >= 0 && focus_native_row(dialog, pointer.stock_row)) {
            static_cast<void>(focus.cursor.hover({}));
            focus.grid_exit_sound = previous_slot || observed.row != pointer.stock_row;
            if (clicked && candidate_trial) {
                focus.grid_mouse_handoff = true;
                reinterpret_cast<void (*)(void*)>(game_base + kOpenStockCandidate)(dialog);
            }
            consume = true;
        } else if (!clicked && !input) {
            // Retain a selection in the gaps of the relocated grid.
            consume = true;
        }
    } else if (input && grid::is_direction(*input)) {
        const auto row = pouch_progression::grid_target(current_row, *input, count);
        if (row != current_row) {
            if (const auto extra = grid::extra_slot(row)) {
                result = focus.cursor.hover(extra);
            } else if (focus_native_row(dialog, row)) {
                static_cast<void>(focus.cursor.hover({}));
                focus.grid_exit_sound = true;
            }
        }
        consume = true;
    } else if (input) {
        if ((*input == MenuInput::confirm || *input == MenuInput::remove) &&
            !pouch_progression::row_available(current_row, count)) return true;
        result = focus.cursor.input(*input, {});
        consume = result.action != CursorAction::native;
    }
    if (result.slot && result.slot != previous_slot &&
        (result.action == CursorAction::keep_focus || result.action == CursorAction::open_candidates)) {
        play_equipment_sound(EquipmentSound::grid_move);
    }
    if (result.action == CursorAction::remove_item && result.slot && extra_trial) {
        const auto index = *result.slot == Slot::fifth ? 0u : 1u;
        if (visible_items()[index] && change_trial_slot(*result.slot, std::nullopt)) {
            play_equipment_sound(EquipmentSound::remove);
        }
    } else if ((result.action == CursorAction::open_candidates && result.slot &&
                !open_candidate(dialog, observed, *result.slot, now)) ||
               result.action == CursorAction::remove_item) {
        focus.cursor.candidates_closed();
        AcquireSRWLockExclusive(&log_lock);
        output("Focus trial: supplemental action was not applied to stock equipment.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
    }
    return consume;
}

void sync_extra_cursor(void* dialog, std::optional<sixslots::Slot> selected) noexcept {
    if (!focus.resolved || focus.page != dialog) return;
    if (focus.highlighted != selected) {
        auto* root = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(dialog) + kMovieContext);
        const bool fifth = inspect_clip(root, kCursorPaths[0], selected == sixslots::Slot::fifth);
        const bool sixth = inspect_clip(root, kCursorPaths[1], selected == sixslots::Slot::sixth);
        focus.highlighted = selected;
        AcquireSRWLockExclusive(&log_lock);
        if (!fifth || !sixth) output("Focus trial: could not update both cursors.\r\n");
        else if (selected == sixslots::Slot::fifth) output("Focus trial: highlighted slot 5.\r\n");
        else if (selected == sixslots::Slot::sixth) output("Focus trial: highlighted slot 6.\r\n");
        else output("Focus trial: returned to the stock grid.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
        if (!fifth || !sixth) {
            focus.cursor.page_closed();
            focus.resolved = false;
        }
    }
}

bool update_stock_cursor(void* root, std::int32_t row, std::optional<bool> visible,
                         CursorOpacity* opacity = nullptr, bool restore = false) noexcept {
    char path[72]{};
    const auto n = std::snprintf(path, sizeof path, "ItemList/ItemList/Item_%d_%d/Cursor", row / 5, row % 5);
    return n >= 0 && static_cast<std::size_t>(n) < sizeof path &&
        inspect_clip(root, path, visible, {}, opacity, restore);
}

void sync_stock_cursor(void* dialog, const Observed& state) noexcept {
    if (!focus.resolved || focus.page != dialog || state.row < 0 || state.row >= 30) return;
    const bool hide = focus.cursor.extra_focus().has_value();
    auto* root = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(dialog) + kMovieContext);
    if (hide) {
        for (const auto row : {state.row, 13, 18}) {
            auto& opacity = focus.stock_cursor_opacity[static_cast<std::size_t>(row)];
            if (!opacity.member) update_stock_cursor(root, row, {}, &opacity);
        }
        if (update_stock_cursor(root, state.row, false)) focus.hidden_native_row = state.row;
        return;
    }
    for (std::size_t row = 0; row < focus.stock_cursor_opacity.size(); ++row) {
        auto& opacity = focus.stock_cursor_opacity[row];
        if (opacity.member) update_stock_cursor(root, static_cast<std::int32_t>(row), {}, &opacity, true);
    }
    if (focus.hidden_native_row == state.row) update_stock_cursor(root, state.row, true);
    focus.hidden_native_row = -1;
}

bool grid_detail_preview{};
thread_local std::optional<std::int32_t> grid_detail_stock_slot;
thread_local sixslots::Item grid_detail_item;
thread_local bool explicit_grid_detail_refresh{};

void* grid_item_descriptor(void* context, void* output_data, std::int32_t stock_slot) noexcept {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    // The selected-row detail builder can also run on a delayed native
    // frame. The other caller is shared by the stock grid and may only be
    // substituted while the mod is synchronously refreshing the detail pane.
    if (grid_detail_stock_slot != stock_slot ||
        (caller != game_base + 0x8E0754 && !explicit_grid_detail_refresh)) {
        return reinterpret_cast<void* (*)(void*, void*, std::int32_t)>(game_base + 0x7C6530)(
            context, output_data, stock_slot);
    }
    if (!grid_detail_item) {
        reinterpret_cast<void (*)(void*)>(game_base + 0x76F470)(output_data);
        return output_data;
    }
    const std::uint32_t accessory = 0x20000000u | *grid_detail_item;
    const std::uint32_t empty_handle = 0;
    return reinterpret_cast<void* (*)(void*, const std::uint32_t*, int, const std::uint32_t*)>(
        game_base + 0x848B70)(output_data, &accessory, 0, &empty_handle);
}

template<std::size_t Count>
bool redirect_calls(const std::array<unsigned, Count>& sites, unsigned original,
                    std::uintptr_t callback) noexcept {
    for (const auto rva : sites) {
        std::array<std::uint8_t, 5> call{0xE8};
        const auto relative = static_cast<std::int32_t>(original) - static_cast<std::int32_t>(rva + 5);
        std::memcpy(call.data() + 1, &relative, sizeof relative);
        if (!matches(game_base + rva, call)) return false;
    }
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto alignment = static_cast<std::uintptr_t>(info.dwAllocationGranularity);
    const auto anchor = (game_base + sites.front()) & ~(alignment - 1);
    void* thunk{};
    for (std::uintptr_t distance = alignment; distance < 0x70000000 && !thunk; distance += alignment) {
        for (const auto candidate : {anchor + distance, anchor - distance}) {
            MEMORY_BASIC_INFORMATION region{};
            if (VirtualQuery(reinterpret_cast<void*>(candidate), &region, sizeof region) &&
                region.State == MEM_FREE) {
                thunk = VirtualAlloc(reinterpret_cast<void*>(candidate), info.dwPageSize,
                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                if (thunk) break;
            }
        }
    }
    if (!thunk) return false;
    std::array<std::uint8_t, 12> jump{0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    std::memcpy(jump.data() + 2, &callback, sizeof callback);
    std::memcpy(thunk, jump.data(), jump.size());
    DWORD old_protection{};
    if (!VirtualProtect(thunk, info.dwPageSize, PAGE_EXECUTE_READ, &old_protection)) {
        VirtualFree(thunk, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), thunk, jump.size());
    for (const auto rva : sites) {
        auto* site = reinterpret_cast<std::uint8_t*>(game_base + rva);
        const auto relative = static_cast<std::int32_t>(reinterpret_cast<std::intptr_t>(thunk) -
            reinterpret_cast<std::intptr_t>(site + 5));
        if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old_protection)) return false;
        std::memcpy(site + 1, &relative, sizeof relative);
        FlushInstructionCache(GetCurrentProcess(), site, 5);
        DWORD ignored{};
        if (!VirtualProtect(site, 5, old_protection, &ignored)) return false;
    }
    return true;
}
bool install_grid_detail_preview() noexcept {
    constexpr std::array<std::uint8_t, 7> descriptor_entry{0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x4B, 0x08};
    return matches(game_base + 0x848B70, descriptor_entry) &&
        redirect_calls(std::array{0x8E074Fu, 0x8DD8D0u}, 0x7C6530,
                       reinterpret_cast<std::uintptr_t>(&grid_item_descriptor));
}
void sync_grid_title(void* dialog, const Observed& state, std::optional<sixslots::Slot> slot) noexcept {
    if (!focus.resolved || focus.page != dialog) return;
    constexpr std::array<std::uint8_t, 8> refresh_entry{0x48, 0x8B, 0xC4, 0x55, 0x48, 0x8D, 0x68, 0xB8};
    if (!slot) {
        if (!focus.grid_title_slot) return;
        if (!focus.open_requested && matches(game_base + 0x8E1740, refresh_entry)) {
            reinterpret_cast<void (*)(void*)>(game_base + 0x8E1740)(dialog);
            focus.grid_title_slot.reset();
        }
        return;
    }

    const auto item = visible_items()[*slot == sixslots::Slot::fifth ? 0 : 1];
    const auto page = reinterpret_cast<std::uintptr_t>(dialog);
    std::uintptr_t title_proxy{}, name_proxy{};
    if (!read(page + kGridSlotTitle, title_proxy) || !title_proxy ||
        !read(page + kGridItemName, name_proxy) || !name_proxy) return;
    const bool cached = focus.grid_title_slot == slot && focus.grid_title_item == item &&
        focus.grid_title_stock_row == state.row;
    if (cached) {
        // Stock UI can refresh both fields without changing its backing row.
        MenuText shown_slot{}, shown_item{};
        if (read_menu_text(page + kGridSlotTitle, shown_slot) &&
            read_menu_text(page + kGridItemName, shown_item) &&
            std::wstring_view(shown_slot.data()) == std::wstring_view(focus.grid_slot_text.data()) &&
            std::wstring_view(shown_item.data()) == std::wstring_view(focus.grid_item_text.data())) return;
    } else {
        constexpr std::array<std::uint8_t, 8> lookup_entry{0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83};
        std::uintptr_t repository{};
        if (!read(game_base + 0x3D84588, repository) || !repository || !matches(game_base + 0xD137D0, lookup_entry)) return;

        const auto localized_title = reinterpret_cast<const wchar_t* (*)(void*, int)>(game_base + 0xD137D0)(
            reinterpret_cast<void*>(repository), 0x1928D);
        MenuText title{};
        read_wide_text(reinterpret_cast<std::uintptr_t>(localized_title), title);
        const std::wstring_view label(title.data());
        if (label.empty() || label.back() != L'4') return;
        title[label.size() - 1] = *slot == sixslots::Slot::fifth ? L'5' : L'6';

        MenuText name{};
        if (item) {
            const auto lookup = reinterpret_cast<const wchar_t* (*)(void*, int, int, int)>(game_base + 0x2671370);
            // AccessoryName banks use the game's DLC-to-base precedence.
            for (const int bank : {416, 316, 13}) {
                if (const auto text = lookup(reinterpret_cast<void*>(repository), 0, bank, static_cast<int>(*item))) {
                    read_wide_text(reinterpret_cast<std::uintptr_t>(text), name);
                    break;
                }
            }
        } else {
            name[0] = L'-';
        }
        focus.grid_slot_text = title;
        focus.grid_item_text = name;
        focus.grid_title_slot = slot;
        focus.grid_title_item = item;
        focus.grid_title_stock_row = state.row;
    }
    const auto set_text = reinterpret_cast<void (*)(void*, const wchar_t*)>(game_base + 0x74B300);
    set_text(reinterpret_cast<void*>(page + kGridSlotTitle), focus.grid_slot_text.data());
    set_text(reinterpret_cast<void*>(page + kGridItemName), focus.grid_item_text.data());
    if (!cached) output("Focus trial: supplemental grid title and item updated.\r\n");
}

Observed observe(void* dialog) noexcept {
    Observed state;
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    if (read(address + kDialogRowIndex, state.row) && state.row >= 0 && state.row < 30) {
        const auto start = (address + kDialogRows + 7) & ~std::uintptr_t{7};
        read(start + static_cast<std::uintptr_t>(state.row) * kRowStride + 4, state.slot);
    }
    std::uintptr_t manager{}, player{};
    if (read(game_base + kGameDataMan, manager) && manager &&
        read(manager + kPlayerData, player) && player) {
        state.items_valid = read(player + kEquippedAccessories, state.talismans);
    }
    return state;
}

void frame(void* dialog, float delta, unsigned char* gate) noexcept {
    last_equipment_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    last_equipment_tick.store(GetTickCount64(), std::memory_order_relaxed);
    restore_trial_slots();
    unsigned char blocked_gate = 0;
    focus.grid_exit_sound = false;
    const bool consume = focus_frame(dialog, gate);
    // Opening a candidate list borrows native row 4 while the equipment grid
    // can still be visible. Keep the grid highlight on the actual extra slot.
    auto selected = focus.cursor.extra_focus();
    if (selected && !supplemental_unlocked(*selected)) selected.reset();
    if (focus.highlighted != selected) {
        // Switch ownership before either the stock movie or our cursor draws.
        if (!selected) sync_extra_cursor(dialog, {});
        sync_stock_cursor(dialog, observe(dialog));
        if (selected) sync_extra_cursor(dialog, selected);
    }
    const auto anchor = observe(dialog);
    if (grid_detail_preview && selected && anchor.slot >= 0 && !focus.open_requested) {
        grid_detail_stock_slot = anchor.slot;
        grid_detail_item = visible_items()[*selected == sixslots::Slot::fifth ? 0 : 1];
    }
    original_frame(dialog, delta, consume ? &blocked_gate : gate);
    grid_detail_stock_slot.reset();
    finish_native_swap();
    if (focus.resolved && !focus.open_requested) {
        const auto slot_count = available_slots();
        const auto current = sixslots::pouch_progression::mask_locked(visible_items(), slot_count);
        const auto now = GetTickCount64();
        auto* root = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(dialog) + kMovieContext);
        for (std::size_t index = 0; index < current.size(); ++index) {
            // Apply visibility after the stock movie updates. Supplemental backgrounds
            // already start on the Normal frame, with visibility disabled.
            inspect_clip(root, kSlotPaths[index], slot_count >= 5 + index);

            auto& icon_state = focus.grid_icons[index];
            icon_state.sync(current[index], now, focus.refresh_icons, [&](sixslots::Item item) {
                if (!item) return true;
                const auto icon = accessory_icon(*item);
                return icon && inspect_clip(root, kIconImagePaths[index], {}, icon);
            });
            if (!inspect_clip(root, kIconPaths[index], current[index].has_value() && icon_state.applied)) {
                icon_state = {};
            }
        }
        focus.refresh_icons = false;
    }
    const auto state = observe(dialog);
    if (grid_detail_preview && selected && !focus.open_requested && state.slot >= 0 &&
        !stock_menu_busy(dialog)) {
        const auto item = visible_items()[*selected == sixslots::Slot::fifth ? 0 : 1];
        MenuText visible_slot{}, visible_item{};
        const auto page = reinterpret_cast<std::uintptr_t>(dialog);
        const bool fallback_title =
            read_menu_text(page + kGridSlotTitle, visible_slot) &&
            read_menu_text(page + kGridItemName, visible_item) &&
            (visible_slot != focus.grid_slot_text || visible_item != focus.grid_item_text);
        if (focus.grid_title_slot != selected || focus.grid_title_item != item ||
            focus.grid_title_stock_row != state.row || fallback_title) {
            grid_detail_stock_slot = state.slot;
            grid_detail_item = item;
            explicit_grid_detail_refresh = true;
            reinterpret_cast<void (*)(void*)>(game_base + 0x8E1740)(dialog);
            explicit_grid_detail_refresh = false;
            grid_detail_stock_slot.reset();
        }
    }
    if (selected || !stock_menu_busy(dialog)) sync_stock_cursor(dialog, state);
    if (!focus.open_requested) sync_grid_title(dialog, state, selected);
    if (focus.grid_exit_sound) play_equipment_sound(EquipmentSound::grid_move);
    if (log_file == INVALID_HANDLE_VALUE) return;
    static Observed previous;
    static std::uint64_t previous_frame = 0;
    static std::uintptr_t previous_dialog = 0;
    const auto address = reinterpret_cast<std::uintptr_t>(dialog);
    const auto now = GetTickCount64();

    AcquireSRWLockExclusive(&log_lock);
    if (state != previous || address != previous_dialog || now - previous_frame > 1500) {
        char line[200]{};
        const auto count = std::snprintf(
            line, sizeof line, "%llu row=%d slot=%d readable=%u talismans=%08lx,%08lx,%08lx,%08lx\r\n",
            static_cast<unsigned long long>(now), state.row, state.slot,
            static_cast<unsigned>(state.items_valid),
            static_cast<unsigned long>(state.talismans[0]), static_cast<unsigned long>(state.talismans[1]),
            static_cast<unsigned long>(state.talismans[2]), static_cast<unsigned long>(state.talismans[3]));
        if (count > 0 && count < sizeof line) output(line, static_cast<DWORD>(count));
    }
    previous = state;
    previous_dialog = address;
    previous_frame = now;
    ReleaseSRWLockExclusive(&log_lock);
}

bool read_game_bytes(void*, std::uintptr_t address, std::span<std::byte> bytes) noexcept {
    SIZE_T count{};
    return address >= 0x10000 && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address),
        bytes.data(), bytes.size(), &count) && count == bytes.size();
}

struct LiveExtraTrial {
    using Controller = sixslots::NativeEffectController;
    Controller effects;
    Controller::Owner owner{};
    sixslots::Extras equipped{};
    std::optional<sixslots::CharacterKey> character;
    std::array<char16_t, 16> name{};
    bool restored{};
    std::uint64_t next_restore_attempt{};
};

thread_local LiveExtraTrial extras;

struct PendingNativeSwap {
    LiveExtraTrial::Controller::Owner owner;
    sixslots::Native before;
    sixslots::Native after;
    sixslots::Slot extra;
    sixslots::Item old_extra;
    sixslots::Item new_extra;
    std::uint64_t expires;
};

thread_local std::optional<PendingNativeSwap> pending_native_swap;

struct PublishedWeight {
    std::uintptr_t data{};
    std::uintptr_t player{};
    std::uintptr_t manager{};
    std::uint64_t mass{};
};
PublishedWeight published_weight;
thread_local std::optional<sixslots::pouch_progression::Status> pouch_status;
thread_local std::uint64_t next_pouch_check{};
SRWLOCK native_limit_lock = SRWLOCK_INIT;
std::uintptr_t native_limit_owner{};
unsigned native_limit_dlc{};

void publish_native_limit(std::uintptr_t player_data, unsigned pouches) noexcept {
    AcquireSRWLockExclusive(&native_limit_lock);
    native_limit_owner = player_data;
    native_limit_dlc = pouches;
    ReleaseSRWLockExclusive(&native_limit_lock);
}

unsigned native_slot_limit(void* equipment) noexcept {
    const auto original = reinterpret_cast<unsigned (*)(void*)>(game_base + 0x247890);
    const auto stock_count = original(equipment);
    const auto address = reinterpret_cast<std::uintptr_t>(equipment);
    AcquireSRWLockShared(&native_limit_lock);
    const bool local = native_limit_owner && address == native_limit_owner + 0x2B0;
    const auto added = native_limit_dlc;
    ReleaseSRWLockShared(&native_limit_lock);
    return sixslots::pouch_progression::native_capacity(stock_count, added, local, fixed_six_slots);
}


unsigned available_slots() noexcept {
    if (fixed_six_slots) return sixslots::pouch_progression::fixed_slots.available();
    return pouch_status ? pouch_status->available() : 1u;
}

bool supplemental_unlocked(sixslots::Slot slot) noexcept {
    return available_slots() >= (slot == sixslots::Slot::fifth ? 5u : 6u);
}

std::optional<sixslots::pouch_progression::Status> read_pouch_progress(std::uintptr_t player_data) noexcept {
    using namespace sixslots::pouch_progression;
    if (fixed_six_slots && player_data) return fixed_slots;
    std::uint8_t vanilla{};
    std::int32_t last_record{};
    // Stock pouch update at 24E8EB calls this inventory function and records
    // the highest native pouch count in PlayerGameData's C6 byte.
    const auto bag = player_data + 0x408;
    if (!player_data || !read(player_data + 0xC6, vanilla) ||
        !read(bag + 0x80, last_record) || last_record < -1 || last_record >= 8192) return {};
    const auto count = reinterpret_cast<unsigned (*)(const void*, const std::uint32_t*)>(
        game_base + 0x24C1B0);
    const auto held = [&](std::uint32_t id) {
        const auto item = 0x40000000u | id;
        return count(reinterpret_cast<const void*>(bag), &item);
    };
    return status_from_game(vanilla, held(trina_pouch_id), held(ansbach_pouch_id));
}

std::optional<sixslots::Extras> persistable_extras(const sixslots::Extras& equipped, const sixslots::Native& observed) {
    using namespace sixslots;
    if (!extras.character || !pouch_status) return {};
    const auto previous = load(test_state_root, *extras.character, &observed);
    if (previous.status != ReadStatus::loaded && previous.status != ReadStatus::absent) return {};
    return pouch_progression::preserve_dormant(equipped, previous.extra, available_slots());
}

bool save_available_extras(const sixslots::Extras& equipped, const sixslots::Native& observed) {
    const auto values = persistable_extras(equipped, observed);
    return values && sixslots::store(test_state_root, *extras.character, *values);
}


void publish_weight(PublishedWeight value) noexcept {
    AcquireSRWLockExclusive(&weight_lock);
    published_weight = value;
    ReleaseSRWLockExclusive(&weight_lock);
}

std::uintptr_t accessory_row(sixslots::ItemId id) noexcept {
    struct Param {
        std::int32_t id{-1};
        std::uint32_t padding{};
        std::uintptr_t row{};
    };
    static_assert(sizeof(Param) == 16);
    using Lookup = void* (*)(Param*, std::int32_t);
    const auto lookup = reinterpret_cast<Lookup>(game_base + 0xD24CE0);
    Param param{};
    lookup(&param, static_cast<std::int32_t>(id));
    return param.row;
}

std::optional<std::uint16_t> accessory_icon(sixslots::ItemId id) noexcept {
    std::uint16_t icon{};
    const auto row = accessory_row(id);
    if (!row || !read(row + 38, icon) || !icon) return std::nullopt;
    return icon;
}

sixslots::Extras visible_items() noexcept {
    std::uintptr_t world{}, player{}, manager{}, root{}, data{};
    if (!extras.owner.player || !read(game_base + 0x3D6D018, world) ||
        !read(world + 0x1E508, player) || reinterpret_cast<void*>(player) != extras.owner.player ||
        !read(player + 0x178, manager) || reinterpret_cast<void*>(manager) != extras.owner.manager ||
        !read(game_base + kGameDataMan, root) || !read(root + kPlayerData, data) ||
        reinterpret_cast<void*>(data) != extras.owner.player_data) return {};
    return extras.equipped;
}

std::optional<sixslots::Talisman> accessory_data(sixslots::ItemId id) noexcept {
    const auto row = accessory_row(id);
    if (!row) return std::nullopt;
    sixslots::Talisman out{};
    out.id = id;
    float weight{};
    std::int16_t group{};
    if (!read(row + 4, out.reference_id) || !read(row + 12, weight) ||
        !read(row + 49, out.reference_type) || !read(row + 72, group) ||
        !read(row + 76, out.resident_effects) || !std::isfinite(weight) || weight < 0 || weight > 100) {
        return std::nullopt;
    }
    out.weight_mg = static_cast<std::uint32_t>(std::lround(weight * 1000000.0));
    out.equip_group = group;
    return out;
}

std::vector<sixslots::Talisman> equipped_catalogue(const sixslots::Native& native,
    const sixslots::Extras& supplemental, sixslots::Item selected = {}) {
    using namespace sixslots;
    std::vector<Talisman> catalogue;
    catalogue.reserve(native.size() + supplemental.size() + 1);
    const auto add = [&](Item entry) {
        if (!entry || std::ranges::find(catalogue, *entry, &Talisman::id) != catalogue.end()) return;
        if (auto row = accessory_data(*entry)) catalogue.push_back(*row);
    };
    for (const auto entry : native) add(entry);
    for (const auto entry : supplemental) add(entry);
    add(selected);
    return catalogue;
}

bool stock_owns_effect(void* player, std::int32_t effect) noexcept {
    const auto stock_has_no_owner = reinterpret_cast<bool (*)(void*, std::int32_t)>(game_base + 0x658040);
    return !stock_has_no_owner(player, effect);
}

void forget_live_owner() noexcept {
    extras.effects.abandon();
    extras.owner = {};
    extras.equipped = {};
    extras.character.reset();
    extras.restored = false;
    extras.next_restore_attempt = 0;
    pouch_status.reset();
    next_pouch_check = 0;
    publish_native_limit(0, 0);
    publish_weight({});
}

bool bind_live_owner() noexcept {
    std::uintptr_t world{}, player{}, player_table{}, manager{}, data_root{}, data{}, stock{}, stock_table{};
    if (!extra_trial || !read(game_base + 0x3D6D018, world) || !read(world + 0x1E508, player) ||
        !read(player, player_table) || player_table != game_base + 0x2A81CB0 ||
        !read(player + 0x178, manager) || !manager ||
        !read(player + 0x600, stock) || !read(stock, stock_table) || stock_table != game_base + 0x2A4EEA8 ||
        !read(game_base + kGameDataMan, data_root) || !read(data_root + kPlayerData, data) || !data) return false;
    const LiveExtraTrial::Controller::Owner owner{
        reinterpret_cast<void*>(player), reinterpret_cast<void*>(manager), reinterpret_cast<void*>(data),
    };
    std::array<char16_t, 16> name{};
    if (!test_state_root.empty() && !read(data + 0x9C, name)) return false;
    if (extras.owner != owner || extras.name != name) {
        LiveExtraTrial::Controller::Methods methods{};
        forget_live_owner();
        extras.name = name;
        if (!read(stock_table, methods) || !extras.effects.bind(owner, methods, &stock_owns_effect)) return false;
        extras.owner = owner;
    }
    return true;
}

bool shares_stock_effect(const sixslots::Talisman& row) noexcept {
    const auto has_owner = [&](const std::int32_t id) { return id > 0 && stock_owns_effect(extras.owner.player, id); };
    return std::ranges::any_of(row.resident_effects, has_owner) || (row.reference_type == 2 && has_owner(row.reference_id));
}

std::optional<sixslots::CharacterKey> test_character_key(std::u16string_view name) {
    wchar_t roaming[32768]{};
    const auto length = GetEnvironmentVariableW(L"APPDATA", roaming, static_cast<DWORD>(std::size(roaming)));
    if (!length || length >= std::size(roaming)) return {};
    std::optional<sixslots::CharacterKey> match;
    const auto root = std::filesystem::path(roaming) / L"EldenRing";
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (!entry.is_directory()) continue;
        const auto text = entry.path().filename().string();
        std::uint64_t account{};
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), account);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) continue;
        std::ifstream file(entry.path() / L"ER0000.sl2", std::ios::binary);
        if (!file) continue;
        if (const auto key = sixslots::identify_saved_character(file, account, name)) {
            if (match) return {};
            match = key;
        }
    }
    return match;
}

void publish_equipped_mass(std::uint64_t mass) noexcept {
    publish_weight({reinterpret_cast<std::uintptr_t>(extras.owner.player_data),
        reinterpret_cast<std::uintptr_t>(extras.owner.player), reinterpret_cast<std::uintptr_t>(extras.owner.manager), mass});
}

void restore_trial_slots(bool from_world) noexcept {
    using namespace sixslots;
    if (test_state_root.empty() || !bind_live_owner()) return;
    const auto data = reinterpret_cast<std::uintptr_t>(extras.owner.player_data);
    const auto now = GetTickCount64();
    if (now >= next_pouch_check) {
        next_pouch_check = now + 100;
        const auto current = read_pouch_progress(data);
        if (current != pouch_status) {
            pouch_status = current;
            publish_native_limit(data, current ? current->dlc() : 0);
            extras.restored = false;
            extras.next_restore_attempt = 0;
            focus.refresh_icons = true;
            candidate_cache.dialog = nullptr;
            // Drop live effects and weight for newly locked slots immediately, even
            // if character identification or a later disk read is temporarily unavailable.
            const auto permitted = pouch_progression::mask_locked(extras.equipped, available_slots());
            if (permitted != extras.equipped) {
                const auto catalogue = equipped_catalogue({}, permitted);
                const auto mass = added_mass_mg(permitted, catalogue);
                if (mass && extras.effects.publish(extras.owner, permitted)) {
                    extras.equipped = permitted;
                    publish_equipped_mass(*mass);
                } else {
                    extras.effects.publish(extras.owner, {});
                    extras.equipped = {};
                    publish_equipped_mass(0);
                }
            }
            char line[120]{};
            const auto length = std::snprintf(line, sizeof line, "Pouch progression: native=%u DLC=%u available=%u.\r\n",
                current ? current->native : 0, current ? current->dlc() : 0, available_slots());
            if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
        }
    }
    if (extras.restored || !pouch_status || pending_native_swap || now < extras.next_restore_attempt) return;
    extras.next_restore_attempt = now + 1500;
    try {
        const auto inventory = read_native_inventory(&read_game_bytes, nullptr, data);
        if (!inventory) return;
        const auto count = std::ranges::find(extras.name, u'\0') - extras.name.begin();
        extras.character = test_character_key({extras.name.data(), static_cast<std::size_t>(count)});
        if (!extras.character) {
            output("Save trial: active character did not match one game save slot.\r\n");
            return;
        }
        const auto saved = load(test_state_root, *extras.character, &inventory->equipped);
        if (saved.status == ReadStatus::absent) {
            extras.restored = true;
            return;
        }
        if (saved.status != ReadStatus::loaded) {
            extras.character.reset();
            return;
        }
        const auto catalogue = equipped_catalogue(inventory->equipped, saved.extra);
        auto desired = reconcile(pouch_progression::mask_locked(saved.extra, available_slots()), inventory->view(catalogue));
        for (auto& item : desired) {
            if (!item) continue;
            const auto row = std::ranges::find(catalogue, *item, &Talisman::id);
            if (row == catalogue.end() || shares_stock_effect(*row)) item.reset();
        }
        const auto mass = added_mass_mg(desired, catalogue);
        if (mass && extras.effects.publish(extras.owner, desired)) {
            extras.equipped = desired;
            extras.restored = true;
            focus.refresh_icons = true;
            publish_equipped_mass(*mass);
            if (from_world) output("Save trial: supplemental equipment restored after loading the world.\r\n");
            else output("Save trial: supplemental equipment restored from the equipment page.\r\n");
        } else {
            extras.effects.publish(extras.owner, {});
        }
    } catch (...) {
        extras.character.reset();
    }
}

void stay_update(void* step, void* context) noexcept {
    original_stay_update(step, context);
    const auto equipment_thread = last_equipment_thread.load(std::memory_order_relaxed);
    if (equipment_thread && equipment_thread != GetCurrentThreadId()) return;

    struct ReadyPlayer {
        std::uintptr_t player;
        std::uintptr_t manager;
        std::uint64_t since;
    };
    static ReadyPlayer ready{};
    static std::uint64_t next_check{};
    const auto now = GetTickCount64();
    if (now < next_check) return;
    next_check = now + 100;
    std::uint32_t state{};
    std::uintptr_t world{}, player{}, manager{};
    if (!read(reinterpret_cast<std::uintptr_t>(step) + 0x48, state)) return;
    if (!read(game_base + 0x3D6D018, world) || (world && !read(world + 0x1E508, player))) return;
    if (!player) {
        ready = {};
        if (extras.owner.player) forget_live_owner();
        return;
    }
    // The game's stay step remains in state 6 while the local world is active.
    constexpr std::uint32_t in_game = 6;
    if (state != in_game || !read(player + 0x178, manager) || !manager) {
        ready = {};
        return;
    }
    if (ready.player != player || ready.manager != manager) ready = {player, manager, now};
    if (now - ready.since >= 500) restore_trial_slots(true);
}

bool change_trial_slot(sixslots::Slot slot, sixslots::Item item, bool persist) noexcept {
    using namespace sixslots;
    if (!bind_live_owner() || !extras.character || !supplemental_unlocked(slot) || (persist && pending_native_swap)) return false;
    const auto data = reinterpret_cast<std::uintptr_t>(extras.owner.player_data);
    try {
        const auto inventory = read_native_inventory(&read_game_bytes, nullptr, data);
        if (!inventory) return false;
        const auto catalogue = equipped_catalogue(inventory->equipped, extras.equipped, item);
        const auto snapshot = inventory->view(catalogue);
        const auto desired = choose_equipment(reconcile(extras.equipped, snapshot),
            slot == Slot::fifth ? 4u : 5u, item, snapshot);
        if (!desired.accepted()) {
            AcquireSRWLockExclusive(&log_lock);
            output("Equip trial: accessory rejected by the inventory or equipment rules.\r\n");
            ReleaseSRWLockExclusive(&log_lock);
            return false;
        }
        if (desired.native != inventory->equipped) {
            AcquireSRWLockExclusive(&log_lock);
            output("Equip trial: swapping with a stock slot requires the stock equipment transaction.\r\n");
            ReleaseSRWLockExclusive(&log_lock);
            return false;
        }
        if (item && desired.extras != extras.equipped) {
            const auto row = std::ranges::find(catalogue, *item, &Talisman::id);
            if (row == catalogue.end()) return false;
            if (shares_stock_effect(*row)) {
                AcquireSRWLockExclusive(&log_lock);
                output("Equip trial: a stock effect already owns an effect from that accessory.\r\n");
                ReleaseSRWLockExclusive(&log_lock);
                return false;
            }
        }
        const auto mass = added_mass_mg(desired.extras, catalogue);
        if (!mass) return false;
        const auto old = extras.equipped;
        bool applied = extras.effects.publish(extras.owner, desired.extras);
        if (applied && persist && extras.character && desired.extras != old) {
            try { applied = save_available_extras(desired.extras, inventory->equipped); }
            catch (...) { applied = false; }
            if (!applied) output("Save trial: write failed; reverting supplemental equipment.\r\n");
        }
        if (applied) {
            extras.equipped = desired.extras;
            publish_equipped_mass(*mass);
        }
        else extras.effects.publish(extras.owner, old);
        AcquireSRWLockExclusive(&log_lock);
        char line[160]{};
        const auto length = std::snprintf(line, sizeof line, "Equip trial: slot=%u accessory=%u committed=%u recorded-mass-mg=%llu\r\n",
            slot == Slot::fifth ? 5u : 6u, item.value_or(0), static_cast<unsigned>(applied),
            static_cast<unsigned long long>(*mass));
        if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
        ReleaseSRWLockExclusive(&log_lock);
        return applied;
    } catch (...) {
        AcquireSRWLockExclusive(&log_lock);
        output("Equip trial: could not read a coherent equipment state.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
        return false;
    }
}

void finish_native_swap() noexcept {
    if (!pending_native_swap) return;
    const auto plan = *pending_native_swap;
    std::uintptr_t world{}, player{}, manager{}, root{}, data{};
    if (!read(game_base + 0x3D6D018, world) || !read(world + 0x1E508, player) ||
        reinterpret_cast<void*>(player) != plan.owner.player || !read(player + 0x178, manager) ||
        reinterpret_cast<void*>(manager) != plan.owner.manager ||
        !read(game_base + kGameDataMan, root) || !read(root + kPlayerData, data) ||
        reinterpret_cast<void*>(data) != plan.owner.player_data) {
        pending_native_swap.reset();
        return;
    }
    std::array<std::uint32_t, 4> raw{};
    if (!read(data + kEquippedAccessories, raw)) return;
    sixslots::Native observed{};
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != 0xFFFFFFFFu) observed[i] = raw[i];
    }
    const bool committed = observed == plan.after;
    if (!committed && observed == plan.before && GetTickCount64() < plan.expires) return;
    const auto destination = committed ? plan.new_extra : plan.old_extra;
    if (destination) change_trial_slot(plan.extra, destination, false);
    const auto index = plan.extra == sixslots::Slot::fifth ? 0u : 1u;
    if (!committed || extras.equipped[index] == destination || GetTickCount64() >= plan.expires) {
        if (extras.equipped[index] == destination && (committed || observed == plan.before) && extras.character) {
            try {
                if (!save_available_extras(extras.equipped, observed)) {
                    output("Cross swap: final save deferred; recovery record retained.\r\n");
                }
            } catch (...) { output("Cross swap: final save deferred; recovery record retained.\r\n"); }
        }
        AcquireSRWLockExclusive(&log_lock);
        if (committed && extras.equipped[index] == destination) output("Cross swap: both slot values confirmed.\r\n");
        else output("Cross swap: did not confirm both slot values.\r\n");
        ReleaseSRWLockExclusive(&log_lock);
        if (committed && extras.equipped[index] == destination && focus.candidate_page &&
            focus.confirming_page == focus.candidate_page) {
            debounce_candidate_confirmation(focus.candidate_page, true);
        }
        pending_native_swap.reset();
    }
}

bool queue_native_swap(void* self, void* result, void* filter, void* item, void* dialog,
                       std::optional<sixslots::Slot> supplemental) {
    using namespace sixslots;
    if (!cross_swap_trial || !result || !dialog || !extras.owner.player_data) return false;
    std::uintptr_t table{}, dialog_table{};
    const auto address = reinterpret_cast<std::uintptr_t>(self);
    const auto request = reinterpret_cast<std::uintptr_t>(filter);
    std::int32_t stock_slot{};
    std::uint32_t encoded{};
    if (!read(address, table) || table != game_base + 0x2AC1A10 ||
        !read(reinterpret_cast<std::uintptr_t>(dialog), dialog_table) || dialog_table != game_base + kCandidateDialogTable ||
        (request & 3) != 0 || !read(request + 4, stock_slot) || stock_slot < 17 || stock_slot > 20 ||
        !read(reinterpret_cast<std::uintptr_t>(item) + 0x4C, encoded)) return false;
    const auto accessory = decode_accessory(encoded);
    if (!accessory) return false;
    const auto old_extras = visible_items();
    const auto old_extra = std::ranges::find(old_extras, accessory);
    if (!supplemental && old_extra == old_extras.end()) return false;
    if (!supplemental && !focus.intent.take(dialog, stock_talisman_tab(dialog), GetTickCount64())) {
        *static_cast<void**>(result) = nullptr;
        output("Cross swap: ignored native request without a fresh decision.\r\n");
        return true;
    }
    *static_cast<void**>(result) = nullptr;
    // The request can retain the previous tab while a stock tab changes.
    // Never move an extra item into that stale native slot.
    if (!supplemental && stock_talisman_tab(dialog) != static_cast<unsigned>(stock_slot - 16)) return true;
    if (pending_native_swap || !extras.character ||
        (supplemental && !supplemental_unlocked(*supplemental)) ||
        (!supplemental && static_cast<unsigned>(stock_slot - 16) > available_slots())) return true;
    const auto extra_index = supplemental ? (*supplemental == Slot::fifth ? 0u : 1u) :
        static_cast<std::size_t>(old_extra - old_extras.begin());
    const auto slot = extra_index == 0 ? Slot::fifth : Slot::sixth;
    const auto inventory = read_native_inventory(&read_game_bytes, nullptr,
        reinterpret_cast<std::uintptr_t>(extras.owner.player_data));
    if (!inventory) return true;
    const auto source = std::ranges::find(inventory->equipped, accessory);
    if (supplemental && source == inventory->equipped.end()) return false;

    const auto base_index = supplemental ? static_cast<std::size_t>(source - inventory->equipped.begin()) :
        static_cast<std::size_t>(stock_slot - 17);
    const auto target = supplemental ? extra_index + 4 : base_index;
    const auto catalogue = equipped_catalogue(inventory->equipped, old_extras, accessory);
    const auto choice = choose_equipment(old_extras, target, accessory, inventory->view(catalogue));
    if (!choice.accepted() || choice.native == inventory->equipped) return true;
    // With an empty destination, reselecting the item in its source slot
    // invokes the stock unequip job. With an occupied destination, put the
    // displaced item into the source slot through the stock equip job.
    auto* replacement = item;
    if (supplemental && choice.native[base_index]) {
        const auto rows = candidate_rows(dialog);
        replacement = rows ? find_candidate(*rows, *choice.native[base_index]) : nullptr;
    }
    if (!replacement) return true;
    if (replacement != item) {
        std::uintptr_t selected_table{}, replacement_table{};
        if (!read(reinterpret_cast<std::uintptr_t>(item) + 8, selected_table) || selected_table != game_base + kEquippedMarkTable ||
            !read(reinterpret_cast<std::uintptr_t>(replacement) + 8, replacement_table) || replacement_table != selected_table) {
            return true;
        }
    }
    const auto before = persistable_extras(old_extras, inventory->equipped);
    if (!before || !prepare_swap(test_state_root, *extras.character, *before, slot, base_index, inventory->equipped[base_index])) {
        output("Cross swap: cannot record exchange; stock job not queued.\r\n");
        return true;
    }
    if (old_extras[extra_index]) change_trial_slot(slot, std::nullopt, false);
    if (extras.equipped[extra_index]) return true;
    pending_native_swap = PendingNativeSwap{extras.owner, inventory->equipped, choice.native,
        slot, old_extras[extra_index], choice.extras[extra_index], GetTickCount64() + 3000};

    // The native callback copies this signed slot index into the job request.
    // Keep the actual candidate object and use the game's stock queue.
    auto* context_slot = reinterpret_cast<volatile LONG*>(request + 4);
    const auto requested = static_cast<LONG>(17 + base_index);
    if (InterlockedCompareExchange(context_slot, requested, stock_slot) != stock_slot) {
        pending_native_swap->expires = 0;
        finish_native_swap();
        return true;
    }
    try {
        original_candidate(self, result, filter, replacement, dialog);
    } catch (...) {
        InterlockedCompareExchange(context_slot, stock_slot, requested);
        pending_native_swap->expires = 0;
        finish_native_swap();
        throw;
    }
    InterlockedCompareExchange(context_slot, stock_slot, requested);
    if (!*static_cast<void**>(result)) {
        pending_native_swap->expires = 0;
        finish_native_swap();
    }
    return true;
}

bool native_choice_conflicts_with_extra(void* request, void* item, void* dialog) {
    using namespace sixslots;
    const auto current = visible_items();
    std::uintptr_t table{};
    std::uint32_t encoded{};
    std::int32_t stock_slot{};
    if (!read(reinterpret_cast<std::uintptr_t>(dialog), table) || table != game_base + kCandidateDialogTable ||
        !read(reinterpret_cast<std::uintptr_t>(request) + 4, stock_slot) || stock_slot < 17 || stock_slot > 20 ||
        !read(reinterpret_cast<std::uintptr_t>(item) + 0x4C, encoded)) return false;
    const auto selected = decode_accessory(encoded);
    if (!selected) return false;
    if (static_cast<unsigned>(stock_slot - 16) > available_slots()) return true;
    if (!current[0] && !current[1]) return false;
    const auto inventory = read_native_inventory(&read_game_bytes, nullptr,
        reinterpret_cast<std::uintptr_t>(extras.owner.player_data));
    if (!inventory) return true;
    const auto index = static_cast<std::size_t>(stock_slot - 17);
    // Let the stock chooser handle unequipping its current item.
    if (inventory->equipped[index] == selected) return false;
    const auto catalogue = equipped_catalogue(inventory->equipped, current, selected);
    const auto proposed = choose_equipment(current, index, selected, inventory->view(catalogue));
    // Cross-slot moves must be accepted by the transaction above. Never allow
    // the base game to equip the same item independently of a live extra slot.
    return !proposed.accepted() || proposed.extras != current;
}

void return_completed_menu_job(void* result) {
    constexpr std::array<std::uint8_t, 10> factory_entry{
        0x48, 0x89, 0x4C, 0x24, 0x08, 0x53, 0x48, 0x83, 0xEC, 0x30,
    };
    constexpr std::array<std::uint8_t, 4> empty_body{0xC2, 0x00, 0x00, 0xCC};
    if (!matches(game_base + 0x7A8580, factory_entry) || !matches(game_base + 0x7A8A80, empty_body)) return;
    // Stock confirmation composes the returned MenuJob with its own menu
    // transition. Our mutation is already complete, so use the native job
    // with an empty body, allocated and released by the game's own runtime.
    reinterpret_cast<void* (*)(void*)>(game_base + 0x7A8580)(result);
}

void debounce_candidate_confirmation(void* dialog, bool committed) noexcept {
    focus.confirming_page = dialog;
    focus.confirmed_at = GetTickCount64();
    focus.close_after_commit = committed;
    focus.dispatched_menu_back = false;
}

std::uint64_t trial_weight_for(void* equipment) noexcept {
    AcquireSRWLockShared(&weight_lock);
    const auto current = published_weight;
    ReleaseSRWLockShared(&weight_lock);
    if (!current.mass || reinterpret_cast<std::uintptr_t>(equipment) != current.data + 0x2B0) return 0;
    std::uintptr_t world{}, player{}, manager{}, data_root{}, data{};
    if (!read(game_base + 0x3D6D018, world) || !world ||
        !read(world + 0x1E508, player) || player != current.player ||
        !read(player + 0x178, manager) || manager != current.manager ||
        !read(game_base + kGameDataMan, data_root) || !data_root ||
        !read(data_root + kPlayerData, data) || data != current.data) return 0;
    return current.mass;
}

void* candidate_job(void* self, void* result, void* filter, void* item, void* dialog) {
    std::uintptr_t table{};
    const bool supplemental = candidate_trial && focus.open_requested && result &&
        (focus.candidate_page == dialog || (!focus.candidate_page &&
           read(reinterpret_cast<std::uintptr_t>(dialog), table) && table == game_base + kCandidateDialogTable));
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool confirming = caller == game_base + 0x8F0B45;
    if (confirming && result && (cancelled_candidate_frame == dialog || focus.cancel_guard.blocked(dialog))) {
        *static_cast<void**>(result) = nullptr;
        return result;
    }
    if (!supplemental && confirming && result) {
        std::int32_t requested_stock_slot{};
        const auto active_tab = stock_talisman_tab(dialog);
        if (active_tab && read(reinterpret_cast<std::uintptr_t>(filter) + 4, requested_stock_slot) &&
            requested_stock_slot >= 17 && requested_stock_slot <= 20 &&
            (focus.shoulder_destination || static_cast<unsigned>(requested_stock_slot - 16) != active_tab)) {
            // A shoulder transition can leave the request on its previous tab.
            // Cancel before the stock callback can write equipment to that slot.
            *static_cast<void**>(result) = nullptr;
            return result;
        }
    }
    if (supplemental) {
        // Check before queuing any native removal or persisting a swap.
        const auto now = GetTickCount64();
        const bool allowed = confirming && focus.candidate_page == dialog &&
            focus.requested_slot && supplemental_unlocked(*focus.requested_slot) &&
            !(focus.candidate_buttons & XINPUT_GAMEPAD_B) && !focus.shoulder_destination &&
            !focus.candidate_initial_focus.pending &&
            !(focus.confirming_page == dialog && now - focus.confirmed_at < 750) &&
            focus.intent.take(dialog, active_talisman_tab(dialog), now);
        if (!allowed) {
            *static_cast<void**>(result) = nullptr;
            if (confirming) output("Candidate: ignored request without a fresh decision.\r\n");
            return result;
        }
    }
    try {
        if (confirming && !focus.shoulder_destination &&
            queue_native_swap(self, result, filter, item, dialog, supplemental ? focus.requested_slot : std::nullopt)) {
            if (supplemental && confirming && *static_cast<void**>(result)) debounce_candidate_confirmation(dialog, false);
            return result;
        }
        if (!supplemental && result && native_choice_conflicts_with_extra(filter, item, dialog)) {
            *static_cast<void**>(result) = nullptr;
            AcquireSRWLockExclusive(&log_lock);
            output("Equip trial: stock choice conflicts with supplemental equipment.\r\n");
            ReleaseSRWLockExclusive(&log_lock);
            return result;
        }
    } catch (...) {
        if (result) *static_cast<void**>(result) = nullptr;
        return result;
    }
    if (supplemental) {
        // The result is an out-parameter for a newly constructed nullable
        // DLReferencePointer<MenuJob>. A dry run never queues the stock job.
        *static_cast<void**>(result) = nullptr;
        selected_candidate(dialog);
        std::array<std::uint32_t, 3> fields{};
        const bool read_item = read(reinterpret_cast<std::uintptr_t>(item) + 0x48, fields);
        const auto accessory = read_item ? sixslots::decode_accessory(fields[1]) : std::nullopt;
        bool carried{};
        bool native_duplicate{};
        std::uintptr_t manager{}, data{}, current_data{};
        if (accessory && read(game_base + kGameDataMan, manager) && manager &&
            read(manager + kPlayerData, data) && data) {
            try {
                const auto inventory = sixslots::read_native_inventory(&read_game_bytes, nullptr, data);
                if (inventory && read(manager + kPlayerData, current_data) && current_data == data) {
                    carried = std::ranges::binary_search(inventory->carried, *accessory);
                    native_duplicate = std::ranges::find(inventory->equipped, accessory) != inventory->equipped.end();
                }
            } catch (...) {
                carried = false;
            }
        }
        AcquireSRWLockExclusive(&log_lock);
        char line[220]{};
        std::array<std::int32_t, 3> selector_fields{};
        read(reinterpret_cast<std::uintptr_t>(filter), selector_fields);
        const auto length = std::snprintf(line, sizeof line,
            "Candidate trial: suppressed stock job caller=%llX accessory=%u carried=%u already-native=%u selector=%d,%d,%d\r\n",
            static_cast<unsigned long long>(caller >= game_base ? caller-game_base : 0),
            accessory.value_or(0), static_cast<unsigned>(carried), static_cast<unsigned>(native_duplicate),
            selector_fields[0], selector_fields[1], selector_fields[2]);
        if (length > 0 && static_cast<std::size_t>(length) < sizeof line) output(line, static_cast<DWORD>(length));
        ReleaseSRWLockExclusive(&log_lock);
        if (extra_trial && focus.requested_slot && accessory && carried) {
            const auto current = visible_items();
            const auto index = *focus.requested_slot == sixslots::Slot::fifth ? 0u : 1u;
            // In the stock selector, confirming the item in the current slot
            // toggles it off. An item in a different slot is a move or swap.
            const bool applied = change_trial_slot(*focus.requested_slot,
                current[index] == accessory ? std::nullopt : accessory);
            if (applied && confirming) {
                // Confirmation can repaint the current row before the candidate
                // frame returns. Give that repaint the committed slot values.
                if (focus.candidate_page == dialog && paint.target == index + 4) {
                    paint = candidate_paint(dialog);
                }
                return_completed_menu_job(result);
                play_equipment_sound(current[index] == accessory ? EquipmentSound::remove : EquipmentSound::equip);
                debounce_candidate_confirmation(dialog, true);
            }
        }
        return result;
    }
    const auto now = GetTickCount64();
    if (last_equipment_thread.load(std::memory_order_relaxed) == GetCurrentThreadId() &&
        now - last_equipment_tick.load(std::memory_order_relaxed) <= 100) {
        AcquireSRWLockExclusive(&log_lock);
        char line[80]{};
        const auto count = std::snprintf(line, sizeof line, "%llu candidate-job dispatched\r\n",
                                         static_cast<unsigned long long>(now));
        if (count > 0 && count < sizeof line) output(line, static_cast<DWORD>(count));
        ReleaseSRWLockExclusive(&log_lock);
    }
    return original_candidate(self, result, filter, item, dialog);
}

bool supported_game(std::uintptr_t base) noexcept {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew <= 0 || dos.e_lfanew >= 0x1000 ||
        !read(base + static_cast<std::uintptr_t>(dos.e_lfanew), nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.FileHeader.TimeDateStamp != kTimeStamp || nt.OptionalHeader.SizeOfImage != kImageSize) {
        return false;
    }
    constexpr std::array<std::uint8_t, 11> update{0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48};
    constexpr std::array<std::uint8_t, 7> getter{0x8B, 0x81, 0xD4, 0, 0, 0, 0xC3};
    constexpr std::array<std::uint8_t, 10> accessories{0x8D, 0x42, 0x11, 0x48, 0x63, 0xD0, 0x8B, 0x44, 0x91, 0x7C};
    std::uintptr_t installed{};
    return matches(base + kEquipDialogFrame, update) && matches(base + 0x73B120, getter) &&
        matches(base + 0x3BE580, accessories) &&
        read(base + kEquipDialogVtableFrame, installed) && installed == base + kEquipDialogFrame;
}

template <class Method>
bool attach(std::uintptr_t table_entry, Method original, Method replacement) noexcept {
    auto* entry = reinterpret_cast<void* volatile*>(game_base + table_entry);
    auto* page = const_cast<void**>(entry);
    DWORD protection{};
    if (!VirtualProtect(page, sizeof(*entry), PAGE_READWRITE, &protection)) return false;
    void* expected = reinterpret_cast<void*>(original);
    void* prior = InterlockedCompareExchangePointer(entry, reinterpret_cast<void*>(replacement), expected);
    DWORD ignored{};
    VirtualProtect(page, sizeof(*entry), protection, &ignored);
    return prior == expected;
}

std::filesystem::path module_path(HMODULE module) {
    wchar_t path[32768]{};
    const auto size = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    return size > 0 && size < std::size(path) ? std::filesystem::path(path) : std::filesystem::path{};
}

DWORD WINAPI start(void* address) noexcept {
    const auto self = static_cast<HMODULE>(address);
    const auto main = GetModuleHandleW(nullptr);
    try {
        if (_wcsicmp(module_path(main).filename().c_str(), L"eldenring.exe") != 0) return 0;
        const auto folder = module_path(self).parent_path();
        if (folder.empty() || !std::filesystem::is_regular_file(folder / "ER6SlotEquipmentTrace.enable")) return 0;
        fixed_six_slots = !std::filesystem::is_regular_file(folder / "QuestProgression.enable");
        std::error_code diagnostic_error;
        if (std::filesystem::is_regular_file(folder / "ER6SlotDiagnostics.enable", diagnostic_error)) {
            log_file = CreateFileW((folder / "ER6SlotEquipmentTrace.log").c_str(), FILE_APPEND_DATA,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        game_base = reinterpret_cast<std::uintptr_t>(main);
        constexpr wchar_t default_save_path[] = L"%s/EldenRing/%s/";
        std::array<wchar_t, std::size(default_save_path)> path_profile{};
        if (std::filesystem::is_regular_file(folder / "ER6SlotPersistenceTest.enable") &&
            read(game_base + 0x2BDFC68, path_profile) &&
            std::ranges::equal(path_profile, default_save_path)) test_state_root = folder / "state";
        HMODULE pinned{};
        if (!supported_game(game_base)) {
            output("Disabled: executable build or equipment vtable does not match.\r\n");
        } else if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                       reinterpret_cast<const wchar_t*>(self), &pinned)) {
            output("Disabled: could not attach to equipment vtable.\r\n");
        } else {
            constexpr std::array<std::uint8_t, 9> inventory_count{
                0x40, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x40};
            const bool pouch_support = !test_state_root.empty() &&
                matches(game_base + 0x24C1B0, inventory_count) &&
                redirect_calls(std::array{0x85FB4Cu, 0x8DF551u}, 0x247890,
                               reinterpret_cast<std::uintptr_t>(&native_slot_limit));
            if (!pouch_support) {
                output("Disabled: default save or pouch inventory integration unavailable.\r\n");
                return 0;
            }
            grid_detail_preview = install_grid_detail_preview();
            if (grid_detail_preview) output("Started: supplemental grid item detail preview.\r\n");
            original_frame = reinterpret_cast<Frame>(game_base + kEquipDialogFrame);
            original_candidate = reinterpret_cast<OpenCandidateJob>(game_base + kCandidateJob);
            constexpr std::array<std::uint8_t, 5> resolver{0x4C, 0x89, 0x44, 0x24, 0x18};
            constexpr std::array<std::uint8_t, 5> release{0x48, 0x89, 0x4C, 0x24, 0x08};
            constexpr std::array<std::uint8_t, 6> visibility{0x40, 0x53, 0x48, 0x83, 0xEC, 0x20};
            focus_trial = std::filesystem::is_regular_file(folder / "ER6SlotFocusTest.enable") &&
                matches(game_base + 0x74B5F0, resolver) && matches(game_base + 0xD82CF0, release) &&
                matches(game_base + 0x734640, visibility);
            if (!attach<Frame>(kEquipDialogVtableFrame, original_frame, &frame)) {
                output("Disabled: could not attach to equipment vtable.\r\n");
            } else {
                constexpr std::array<std::uint8_t, 10> job{
                    0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x48, 0x83, 0xEC, 0x40};
                const bool candidate_attached = matches(game_base + kCandidateJob, job) &&
                    attach(kCandidateVtableJob, original_candidate, &candidate_job);
                constexpr std::array<std::uint8_t, 5> frame_code{0x40, 0x55, 0x57, 0x41, 0x56};
                constexpr std::array<std::uint8_t, 9> opener{
                    0x40, 0x57, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00};
                original_candidate_frame = reinterpret_cast<Frame>(game_base + kCandidateFrame);
                candidate_trial = focus_trial && candidate_attached &&
                    std::filesystem::is_regular_file(folder / "ER6SlotCandidateTest.enable") &&
                    matches(game_base + kCandidateFrame, frame_code) &&
                    matches(game_base + kOpenStockCandidate, opener) &&
                    attach<Frame>(kCandidateFrameEntry, original_candidate_frame, &candidate_frame);
                AcquireSRWLockExclusive(&log_lock);
                output("Started: EquipDialog stock frame observer.\r\n");
                if (candidate_attached) output("Started: candidate-job observer.\r\n");
                else output("Candidate-job observer unavailable.\r\n");
                if (candidate_trial) output("Started: supplemental candidate list trial (no stock equip).\r\n");
                if (candidate_trial) {
                    original_compact_tab_refresh = reinterpret_cast<RefreshCandidateTab>(game_base + 0x8E2E20);
                    original_full_tab_refresh = reinterpret_cast<RefreshCandidateTab>(game_base + 0x8E39E0);
                    const bool compact = attach<RefreshCandidateTab>(
                        kCompactTabTable + 0x48, original_compact_tab_refresh, &refresh_compact_tab);
                    const bool full = attach<RefreshCandidateTab>(
                        kFullTabTable + 0x48, original_full_tab_refresh, &refresh_full_tab);
                    if (compact && full) output("Started: title repair during native candidate refresh.\r\n");
                }
                constexpr std::array<std::uint8_t, 4> controller_update{0x40, 0x53, 0x48, 0x83};
                constexpr std::array<std::uint8_t, 6> accessory_lookup{0x40, 0x57, 0x48, 0x83, 0xEC, 0x40};
                constexpr std::array<std::uint8_t, 6> stock_owner{0x40, 0x53, 0x55, 0x41, 0x56, 0x48};
                extra_trial = candidate_trial && std::filesystem::is_regular_file(folder / "ER6SlotEquipTest.enable") &&
                    matches(game_base + 0x4FF870, controller_update) &&
                    matches(game_base + 0xD24CE0, accessory_lookup) && matches(game_base + 0x658040, stock_owner);
                if (extra_trial) output("Started: temporary supplemental equipment trial.\r\n");
                constexpr std::array<std::uint8_t, 8> marker_entry{0x48, 0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x81};
                original_equipped_mark = reinterpret_cast<PaintEquipped>(game_base + kEquippedMarkPaint);
                if (extra_trial && matches(game_base + kEquippedMarkPaint, marker_entry) &&
                    attach(kEquippedMarkTable + 8, original_equipped_mark, &equipped_mark)) {
                    output("Started: equipped markers in the native item list.\r\n");
                }
                constexpr std::array<std::uint8_t, 7> action_entry{0x44, 0x8B, 0x49, 0x08, 0x4C, 0x8B, 0xC1};
                original_menu_action_pressed = reinterpret_cast<MenuActionPressed>(game_base + 0x75E780);
                const bool auto_return = std::filesystem::is_regular_file(folder / "ER6SlotMenuReturnTest.enable");
                const bool trace_shoulders = std::filesystem::is_regular_file(folder / "ER6SlotCandidateShoulderTrace.enable");
                const bool navigate_shoulders = std::filesystem::is_regular_file(folder / "ER6SlotCandidateShoulderNavigation.enable");
                if (extra_trial && (auto_return || trace_shoulders || navigate_shoulders) &&
                    matches(game_base + 0x75E780, action_entry) &&
                    attach<MenuActionPressed>(0x2A9E568, original_menu_action_pressed, &menu_action_pressed)) {
                    trace_candidate_shoulders = trace_shoulders;
                    candidate_auto_return = auto_return;
                    candidate_shoulder_navigation = navigate_shoulders;
                    if (auto_return) output("Started: automatic stock candidate close after supplemental confirmation.\r\n");
                    if (trace_shoulders) output("Started: passive candidate shoulder observer.\r\n");
                }
                cross_swap_trial = extra_trial && std::filesystem::is_regular_file(folder / "ER6SlotCrossSwapTest.enable");
                constexpr std::array<std::uint8_t, 5> stay_entry{0xE9, 0x1B, 0, 0, 0};
                if (!test_state_root.empty() && extra_trial &&
                    std::filesystem::is_regular_file(folder / "ER6SlotWorldRestoreTest.enable") &&
                    matches(game_base + kStayStepUpdate, stay_entry)) {
                    original_stay_update = reinterpret_cast<StayUpdate>(game_base + kStayStepUpdate);
                    if (attach<StayUpdate>(kStayStepVtableUpdate, original_stay_update, &stay_update)) {
                        output("Started: restore supplemental equipment after world load.\r\n");
                    }
                }
                ReleaseSRWLockExclusive(&log_lock);
                return 0;
            }
        }
        if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
        log_file = INVALID_HANDLE_VALUE;
    } catch (...) {
        if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
        log_file = INVALID_HANDLE_VALUE;
    }
    return 0;
}
}

extern "C" __declspec(dllexport) std::uint64_t er6_trial_mass_mg(void* equipment) noexcept {
    return trial_weight_for(equipment);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        const auto thread = CreateThread(nullptr, 0, &start, module, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}

