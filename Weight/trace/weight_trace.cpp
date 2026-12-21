#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <utility>

namespace {
using Weight = float (*)(void*);
using ReadTrialMass = std::uint64_t (*)(void*);

constexpr std::uintptr_t kWeight = 0x247B80;
constexpr std::uintptr_t kGameDataMan = 0x3D64FB8;
constexpr std::uintptr_t kPlayerEquipment = 0x2B0;
constexpr std::uint32_t kTestMassMg = 1600000;

constexpr std::array<std::uint8_t, 15> kWeightPrologue{
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18,
};
std::atomic<Weight> original_weight{};
std::uintptr_t game_base{};
HANDLE log_file = INVALID_HANDLE_VALUE;
std::atomic_flag logged_entry{};
std::atomic_flag logged_player{};
ReadTrialMass live_mass{};

struct Caller {
    std::uintptr_t return_rva;
    std::atomic<std::uint64_t> last_extra{std::numeric_limits<std::uint64_t>::max()};
};

std::array callers{
    Caller{0x656CE2}, Caller{0x6574CF}, Caller{0x65757F}, Caller{0x66195B},
    Caller{0x684635}, Caller{0x6880B4}, Caller{0x6881AE}, Caller{0x7C4A85},
    Caller{0x7CB77D}, Caller{0x7CCAE7}, Caller{0xA3B0BA},
};

template <class T>
bool read(std::uintptr_t address, T& result) noexcept {
    SIZE_T count{};
    return address >= 0x10000 &&
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                          &result, sizeof result, &count) && count == sizeof result;
}

bool image_matches() noexcept {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!read(game_base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew <= 0 || dos.e_lfanew >= 0x1000 ||
        !read(game_base + static_cast<std::uintptr_t>(dos.e_lfanew), nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.FileHeader.TimeDateStamp != 0x6AABF7E7 || nt.OptionalHeader.SizeOfImage != 0x5DFD600) {
        return false;
    }
    std::array<std::uint8_t, kWeightPrologue.size()> actual{};
    if (!read(game_base + kWeight, actual) || actual != kWeightPrologue) return false;
    // Verify the gameplay and menu callers against the function entry point.
    for (const auto return_rva : {0x656CE2u, 0x7CB77Du}) {
        std::uint8_t opcode{};
        std::int32_t displacement{};
        if (!read(game_base + return_rva - 5, opcode) || opcode != 0xE8 ||
            !read(game_base + return_rva - 4, displacement) ||
            static_cast<std::int64_t>(return_rva) + displacement != kWeight) return false;
    }
    return true;
}

bool current_equipment(void* equipment) noexcept {
    std::uintptr_t manager{}, player{};
    return read(game_base + kGameDataMan, manager) && read(manager + 8, player) && player &&
        reinterpret_cast<std::uintptr_t>(equipment) == player + kPlayerEquipment;
}

void output(const char* text, DWORD size) noexcept {
    DWORD written{};
    if (log_file != INVALID_HANDLE_VALUE) WriteFile(log_file, text, size, &written, nullptr);
}

template <std::size_t N>
void output(const char (&text)[N]) noexcept {
    output(text, static_cast<DWORD>(N - 1));
}

float weight(void* equipment) noexcept {
    const bool diagnostics = log_file != INVALID_HANDLE_VALUE;
    const bool first_call = diagnostics && !logged_entry.test_and_set(std::memory_order_relaxed);
    if (first_call) output("Weight trial: entered stock weight hook.\r\n");
    const float native = original_weight.load(std::memory_order_acquire)(equipment);
    if (first_call) output("Weight trial: stock weight returned.\r\n");
    if (!std::isfinite(native) || native < 0.0f || !current_equipment(equipment)) return native;

    const bool first_player = diagnostics && !logged_player.test_and_set(std::memory_order_relaxed);
    if (first_player) output("Weight trial: resolved local equipment.\r\n");
    const auto extra = live_mass ? live_mass(equipment) : kTestMassMg;
    if (first_player) output("Weight trial: supplemental mass returned.\r\n");
    if (extra > 200000000) return native;
    const auto total = native + static_cast<float>(extra) / 1000000.0f;
    if (!diagnostics) return total;
    const auto address = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto rva = address >= game_base ? address - game_base : 0;
    for (auto& caller : callers) {
        if (caller.return_rva != rva) continue;
        if (caller.last_extra.exchange(extra, std::memory_order_relaxed) != extra) {
            char line[110]{};
            const auto count = std::snprintf(line, sizeof line, "caller=%llx native=%.3f extra=%.3f total=%.3f\r\n",
                static_cast<unsigned long long>(rva), native, total-native, total);
            if (count > 0 && static_cast<std::size_t>(count) < sizeof line) {
                output(line, static_cast<DWORD>(count));
            }
        }
        break;
    }
    return total;
}

std::filesystem::path module_folder(HMODULE module) {
    wchar_t path[32768]{};
    const auto length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path)) return {};
    return std::filesystem::path(path).parent_path();
}

void absolute_jump(std::uint8_t* location, std::uintptr_t destination) noexcept {
    const std::array<std::uint8_t, 6> jump{0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(location, jump.data(), jump.size());
    std::memcpy(location + jump.size(), &destination, sizeof destination);
}

bool install_weight_hook() noexcept {
    const auto target = game_base + kWeight;
    const auto allocate_near = std::bit_cast<decltype(&VirtualAlloc2)>(
        GetProcAddress(GetModuleHandleW(L"KernelBase.dll"), "VirtualAlloc2"));
    if (!allocate_near) return false;

    // Use an aligned, bounded allocation so the entry can be switched atomically.
    constexpr std::uintptr_t reach = 0x7FFE0000;
    MEM_ADDRESS_REQUIREMENTS range{};
    range.LowestStartingAddress = reinterpret_cast<void*>((target - reach + 0xFFFF) & ~0xFFFFull);
    range.HighestEndingAddress = reinterpret_cast<void*>((target + reach) | 0xFFFFull);
    MEM_EXTENDED_PARAMETER parameter{};
    parameter.Type = MemExtendedParameterAddressRequirements;
    parameter.Pointer = &range;
    auto* bridge = static_cast<std::uint8_t*>(allocate_near(GetCurrentProcess(), nullptr, 0x1000,
        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, &parameter, 1));
    if (!bridge) return false;

    constexpr std::size_t entry_size = 5;
    constexpr std::size_t relay_offset = 32;
    std::memcpy(bridge, kWeightPrologue.data(), entry_size);
    absolute_jump(bridge + entry_size, target + entry_size);
    absolute_jump(bridge + relay_offset, reinterpret_cast<std::uintptr_t>(&weight));
    const auto distance = reinterpret_cast<std::intptr_t>(bridge + relay_offset) -
                          static_cast<std::intptr_t>(target + entry_size);
    DWORD ignored{};
    DWORD old_target{};
    auto* entry = reinterpret_cast<volatile LONG64*>(target);
    if (!std::in_range<std::int32_t>(distance) ||
        !VirtualProtect(bridge, 0x1000, PAGE_EXECUTE_READ, &ignored) ||
        !FlushInstructionCache(GetCurrentProcess(), bridge, 0x1000) ||
        !VirtualProtect(const_cast<LONG64*>(entry), sizeof(LONG64), PAGE_EXECUTE_READWRITE, &old_target)) {
        VirtualFree(bridge, 0, MEM_RELEASE);
        return false;
    }

    LONG64 expected{};
    std::memcpy(&expected, kWeightPrologue.data(), sizeof expected);
    auto patch = std::bit_cast<std::array<std::uint8_t, sizeof(LONG64)>>(expected);
    patch[0] = 0xE9;
    const auto displacement = static_cast<std::int32_t>(distance);
    std::memcpy(patch.data() + 1, &displacement, sizeof displacement);
    original_weight.store(reinterpret_cast<Weight>(bridge), std::memory_order_release);
    const bool installed = InterlockedCompareExchange64(entry, std::bit_cast<LONG64>(patch), expected) == expected;
    FlushInstructionCache(GetCurrentProcess(), const_cast<LONG64*>(entry), sizeof(LONG64));
    VirtualProtect(const_cast<LONG64*>(entry), sizeof(LONG64), old_target, &ignored);
    if (!installed) {
        original_weight.store(nullptr, std::memory_order_relaxed);
        VirtualFree(bridge, 0, MEM_RELEASE);
    }
    return installed;
}

template <std::size_t N>
bool matches_save_path(std::uintptr_t rva, const wchar_t (&expected)[N]) noexcept {
    std::array<wchar_t, N> actual{};
    return read(game_base + rva, actual) && std::equal(actual.begin(), actual.end(), expected);
}

DWORD WINAPI start(void* argument) noexcept {
    try {
        const auto folder = module_folder(static_cast<HMODULE>(argument));
        if (folder.empty()) return 0;
        const bool live = std::filesystem::is_regular_file(folder / "ER6SlotLiveWeightTest.enable");
        if (!live && !std::filesystem::is_regular_file(folder / "ER6SlotWeightTest.enable")) return 0;
        std::error_code diagnostic_error;
        if (std::filesystem::is_regular_file(folder / "ER6SlotDiagnostics.enable", diagnostic_error)) {
            log_file = CreateFileW((folder / "ER6SlotWeightTest.log").c_str(), FILE_APPEND_DATA,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        game_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        if (!image_matches() || !matches_save_path(0x2BDFC68, L"%s/EldenRing/%s/") ||
            !matches_save_path(0x2BDFC90, L"%s/EldenRing/")) {
            output("Disabled: unsupported weight profile or missing default save paths.\r\n");
            return 0;
        }
        HMODULE pinned{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               reinterpret_cast<const wchar_t*>(&game_base), &pinned)) return 0;
        if (live) {
            const auto provider = GetModuleHandleW(L"ER6SlotEquipTrace.dll");
            if (!provider || !std::filesystem::equivalent(module_folder(provider), folder)) {
                output("Disabled: missing local supplemental weight provider.\r\n");
                return 0;
            }
            live_mass = std::bit_cast<ReadTrialMass>(GetProcAddress(provider, "er6_trial_mass_mg"));
            if (!live_mass) {
                output("Disabled: supplemental weight provider did not export its data.\r\n");
                return 0;
            }
        }
        if (install_weight_hook()) output("Installed supplemental weight hook.\r\n");
        else output("Disabled: stock weight hook could not be installed.\r\n");
    } catch (...) {
        output("Disabled: weight test initialization failed.\r\n");
    }
    return 0;
}
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        const auto thread = CreateThread(nullptr, 0, &start, module, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
