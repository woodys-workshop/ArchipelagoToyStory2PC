#include "api.hpp"
#include "commands.hpp"
#include "hooks.hpp"
#include "missions.hpp"
#include "moves.hpp"
#include "overlay.hpp"
#include "progress.hpp"
#include "souls.hpp"

#include <windows.h>
#define DIRECTINPUT_VERSION 0x0500
#include <dinput.h>
#include <wincrypt.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <tuple>

namespace ap {
namespace {
static_assert(sizeof(void*) == 4, "The game uses the Win32 x86 ABI");
#include "regions.inc"

const Region* release = nullptr;
std::uintptr_t base, text_start;
std::vector<unsigned char> original_text;
Game* installed_game = nullptr;

// The file's hash is verified. Relocate the saved code so it matches the loaded code at any base.
void remember_text(const std::vector<unsigned char>& file, const IMAGE_NT_HEADERS32& pe) {
    const auto& opt = pe.OptionalHeader;
    const auto* sections = IMAGE_FIRST_SECTION(&pe);
    auto bytes_at = [&](DWORD rva) {
        for (unsigned i = 0; i < pe.FileHeader.NumberOfSections; ++i) {
            const auto& s = sections[i];
            if (rva >= s.VirtualAddress && rva - s.VirtualAddress < s.SizeOfRawData)
                return file.data() + s.PointerToRawData + (rva - s.VirtualAddress);
        }
        throw std::runtime_error("Original code or relocation lies outside its PE section");
    };
    const auto* text = bytes_at(opt.BaseOfCode);
    text_start = base + opt.BaseOfCode;
    original_text.assign(text, text + opt.SizeOfCode);
    const auto delta = static_cast<std::uint32_t>(base - opt.ImageBase);
    if (!delta) return;
    const auto& dir = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    const auto* data = bytes_at(dir.VirtualAddress);
    for (std::size_t offset = 0; offset + 8 <= dir.Size;) {
        const auto page = operand(data + offset), length = operand(data + offset + 4);
        for (std::size_t i = 8; i + 2 <= length; i += 2) {
            const auto entry = operand<std::uint16_t>(data + offset + i);
            auto at = page + (entry & 0xfff) - opt.BaseOfCode;
            if (entry >> 12 != IMAGE_REL_BASED_HIGHLOW || at > original_text.size() - 4) continue;
            auto value = operand(original_text.data() + at) + delta;
            std::memcpy(original_text.data() + at, &value, 4);
        }
        offset += length;
    }
}

bool inside_text(std::uintptr_t address, std::size_t length) {
    return address >= text_start && length <= original_text.size() && address - text_start <= original_text.size() - length;
}

struct Call {
    std::uintptr_t site, original, replacement;
};
std::vector<Call> staged_calls, active_calls; // Game thread. Each install starts with no staged calls.
std::atomic<GameHooks> active_hooks{GameHooks::none};

bool original_call(const Call& call) {
    const auto* bytes = original_text.data() + (call.site - text_start);
    const auto* target = original_text.data() + (call.original - text_start);
    return bytes[0] == 0xe8 && call.site + 5 + operand(bytes + 1) == call.original &&
           std::memcmp(reinterpret_cast<const void*>(call.site), bytes, 5) == 0 &&
           std::memcmp(reinterpret_cast<const void*>(call.original), target, 8) == 0;
}

bool owns_call(const Call& c) {
    const auto* code = reinterpret_cast<const unsigned char*>(c.site);
    return code[0] == 0xe8 && c.site + 5 + operand(code + 1) == c.replacement;
}

bool change_calls(const std::vector<Call>& calls, bool install, std::string& reason) {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const auto mask = ~static_cast<std::uintptr_t>(info.dwPageSize - 1);
    std::map<std::uintptr_t, DWORD> pages;
    for (const auto& c : calls) {
        if (!install && !owns_call(c)) continue;
        pages[(c.site + 1) & mask] = 0;
        pages[(c.site + 4) & mask] = 0;
    }

    // Acquire every page before changing the first operand. A call may straddle two pages.
    bool writable = true;
    for (auto& [page, protection] : pages) {
        DWORD old;
        if (!VirtualProtect(reinterpret_cast<void*>(page), info.dwPageSize, PAGE_EXECUTE_READWRITE, &old)) {
            writable = false;
            break;
        }
        protection = old;
    }
    const auto conflict = writable && install ? std::find_if_not(calls.begin(), calls.end(), original_call) : calls.end();
    if (writable && conflict == calls.end()) {
        for (const auto& c : calls) {
            if (!install && !owns_call(c)) continue;
            const auto target = install ? c.replacement : c.original;
            const auto distance = static_cast<std::uint32_t>(target - (c.site + 5));
            std::memcpy(reinterpret_cast<void*>(c.site + 1), &distance, sizeof(distance));
        }
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(text_start), original_text.size());
    }
    for (auto [page, protection] : pages) {
        DWORD unused;
        if (protection) VirtualProtect(reinterpret_cast<void*>(page), info.dwPageSize, protection, &unused);
    }
    if (conflict != calls.end()) return refuse(reason, "Game call or target already changed at RVA " + std::to_string(conflict->site - base));
    return writable || refuse(reason, "Cannot make a game call operand writable");
}

void stop_gameplay(const char* details) noexcept {
    world.ready = false;
    suspend_connection();
    try {
        log(std::string("AP gameplay stopped: ") + details);
    } catch (...) {} // Cleanup must continue even after an allocation or logging failure.
}

void trace_game_progress(const Game& game, const World& state, int file) {
    if (!state.ready || state.option("turn_debug_off")) return;
    std::tuple now{file, state.online, state.checked_ids.size(), state.pending_ids.size(), state.receipts.size(), state.finished};
    static decltype(now) previous; // No caller passes file 0, so the first sample is logged.
    if (now == previous) return;
    previous = now;
    const auto name = file == 16 ? std::string_view("Level Select") : level_name(file);
    log("Game: " + game.region + ", " + std::string(name) + (state.online ? ", online" : ", offline") +
        ", checks=" + std::to_string(state.checked_ids.size()) + ", pending=" + std::to_string(state.pending_ids.size()) +
        ", received=" + std::to_string(state.receipts.size()) + (state.finished ? ", goal reached" : ""));
}

using FrameFamily = void (*)(Game&, World&, bool);
constexpr FrameFamily families[] = {progress_frame, collectibles_frame, coins_frame, moves_frame,
                                   extras_frame, souls_frame, missions_frame};
std::size_t started = 0; // Includes a pre-callback which threw after changing the game.
World inactive;

void finish_update(Game& game, bool active) {
    for (std::size_t i = 0; i < started; ++i) {
        try {
            families[i](game, active && world.ready ? world : inactive, true);
        } catch (const std::exception& e) {
            stop_gameplay(e.what());
        }
    }
    started = 0;
}

std::uintptr_t native_update, native_map_counts, native_map_choice;
std::uintptr_t resume_update, resume_map_counts, resume_map_choice;
void (__cdecl *native_menu_flush)();

void __cdecl flush_menu_sprites() {
    native_menu_flush();
    poll_commands();
    if (!save_binding_ready()) return;
    std::unique_lock lock(world_mutex, std::try_to_lock);
    if (!lock || !world.ready) return;
    try {
        const int file = installed_game->file();
        world.current_file = file;
        if ((file < 1 || file > 15) && world.tracker_tab != "Level Select")
            record_scene(world, file);
    } catch (const std::exception& e) { stop_gameplay(e.what()); }
}

int __cdecl before_update(int) {
    poll_commands();
    if (!save_binding_ready()) {
        reset_extra_buttons();
        return 0;
    }
    Game& game = *installed_game;
    std::lock_guard lock(world_mutex);
    try {
        const int file = world.ready ? game.file() : -1;
        const bool level = file >= 1 && file <= 15;
        if (level && level_accessible(world, file)) {
            while (started < std::size(families)) {
                auto family = families[started++];
                family(game, world, false);
            }
        } else {
            reset_extra_buttons();
            // A locked level. An existing transition keeps its own countdown.
            if (level && !game.at<std::int16_t>("Toy2::g_levelTransition")) exit_level(game);
        }
    } catch (const std::exception& e) { stop_gameplay(e.what()); }
    if (!world.ready) finish_update(game, false);
    return 0;
}

int __cdecl after_update(int) {
    if (!started) return 0;
    Game& game = *installed_game;
    std::lock_guard lock(world_mutex);
    try {
        const int file = world.ready && save_binding_ready() ? game.file() : -1;
        const bool active = file >= 1 && file <= 15 && level_accessible(world, file);
        finish_update(game, active);
        if (active && world.ready) trace_game_progress(game, world, file);
    } catch (const std::exception& e) { stop_gameplay(e.what()); }
    if (!world.ready) finish_update(game, false);
    return 0;
}

int __cdecl map_counts(int vanilla) {
    if (!save_binding_ready()) return vanilla;
    std::lock_guard lock(world_mutex);
    try {
        if (!world.ready || installed_game->file() != 16) return vanilla;
        auto result = progress_map(*installed_game, world);
        trace_game_progress(*installed_game, world, 16);
        return result;
    } catch (const std::exception& e) { stop_gameplay(e.what()); }
    return vanilla;
}

int __cdecl map_choice(int cancelled) {
    if (cancelled) return cancelled;
    if (!save_binding_ready()) return 1;
    std::lock_guard lock(world_mutex);
    try {
        if (!world.ready || installed_game->file() != 16) return 1;
        const int index = installed_game->at<std::int16_t>("Toy2::g_levelIndex");
        if (index >= 0 && index < 15) {
            const int file = installed_game->at<int[16]>("Toy2::g_levelFileConversion")[index];
            if (level_accessible(world, file)) {
                moves_map_enter(world, file);
                return 0;
            }
        }
        return 1;
    } catch (const std::exception& e) { stop_gameplay(e.what()); }
    return 1;
}

// EAX is the native result, ECX a cdecl callback, [ESP] its continuation. The game
// reads unwritten stack locals; leave the 256 KiB below its call untouched.
__declspec(naked) void below_game_stack() {
    __asm {
        lea edx, [esp-40000h]       // The callback's stack starts 256 KiB down.
        cmp edx, fs:[8]             // TIB StackLimit: is that memory committed?
        jae ready
    probe:
        sub esp, 1000h              // Touch one page at a time so the guard page moves down.
        test dword ptr [esp], 0
        cmp esp, edx
        ja probe
    ready:
        mov esp, edx
        and esp, -16
        sub esp, 200h
        fxsave [esp]                // The game's x87 and SSE state survives the callback.
        push edx
        push eax
        call ecx
        add esp, 4
        pop edx
        fxrstor [esp]
        lea esp, [edx+40000h]
        ret
    }
}

using Handler = int (__cdecl*)(int);
Handler before_handler = before_update, after_handler = after_update;
Handler counts_handler = map_counts, choice_handler = map_choice;

__declspec(naked) void update_entry() {
    __asm {
        lea esp, [esp+4]
        mov ecx, dword ptr [before_handler]
        call below_game_stack
        call dword ptr [native_update]
        push dword ptr [resume_update]
        mov ecx, dword ptr [after_handler]
        jmp below_game_stack
    }
}

__declspec(naked) void map_counts_entry() {
    __asm {
        lea esp, [esp+4]
        call dword ptr [native_map_counts]
        push dword ptr [resume_map_counts]
        mov ecx, dword ptr [counts_handler]
        jmp below_game_stack
    }
}

__declspec(naked) void map_choice_entry() {
    __asm {
        lea esp, [esp+4]
        call dword ptr [native_map_choice]
        push dword ptr [resume_map_choice]
        mov ecx, dword ptr [choice_handler]
        jmp below_game_stack
    }
}

bool stage_gameplay(Game& g, std::string& reason) {
    auto add = [&](std::uintptr_t site, const char* name, auto entry, std::uintptr_t& native, std::uintptr_t& resume) {
        native = g.address(name);
        resume = site + 5;
        return register_game_call(site, native, entry, reason);
    };
    const auto menu = g.address("Toy2::MainMenu::RenderMenu");
    native_menu_flush = reinterpret_cast<decltype(native_menu_flush)>(g.address("Renderer::Sprite::DrawQueuedSprite"));
    return add(g.address("Toy2::Run") + 0x364, "Toy2::Game::MainLoop", update_entry, native_update, resume_update) &&
           add(g.address("Toy2::LevelSelect::Tick") + 0x11a, "Toy2::ComputeTokenProgress", map_counts_entry, native_map_counts, resume_map_counts) &&
           add(g.address("Toy2::ShowLevelSelect") + 0x75, "Toy2::LevelSelect::Tick", map_choice_entry, native_map_choice, resume_map_choice) &&
           register_game_call(menu + 0x6a, native_menu_flush, flush_menu_sprites, reason) &&
           install_progress_display(g, reason) && install_collectible_hooks(g, reason) &&
           install_coin_hooks(g, reason) && install_move_hooks(g, reason) && install_soul_hooks(g, reason) &&
           install_extras(g, reason) && install_overlay(g, reason);
}

struct Installation {
    std::mutex mutex;
    HWND window = nullptr;
    Game* pending = nullptr;
    std::string reason;
} installation;

LRESULT CALLBACK window_call(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        const auto& msg = *reinterpret_cast<const CWPSTRUCT*>(l);
        if (msg.message == WM_NULL && msg.wParam == reinterpret_cast<WPARAM>(&installation)) {
            std::lock_guard lock(installation.mutex);
            auto* game = installation.pending;
            if (game && msg.hwnd == installation.window) {
                installation.pending = nullptr;
                staged_calls.clear();
                try {
                    if (install_title_display(*game, installation.reason) && change_calls(staged_calls, true, installation.reason)) {
                        installed_game = game;
                        if (!game->bad_ini && !game->at<std::int16_t>("Toy2::g_pastInitialBoot")) set_title_connection(ConnectionMode::retry);
                    }
                } catch (const std::exception& e) { installation.reason = e.what(); }
            }
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
} // namespace

bool initialize_game(Game& game, std::string& reason) {
    wchar_t path[32768];
    const auto n = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!n || n == ARRAYSIZE(path)) return refuse(reason, "Cannot identify the process executable");
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    const std::vector<unsigned char> file((std::istreambuf_iterator<char>(in)), {});
    if (file.empty()) return refuse(reason, "Cannot read the original executable");
    unsigned char hash[32];
    DWORD count = sizeof(hash);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, file.data(), static_cast<DWORD>(file.size()), hash, &count) || count != sizeof(hash))
        return refuse(reason, "Cannot compute executable SHA-256");
    std::string hex;
    constexpr char digits[] = "0123456789abcdef";
    for (auto b : hash) { hex += digits[b >> 4]; hex += digits[b & 15]; }
    auto r = std::find_if(std::begin(regions), std::end(regions), [&](const Region& row) { return row.sha256 == hex; });
    if (r == std::end(regions)) return refuse(reason, "Unknown toy2.exe SHA-256: " + hex);
    base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto nt = operand(file.data() + 0x3c);
    const auto& pe = *reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + nt);
    if (operand(reinterpret_cast<const void*>(base + 0x3c)) != nt)
        return refuse(reason, "Loaded executable headers differ from the identified original");
    const auto& loaded = *reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + nt);
    if (loaded.Signature != pe.Signature || std::memcmp(&loaded.FileHeader, &pe.FileHeader, sizeof(pe.FileHeader)) ||
        loaded.OptionalHeader.SizeOfCode != pe.OptionalHeader.SizeOfCode || loaded.OptionalHeader.BaseOfCode != pe.OptionalHeader.BaseOfCode ||
        loaded.OptionalHeader.SizeOfImage != pe.OptionalHeader.SizeOfImage || loaded.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return refuse(reason, "Loaded executable layout differs from the identified original");
    remember_text(file, pe);
    release = r;
    game.region = r->name;
    log("Identified " + game.region + " PC executable: " + hex);
    return true;
}

std::uintptr_t Game::address(std::string_view name) const {
    auto found = std::partition_point(std::begin(symbols), std::end(symbols), [&](const Symbol& s) { return s.name < name; });
    if (found == std::end(symbols) || found->name != name) throw std::runtime_error("Missing game symbol: " + std::string(name));
    return base + found->rvas[release - regions];
}

int Game::file() const {
    if (at<int>("Toy2::g_demoMode") || at<int>("Toy2::g_attractModeTimer") >= 0) return -1;
    return at<int>("Toy2::g_levelFileIndex");
}

bool Game::focused() const { return GetForegroundWindow() == installation.window; }

bool Game::back_button_is(bool down) const {
    constexpr int back = 6; // DirectInput button 7, Xbox Back/View
    if (!at<int>("InputManager::g_isInputDeviceValid") || bool(at<DIJOYSTATE>("InputManager::g_joystickState").rgbButtons[back]) != down) return false;
    // A failed native read leaves the last sample in place. Confirm Back on the game's own foreground device.
    auto* pad = at<IDirectInputDevice2A*>("InputManager::g_directInputDevices");
    DIJOYSTATE live{};
    return pad && SUCCEEDED(pad->GetDeviceState(sizeof(live), &live)) && bool(live.rgbButtons[back]) == down;
}

bool write_code(std::uintptr_t site, const void* bytes, std::size_t size) {
    auto* code = reinterpret_cast<void*>(site);
    DWORD protection, unused;
    if (!VirtualProtect(code, size, PAGE_EXECUTE_READWRITE, &protection)) return false;
    std::memcpy(code, bytes, size);
    VirtualProtect(code, size, protection, &unused);
    FlushInstructionCache(GetCurrentProcess(), code, size);
    return true;
}

const std::uint8_t* original_game_code(std::uintptr_t site, std::size_t size) {
    if (!inside_text(site, size)) throw std::runtime_error("Missing native game code");
    return original_text.data() + (site - text_start);
}

std::uintptr_t original_game_callee(std::uintptr_t site, std::uint8_t* args, std::size_t args_size) {
    const auto* bytes = original_game_code(site, 5);
    if (args_size > site - text_start) throw std::runtime_error("Missing native game call arguments");
    if (bytes[0] != 0xe8) throw std::runtime_error("Unrecognized native game call");
    const auto target = site + 5 + operand(bytes + 1);
    if (!inside_text(target, 8) || !original_call({site, target, 0})) throw std::runtime_error("Game call or target changed at RVA " + std::to_string(site - base));
    if (args_size) {
        const auto* original_args = bytes - args_size;
        if (std::memcmp(reinterpret_cast<const void*>(site - args_size), original_args, args_size) != 0)
            throw std::runtime_error("Game call arguments changed at RVA " + std::to_string(site - base));
        std::memcpy(args, original_args, args_size);
    }
    return target;
}

MoviePlayer original_movie_player(std::uintptr_t unlock) {
    try {
        constexpr auto unlock_size = 0x2f;
        if (std::memcmp(reinterpret_cast<const void*>(unlock), original_game_code(unlock, unlock_size), unlock_size)) return {};
        return movie_player_in_transition(original_game_callee(unlock + 0x26));
    } catch (const std::runtime_error&) { return {}; }
}

MoviePlayer movie_player_in_transition(std::uintptr_t transition) {
    try {
        constexpr auto transition_size = 0xa1;
        const auto* original = original_game_code(transition, transition_size);
        const auto* live = reinterpret_cast<const std::uint8_t*>(transition);
        for (int i = 0; i < transition_size; ++i) {
            if (live[i] == original[i]) continue;
            if (i == 0x10 && live[i] == 0x72) continue; // ReduceLoads: skip the wait for a zero background.
            if (i == 0x8a && live[i] == 0xeb) continue; // SkipCutscenes: jump past the by-ID player.
            if (i == 0x09 && live[i] == 0xe9) { i += 5; continue; } // LiveSplit: a 6-byte jump to its load counter at the entry
            if ((i == 0x96 || i == 0x9c) && live[i] == 0xe9) { i += 4; continue; } // and a 5-byte one at each exit.
            return {};
        }
        const auto player = original_game_callee(transition + 0x91);
        return {transition, reinterpret_cast<int*>(operand(original + 0x84)), reinterpret_cast<int (*)(int)>(player)};
    } catch (const std::runtime_error&) { return {}; }
}

bool register_game_call(std::uintptr_t site, std::uintptr_t original, std::uintptr_t replacement, std::string& reason) {
    if (!inside_text(site, 5) || !inside_text(original, 8)) return refuse(reason, "Invalid native call registration");
    Call call{site, original, replacement};
    if (!original_call(call)) return refuse(reason, "Game call or target already changed at RVA " + std::to_string(site - base));
    for (const auto& c : staged_calls) {
        if (c.site < site + 5 && site < c.site + 5) return refuse(reason, "Overlapping native calls at RVA " + std::to_string(site - base));
    }
    staged_calls.push_back(call);
    return true;
}

bool set_game_hooks(GameHooks wanted, std::string& reason) {
    const auto current = active_hooks.load();
    if (wanted == current || (wanted == GameHooks::profile_menu && current == GameHooks::gameplay)) return true;
    try {
        if (wanted == GameHooks::none) {
            // The title can admit native Start/Load only after both calls and gates are released.
            const bool removed = change_calls(active_calls, false, reason);
            if (removed) active_calls.clear();
            if (current == GameHooks::gameplay) stop_moves();
            if (!removed) return false;
        } else {
            staged_calls.clear();
            if ((current == GameHooks::none && !install_profile_menu(*installed_game, reason)) ||
                (wanted == GameHooks::gameplay && !stage_gameplay(*installed_game, reason))) return false;
            for (const auto& call : active_calls) {
                if (!owns_call(call)) return refuse(reason, "Profile hook changed at RVA " + std::to_string(call.site - base));
            }
            active_calls.reserve(active_calls.size() + staged_calls.size());
            if (!change_calls(staged_calls, true, reason)) return false;
            active_calls.insert(active_calls.end(), staged_calls.begin(), staged_calls.end());
        }
        active_hooks = wanted;
        return true;
    } catch (const std::exception& e) {
        return refuse(reason, e.what());
    }
}

bool save_binding_ready() { return active_hooks.load() != GameHooks::none; }

bool install_frames(Game& game, std::string& reason, unsigned wait_ms) {
    // BuildWindow registers the Toy2 class on the thread that calls Run, where the hooks must be installed.
    HWND window = nullptr;
    DWORD thread = 0;
    auto deadline = GetTickCount64() + wait_ms;
    do {
        while ((window = FindWindowExW(nullptr, window, L"Toy2", nullptr))) {
            DWORD pid;
            thread = GetWindowThreadProcessId(window, &pid);
            if (thread && pid == GetCurrentProcessId() && static_cast<std::uintptr_t>(GetClassLongPtrW(window, GCLP_HMODULE)) == base) break;
        }
        if (window) break;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    if (!window) return refuse(reason, "Timed out waiting for this game's Toy2 window");
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&window_call), &module)) return refuse(reason, "Cannot identify the ASI module");
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, window_call, module, thread);
    if (!hook) return refuse(reason, "Cannot attach the Toy2 window hook (Win32 error " + std::to_string(GetLastError()) + ")");
    {
        std::lock_guard lock(installation.mutex);
        installation.window = window;
        installation.pending = &game;
    }
    // WinMain creates Toy2, then sets up audio and video without pumping messages. Wait until the deadline.
    DWORD error = ERROR_TIMEOUT;
    LRESULT sent = 0;
    const auto now = GetTickCount64();
    if (now < deadline) {
        SetLastError(ERROR_SUCCESS);
        sent = SendMessageTimeoutW(window, WM_NULL, reinterpret_cast<WPARAM>(&installation), 0,
                                   SMTO_BLOCK | SMTO_ERRORONEXIT, static_cast<UINT>(deadline - now), nullptr);
        if (!sent) error = GetLastError();
    }
    UnhookWindowsHookEx(hook);
    std::lock_guard lock(installation.mutex);
    installation.pending = nullptr;
    if (installed_game == &game) return true;
    if (!installation.reason.empty()) return refuse(reason, installation.reason);
    if (!sent) return refuse(reason, "The Toy2 window did not answer the hook installer (Win32 error " + std::to_string(error) + ")");
    return refuse(reason, "The game window did not run the hook installer");
}

bool in_gameplay_frame() { return started != 0; }
} // namespace ap
