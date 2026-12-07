// Link the x86 client into a console EXE with this file in place of game.cpp.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "../src/game.cpp"

namespace {
unsigned messages = 0;

void check(bool ok, const char* label) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

LRESULT CALLBACK receive(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NULL && w == reinterpret_cast<WPARAM>(&ap::installation)) ++messages;
    return DefWindowProcW(window, msg, w, l);
}

void pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
}

void trial(ap::Game& game, const char* label, const char* expected, bool dispatch = false) {
    const auto received = messages;
    const auto start = GetTickCount64();
    std::string reason;
    std::thread worker([&] {
        check(!ap::install_frames(game, reason, 400), "accepted the test host");
    });
    HANDLE done = worker.native_handle();
    for (;;) {
        auto wait = dispatch ? MsgWaitForMultipleObjects(1, &done, FALSE, 2000, QS_ALLINPUT) : WaitForSingleObject(done, 2000);
        if (wait == WAIT_OBJECT_0) break;
        check(wait == WAIT_OBJECT_0 + 1 && GetTickCount64() - start < 2000, "installer exceeded the shared deadline");
        pump();
    }
    worker.join();
    pump(); // A late message must not start a transaction after refusal.
    check(!ap::installation.pending && !ap::installed_game, "installer still armed");
    if (dispatch) {
        check(!reason.empty() && reason == ap::installation.reason, "lost the registration refusal");
        check(messages == received + 1, "expected one installer delivery");
    } else {
        check(reason.find(expected) == 0, reason.c_str());
        check(ap::installation.reason.empty(), "unexpected stage attempt");
    }
    std::printf("%s: %s; %llu ms; %u message(s)\n", label, reason.c_str(), GetTickCount64() - start, messages - received);
}

void call_transaction() {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const auto page = info.dwPageSize;
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 2 * page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    check(code != nullptr, "allocate test calls");
    const auto base = reinterpret_cast<std::uintptr_t>(code);
    const std::vector<ap::Call> calls{{base + 16, base + 64, base + 128}, {base + page - 3, base + 64, base + 128}};
    for (const auto& c : calls) {
        *reinterpret_cast<unsigned char*>(c.site) = 0xe8;
        const auto delta = c.original - (c.site + 5);
        std::memcpy(reinterpret_cast<void*>(c.site + 1), &delta, 4);
    }
    ap::text_start = base;
    ap::original_text.assign(code, code + 2 * page);
    DWORD old;
    check(VirtualProtect(code, page, PAGE_EXECUTE_READ, &old) && VirtualFree(code + page, page, MEM_DECOMMIT), "protect test pages");
    std::string reason;
    check(!ap::change_calls(calls, true, reason), "accepted unavailable page");
    MEMORY_BASIC_INFORMATION protection{};
    check(VirtualQuery(code, &protection, sizeof(protection)) && protection.Protect == PAGE_EXECUTE_READ &&
          std::memcmp(code, ap::original_text.data(), page) == 0, "partial write or changed protection on refusal");

    check(VirtualAlloc(code + page, page, MEM_COMMIT, PAGE_READWRITE) != nullptr, "recommit test page");
    std::memcpy(code + page, ap::original_text.data() + page, page);
    check(VirtualProtect(code + page, page, PAGE_READONLY, &old), "protect second test page");
    check(ap::change_calls(calls, true, reason) && ap::owns_call(calls[0]) && ap::owns_call(calls[1]), "install calls across page boundary");
    check(VirtualQuery(code + page, &protection, sizeof(protection)) && protection.Protect == PAGE_READONLY, "lost second page protection");
    const unsigned char jump = 0xe9;
    check(ap::write_code(calls[1].site, &jump, 1), "replace second call as another mod");
    check(ap::change_calls(calls, false, reason) && ap::original_call(calls[0]) && code[page - 3] == jump &&
          ap::operand(code + page - 2) == calls[1].replacement - (calls[1].site + 5), "restored another mod's jump");
    check(!ap::change_calls(calls, true, reason) && ap::original_call(calls[0]), "partial install on changed second site");
    check(VirtualFree(code, 0, MEM_RELEASE), "release test pages");
    ap::original_text.clear();
    std::puts("Hook transaction: unavailable page, cross-page call, changed site and exact ownership passed.");
}

void movie_transition() {
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    check(code != nullptr, "allocate test transition");
    const auto transition = reinterpret_cast<std::uintptr_t>(code);
    code[0x91] = 0xe8; // The transition's call of the by-ID player, here at +0x200.
    const std::uint32_t distance = 0x200 - 0x96;
    std::memcpy(code + 0x92, &distance, 4);
    ap::text_start = transition;
    ap::original_text.assign(code, code + 0x1000);
    auto recognized = [&] { return ap::movie_player_in_transition(transition).by_id != nullptr; };
    check(recognized(), "refused the original movie transition");
    code[0x10] = 0x72; // ReduceLoads
    code[0x8a] = 0xeb; // SkipCutscenes
    for (int site : {0x09, 0x96, 0x9c}) std::memcpy(code + site, "\xe9\x11\x22\x33\x44\x90", site == 0x09 ? 6 : 5); // LiveSplit
    check(recognized(), "refused the Fix and LiveSplit edits of the movie transition");
    code[0x9b] = 0x90; // The return between LiveSplit's two exit jumps belongs to neither.
    check(!recognized(), "accepted an unrecognized edit of the movie transition");
    check(VirtualFree(code, 0, MEM_RELEASE), "release test transition");
    ap::original_text.clear();
    std::puts("Movie transition: original, Fix and LiveSplit edits recognized; another edit refused.");
}

void refused_selector() {
    ap::active_hooks = ap::GameHooks::gameplay;
    ap::world.ready = false; // Terminal refusal during the fade from Start AP or Continue.
    check(ap::map_counts(7) == 7 && ap::map_choice(0) == 1, "entered a native level from a refused AP run");
    check(ap::map_choice(2) == 2, "lost native selector cancellation");
    ap::active_hooks = ap::GameHooks::none;
    ap::world.ready = true;
    check(ap::map_choice(0) == 1, "accepted a selector choice without a bound profile");
    ap::world.ready = false;
}

void fatal_menu_callbacks(ap::Game& game) {
    using namespace ap;
    std::uint32_t top = 0;
    for (const auto& symbol : symbols) top = std::max(top, symbol.rvas[release - regions]);
    std::vector<unsigned char> memory(top + 512);
    base = reinterpret_cast<std::uintptr_t>(memory.data());
    installed_game = &game;
    active_hooks = GameHooks::gameplay;
    native_menu_flush = [] {};
    game.at<int>("Toy2::g_attractModeTimer") = -1;
    game.at<int>("Toy2::g_levelFileIndex") = 16;
    game.at<int[16]>("Toy2::g_levelFileConversion")[0] = 1;
    // Missing slot options make each callback fail after it has admitted the profile.
    auto trial = [&](auto callback) {
        set_connection_mode(ConnectionMode::retry);
        world.ready = world.online = true;
        world.pending_ids = {42};
        world.outgoing.push_back({{"cmd", "Say"}});
        callback();
        check(!world.ready && !world.online && world.outgoing.empty() && world.pending_ids.count(42),
              "fatal callback did not suspend the room and retain pending checks");
    };
    trial([] { check(map_counts(7) == 7, "lost native map count on failure"); });
    trial([] { check(map_choice(0) == 1, "accepted map choice on failure"); });
    trial(flush_menu_sprites);
    active_hooks = GameHooks::none;
    installed_game = nullptr;
}
}

int main() {
    HINSTANCE module = GetModuleHandleW(nullptr);
    const auto* image = reinterpret_cast<const unsigned char*>(module);
    const auto& pe = *reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const auto* text = image + pe.OptionalHeader.BaseOfCode;
    const std::vector<unsigned char> original(text, text + pe.OptionalHeader.SizeOfCode);
    ap::Game game;
    std::string reason;
    check(!ap::initialize_game(game, reason) && reason.find("Unknown toy2.exe SHA-256: ") == 0, "unknown executable");
    std::puts(reason.c_str());

    // No original .text is mapped: hook installation must refuse this fixture before any write.
    ap::release = &ap::regions[0];
    game.region = ap::release->name;
    ap::base = reinterpret_cast<std::uintptr_t>(module);
    trial(game, "absent window", "Timed out waiting for this game's Toy2 window");
    WNDCLASSW wc{};
    wc.hInstance = module;
    wc.lpfnWndProc = receive;
    wc.lpszClassName = L"Toy2";
    check(RegisterClassW(&wc) != 0, "register window class");
    auto window = CreateWindowExW(0, wc.lpszClassName, L"startup test", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, module, nullptr);
    check(window != nullptr, "create window");
    ap::base = 0;
    trial(game, "wrong class module", "Timed out waiting for this game's Toy2 window");
    ap::base = reinterpret_cast<std::uintptr_t>(module);
    trial(game, "owner does not pump", "The Toy2 window did not answer the hook installer");
    trial(game, "owner pumps, registration refuses", "", true);
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, module);
    check(std::equal(original.begin(), original.end(), text), "host code changed");
    std::printf("%zu host code bytes unchanged\n", original.size());
    call_transaction();
    movie_transition();
    refused_selector();
    fatal_menu_callbacks(game);
}
