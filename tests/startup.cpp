// Build the x86 client DLL with this file in place of game.cpp and rename entry.cpp's DllMain to disable autostart.
// Link a console EXE that calls startup_tests(), then pad the EXE to any region's file_size in src/regions.inc.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <thread>

static ULONGLONG WINAPI startup_clock() {
    thread_local bool first = true;
    auto now = GetTickCount64();
    if (!first) return now;
    first = false;
    return now - 120000 + 400;
}

#define GetTickCount64 startup_clock
#include "../src/game.cpp"
#undef GetTickCount64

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
    auto done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    check(done != nullptr, "create completion event");
    std::string reason;
    std::thread worker([&] {
        check(!ap::install_frames(game, reason), "accepted the test host");
        SetEvent(done);
    });
    for (;;) {
        auto wait = dispatch ? MsgWaitForMultipleObjects(1, &done, FALSE, 2000, QS_ALLINPUT) : WaitForSingleObject(done, 2000);
        if (wait == WAIT_OBJECT_0) break;
        check(wait == WAIT_OBJECT_0 + 1 && GetTickCount64() - start < 2000, "installer exceeded the shared deadline");
        pump();
    }
    worker.join();
    CloseHandle(done);
    pump(); // A late message must not start a transaction after refusal.
    check(!ap::installation.pending && !ap::installed_game && !ap::staging, "installer still armed");
    if (dispatch) {
        check(!reason.empty() && reason == ap::installation.reason, "lost the registration refusal");
        check(messages == received + 1, "expected one installer delivery");
    } else {
        check(reason.find(expected) == 0, reason.c_str());
        check(ap::installation.reason.empty(), "unexpected stage attempt");
    }
    std::printf("%s: %s; %llu ms; %u message(s)\n", label, reason.c_str(), GetTickCount64() - start, messages - received);
}
}

extern "C" __declspec(dllexport) int __cdecl startup_tests() {
    HINSTANCE module = GetModuleHandleW(nullptr);
    const auto* image = reinterpret_cast<const unsigned char*>(module);
    const auto& pe = *reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const auto* text = image + pe.OptionalHeader.BaseOfCode;
    const std::vector<unsigned char> original(text, text + pe.OptionalHeader.SizeOfCode);
    ap::Game game;
    std::string reason;
    check(!ap::initialize_game(game, reason) && reason.find("Unknown toy2.exe SHA-256: ") == 0, "same-size unknown executable");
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
    return 0;
}
