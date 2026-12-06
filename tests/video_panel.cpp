// Win32 F8 regression: link with src/skip_videos.cpp and add tests/fixtures to the include path.
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

static int opened = 0;

static HINSTANCE WINAPI record_open(HWND, LPCWSTR verb, LPCWSTR url, LPCWSTR args, LPCWSTR, INT) {
    assert(std::wstring_view(verb) == L"open" && std::wstring_view(url) == L"https://media.example/v?id=1&start=4" && !args);
    ++opened;
    return reinterpret_cast<HINSTANCE>(33);
}

#define ShellExecuteW record_open
#include "../src/command_panel.cpp"
#undef ShellExecuteW
#include "../src/entry.cpp"

namespace ap {
World world;
std::mutex world_mutex;
std::string client_command(World&, std::string_view text, std::vector<std::string>& links) {
    if (text == "/skipvideos") {
        links = {"https://media.example/v?id=1&start=4", "https://media.example/shared", "file:///C:/program.exe"};
        return "Route 1:\n  [video A] " + links.front() + "\n  [video B] " + links.at(1) + "\n  [video C] " + links.back() +
               "\nNote 1: " + links.front();
    }
    if (text == "offline line") return "Room offline.";
    if (text == "full queue line") return "The send queue is full.";
    assert(text == " room draft 1 ");
    return {};
}
std::string rex_spot_area(std::string_view, int) { std::abort(); }
std::string skip_videos::download_sheet(const char*) { std::abort(); }
int World::option(std::string_view) const { std::abort(); }
int World::count(std::string_view) const { std::abort(); }

std::optional<Config> load_config(const std::filesystem::path&, IniStatus&) { std::abort(); }
void configure_commands(const Config&) { std::abort(); }
void enable_hints_menu(bool) { std::abort(); }
void run_network(const Config&) { std::abort(); }
bool initialize_game(Game&, std::string&) { std::abort(); }
bool install_frames(Game&, std::string&, unsigned) { std::abort(); }
}

static LONG find_text(HWND edit, const wchar_t* text) {
    FINDTEXTEXW find{{0, -1}, text, {}};
    assert(SendMessageW(edit, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find)) >= 0);
    return find.chrgText.cpMin;
}

static LPARAM point_at(HWND edit, LONG index) {
    POINTL point{};
    SendMessageW(edit, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), index);
    return MAKELPARAM(point.x + 1, point.y + 2);
}

static CHARRANGE selection(HWND edit) {
    CHARRANGE range{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    return range;
}

static void check_links(HWND edit) {
    auto press = [&](LPARAM xy) {
        const int before = opened;
        SendMessageW(edit, WM_MOUSEMOVE, 0, xy);
        SendMessageW(edit, WM_LBUTTONDOWN, MK_LBUTTON, xy);
        assert(opened == before);
    };
    auto click = [&](LONG index) {
        const auto xy = point_at(edit, index);
        press(xy);
        SendMessageW(edit, WM_LBUTTONUP, 0, xy);
    };
    click(find_text(edit, L"https://other.example/not-a-video") + 4);
    click(find_text(edit, L"https://media.example/shared") + 4); // Chat copy of a command URL.
    click(find_text(edit, L"file:///C:/program.exe") + 4);
    assert(opened == 0);

    auto video = find_text(edit, L"https://media.example/v?id=1&start=4");
    auto into_video = point_at(edit, video + 7);
    press(point_at(edit, video - 6));
    SendMessageW(edit, WM_MOUSEMOVE, MK_LBUTTON, into_video);
    SendMessageW(edit, WM_LBUTTONUP, 0, into_video);
    assert(selection(edit).cpMin < video && selection(edit).cpMax > video && opened == 0);
    click(video + 20);
    assert(opened == 1);
    std::puts("F8: a drag selection, chat copies and file links ignored; one click opened the exact public HTTPS URL.");
}

static void check_panel(HWND window) {
    HWND edit = GetDlgItem(window, ap::messages_edit);
    HWND input = GetDlgItem(window, ap::command_edit);
    wchar_t name[32]{};
    assert(GetClassNameW(edit, name, 32) && _wcsicmp(name, MSFTEDIT_CLASS) == 0);

    wchar_t temp[MAX_PATH], path[MAX_PATH];
    auto length = GetTempPathW(MAX_PATH, temp);
    assert(length && length < MAX_PATH && GetTempFileNameW(temp, L"apv", 0, path));
    auto& file = ap::log_file();
    file.path = path;
    file.output.open(file.path, std::ios::binary | std::ios::trunc);
    assert(file.output.is_open());
    file.enabled = true;
    ap::log("{\\rtf1 Room text}");
    file.password = "1";
    ap::log("Room\tchat 1: https://other.example/not-a-video");
    ap::log("Room copy: https://media.example/v?id=1&start=4");
    ap::log("Room copy: https://media.example/shared");
    SetWindowTextW(input, L"/skipvideos");
    SendMessageW(window, WM_COMMAND, IDOK, 0);
    assert(!GetWindowTextLengthW(input));
    ap::update_messages(window);
    UpdateWindow(window);
    wchar_t buffer[1024]{};
    GetWindowTextW(edit, buffer, ARRAYSIZE(buffer));
    std::wstring_view display(buffer);
    assert(display.find(L"{\\rtf1 Room text}") == 0);
    for (auto text : {L"Room chat [redacted]:", L"Room copy: https://media.example/v?id=[redacted]&start=4", L"Route [redacted]:",
                      L"[video A] https://media.example/v?id=1&start=4", L"Note [redacted]: https://media.example/v?id=[redacted]&start=4"})
        assert(display.find(text) != display.npos);
    assert(opened == 0);
    check_links(edit);

    for (const wchar_t* rejected : {L"offline line", L"full queue line"}) {
        SetWindowTextW(input, rejected);
        SendMessageW(window, WM_COMMAND, IDOK, 0);
        wchar_t draft[32]{};
        GetWindowTextW(input, draft, 32);
        assert(std::wstring_view(draft) == rejected && GetFocus() == input);
    }
    SetWindowTextW(input, L" room draft 1 ");
    SendMessageW(window, WM_COMMAND, IDOK, 0);
    assert(!GetWindowTextLengthW(input));
    std::wstring too_long(1025, L'\u03a9'); // Over 2048 UTF-8 bytes.
    SetWindowTextW(input, too_long.c_str());
    SendMessageW(window, WM_COMMAND, IDOK, 0);
    assert(GetWindowTextLengthW(input) == too_long.size() && GetFocus() == input);

    file.password = "] https://media.";
    assert(ap::write_log_line("[video] ", "https://media.example/path") == "[video[redacted]");
    file.output.close();
    std::ifstream saved(file.path, std::ios::binary);
    std::string disk((std::istreambuf_iterator<char>(saved)), {});
    assert(disk.find("  [video A] https://media.example/v?id=[redacted]&start=4\n") != disk.npos);
    assert(disk.find("[video[redacted]example/path\n") != disk.npos);
    assert(disk.find('1', disk.find('\n')) == disk.npos);
    saved.close();
    assert(DeleteFileW(path));
    std::puts("Password 1 redacted in ordinary messages and on disk; rejected chat retained for editing.");
}

constexpr UINT start_checks = WM_APP + 10, check_input = WM_APP + 11;

static LRESULT CALLBACK test_driver(HWND driver, UINT message, WPARAM reopened, LPARAM value) {
    if (message == check_input) {
        wchar_t actual[2049]{};
        GetDlgItemTextW(ap::panel, ap::command_edit, actual, ARRAYSIZE(actual));
        assert(std::wstring_view(actual) == reinterpret_cast<const wchar_t*>(value));
        return 0;
    }
    if (message != start_checks) return DefWindowProcW(driver, message, reopened, value);

    HWND input = GetDlgItem(ap::panel, ap::command_edit);
    // Each readback follows its key in the panel thread's message queue.
    auto key = [&](WPARAM keycode, const wchar_t* expected) {
        assert(PostMessageW(input, WM_KEYDOWN, keycode, 1));
        assert(PostMessageW(driver, check_input, 0, reinterpret_cast<LPARAM>(expected)));
    };
    if (!reopened) {
        check_panel(ap::panel);
        SetWindowTextW(input, L"unfinished draft");
    } else {
        assert(!GetWindowTextLengthW(input));
    }
    key(VK_UP, L" room draft 1 ");
    key(VK_UP, L"/skipvideos");
    key(VK_UP, L"/skipvideos");
    key(VK_DOWN, L" room draft 1 ");
    const auto draft = reopened ? L"" : L"unfinished draft";
    key(VK_DOWN, draft);
    key(VK_DOWN, draft);
    key(VK_UP, L" room draft 1 ");
    assert(PostMessageW(input, WM_KEYDOWN, VK_ESCAPE, 1));
    return 0;
}

int main() {
    WNDCLASSW cls{};
    cls.lpfnWndProc = test_driver;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"TS2VideoPanelTest";
    assert(RegisterClassW(&cls));
    HWND driver = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    assert(driver);
    for (bool reopened : {false, true}) {
        assert(PostMessageW(driver, start_checks, reopened, 0));
        ap::panel_thread(nullptr);
        MSG pending{};
        assert(!PeekMessageW(&pending, driver, start_checks, check_input, PM_NOREMOVE));
    }
    DestroyWindow(driver);
    std::puts("F8: Up/Down recalled only accepted lines, restored the draft and respected both bounds across reopen.");
}
