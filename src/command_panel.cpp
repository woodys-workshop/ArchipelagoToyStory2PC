#include "commands.hpp"
#include "api.hpp"
#include "entry.hpp"
#include "skip_videos.hpp"
#include "text.hpp"

#include <algorithm>
#include <deque>
#include <thread>
#include <utility>
#include <windows.h>
#include <richedit.h>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace ap {
namespace {
constexpr int messages_label = 100, messages_edit = 101, command_label = 102, command_edit = 103;
constexpr UINT refresh = WM_APP + 1, activate = WM_APP + 2;
constexpr size_t max_history = 64 * 1024;
constexpr int max_input = 2048;
constexpr wchar_t class_name[] = L"ToyStory2APCommands";

int command_key = 0; // Set before the hooks are installed, then read on the game thread only.
std::mutex panel_mutex;
HWND panel = nullptr;
bool running = false, closing = false, update_posted = false;
struct Line {
    std::wstring text;
    LONG url_length;
};
std::deque<Line> history;
size_t history_size = 0;
std::map<LONG, std::wstring> visible_links;
std::deque<std::wstring> sent_lines;
size_t recall_depth = 0;
wchar_t draft[max_input + 1]{};

std::wstring wide(std::string_view text) {
    const int size = static_cast<int>(text.size());
    std::wstring value(MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0), L'\0');
    if (!value.empty()) MultiByteToWideChar(CP_UTF8, 0, text.data(), size, value.data(), static_cast<int>(value.size()));
    return value;
}

void append_line(std::string_view label, std::string_view public_url) {
    auto text = wide(label.substr(0, 8192));
    text.append(public_url.begin(), public_url.end());
    std::lock_guard lock(panel_mutex);
    history.push_back({std::move(text), static_cast<LONG>(public_url.size())});
    history_size += history.back().text.size() + 2;
    while (history_size > max_history) {
        history_size -= history.front().text.size() + 2;
        history.pop_front();
    }
    if (panel && !update_posted) update_posted = PostMessageW(panel, refresh, 0, 0) != FALSE;
}

void update_messages(HWND window) {
    HWND edit = GetDlgItem(window, messages_edit);
    if (GetFocus() == edit) return; // Keep the text still while the player reads or copies it. EN_KILLFOCUS refreshes.
    std::wstring snapshot;
    {
        std::lock_guard lock(panel_mutex);
        snapshot.reserve(history_size);
        visible_links.clear();
        LONG pos = 0;
        for (const auto& line : history) {
            snapshot += line.text;
            snapshot += L"\r\n";
            pos += static_cast<LONG>(line.text.size());
            if (line.url_length) visible_links.emplace(pos - line.url_length, line.text.substr(line.text.size() - line.url_length));
            ++pos; // Rich Edit counts each paragraph break as one character.
        }
        update_posted = false;
    }
    SetWindowTextW(edit, snapshot.c_str());
    SendMessageW(edit, EM_SETSEL, snapshot.size(), snapshot.size());
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

std::string_view offered_video(std::string_view line, const std::vector<std::string>& links) {
    if (line.rfind("  [video", 0) != 0) return {};
    auto label_end = line.find("] ");
    if (label_end == line.npos) return {};
    auto url = line.substr(label_end + 2);
    if (skip_videos::valid_url(url) && std::find(links.begin(), links.end(), url) != links.end()) return url;
    return {};
}

void recall(HWND input, bool older) {
    if (older) {
        if (recall_depth == sent_lines.size()) return;
        if (!recall_depth) GetWindowTextW(input, draft, ARRAYSIZE(draft));
        ++recall_depth;
    } else {
        if (!recall_depth) return;
        --recall_depth;
    }
    const std::wstring_view text = recall_depth ? sent_lines[recall_depth - 1].c_str() : draft;
    SetWindowTextW(input, text.data());
    SendMessageW(input, EM_SETSEL, text.size(), text.size());
}

void submit(HWND window) {
    {
        std::lock_guard lock(panel_mutex);
        if (closing) return;
    }
    HWND input = GetDlgItem(window, command_edit);
    wchar_t value[max_input + 1]{};
    const int count = GetWindowTextW(input, value, ARRAYSIZE(value));
    if (!count) return;
    char utf8[max_input];
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, count, utf8, sizeof(utf8), nullptr, nullptr);
    if (!bytes) {
        log("Enter a valid message of up to 2048 UTF-8 bytes.");
        SetFocus(input);
        return;
    }
    const std::string_view text(utf8, bytes);
    std::string reply;
    std::vector<std::string> links;
    {
        std::lock_guard lock(world_mutex);
        reply = client_command(world, text, links);
    }
    std::string_view lines(reply);
    while (!lines.empty()) {
        auto end = lines.find('\n');
        auto line = lines.substr(0, end);
        auto url = offered_video(line, links);
        if (auto label = write_log_line(line.substr(0, line.size() - url.size()), url)) append_line(*label, url);
        if (end == lines.npos) break;
        lines.remove_prefix(end + 1);
    }
    // A queued chat message has no local reply. Keep rejected chat available for editing.
    auto line = trim(text);
    const bool local = !line.empty() && line.front() == '/' && std::none_of(line.begin(), line.end(), control_character);
    if (reply.empty() || local) {
        if (!line.empty()) {
            sent_lines.emplace_front(value, count);
            if (sent_lines.size() > 64) sent_lines.pop_back();
        }
        recall_depth = 0;
        SetWindowTextW(input, L"");
    }
    SetFocus(input);
}

HWND control(HWND parent, int id, LPCWSTR type, LPCWSTR caption, DWORD style, DWORD ex = 0) {
    HWND child = CreateWindowExW(ex, type, caption, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return child;
}

void click_link(HWND window, const ENLINK& link) {
    if (link.msg != WM_LBUTTONUP || link.wParam) return;
    CHARRANGE selection{};
    SendMessageW(link.nmhdr.hwndFrom, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    if (selection.cpMin != selection.cpMax) return;
    auto found = visible_links.find(link.chrg.cpMin);
    if (found == visible_links.end() || link.chrg.cpMax != link.chrg.cpMin + static_cast<LONG>(found->second.size())) return;
    wchar_t url[skip_videos::max_url_bytes + 1]{};
    TEXTRANGEW range{link.chrg, url};
    SendMessageW(link.nmhdr.hwndFrom, EM_GETTEXTRANGE, 0, reinterpret_cast<LPARAM>(&range));
    if (url != found->second) return;
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", url, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        log("Could not open the video URL in your browser. Select and copy the URL to open it manually.");
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_CREATE: {
        LoadLibraryExW(L"msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); // Registers MSFTEDIT_CLASS.
        if (!control(window, messages_label, L"STATIC", L"&Messages", 0) ||
            !control(window, messages_edit, MSFTEDIT_CLASS, L"", WS_TABSTOP | WS_VSCROLL | ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE) ||
            !control(window, command_label, L"STATIC", L"Room &chat, !server command, or /help for local commands:", 0) ||
            !control(window, command_edit, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE) ||
            !control(window, IDOK, L"BUTTON", L"&Send", WS_TABSTOP | BS_DEFPUSHBUTTON)) return -1;
        SendDlgItemMessageW(window, command_edit, EM_SETLIMITTEXT, max_input, 0);
        SendDlgItemMessageW(window, messages_edit, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        SendDlgItemMessageW(window, messages_edit, EM_EXLIMITTEXT, 0, max_history);
        SendDlgItemMessageW(window, messages_edit, EM_AUTOURLDETECT, AURL_ENABLEURL, 0);
        SendDlgItemMessageW(window, messages_edit, EM_SETEVENTMASK, 0, ENM_LINK);
        return 0;
    }
    case WM_SIZE: {
        if (w == SIZE_MINIMIZED) return 0; // Text set in an empty control scrolls out of view.
        int width = LOWORD(l), height = HIWORD(l);
        MoveWindow(GetDlgItem(window, messages_label), 8, 6, width - 16, 18, TRUE);
        MoveWindow(GetDlgItem(window, messages_edit), 8, 25, width - 16, height - 86, TRUE);
        MoveWindow(GetDlgItem(window, command_label), 8, height - 54, width - 16, 18, TRUE);
        MoveWindow(GetDlgItem(window, command_edit), 8, height - 32, width - 90, 24, TRUE);
        MoveWindow(GetDlgItem(window, IDOK), width - 74, height - 32, 66, 24, TRUE);
        InvalidateRect(window, nullptr, TRUE); // Wine can leave moved controls unpainted.
        return 0;
    }
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {380, 200};
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { submit(window); return 0; }
        if (LOWORD(w) == messages_edit && HIWORD(w) == EN_KILLFOCUS) { update_messages(window); return 0; }
        break;
    case WM_SETFOCUS:
        SetFocus(GetDlgItem(window, command_edit));
        return 0;
    case WM_NOTIFY: {
        const auto& header = *reinterpret_cast<const NMHDR*>(l);
        if (header.hwndFrom == GetDlgItem(window, messages_edit)) {
            if (header.code == EN_LINK) click_link(window, *reinterpret_cast<const ENLINK*>(l));
            return 0; // Let Rich Edit handle selection and copying normally.
        }
        break;
    }
    case refresh:
        update_messages(window);
        return 0;
    case activate:
        if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
        SetFocus(GetDlgItem(window, command_edit));
        return 0;
    case WM_DESTROY: {
        recall_depth = 0;
        std::lock_guard lock(panel_mutex);
        panel = nullptr;
        update_posted = false;
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(window, message, w, l);
}

void panel_thread(HWND owner) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    cls.lpszClassName = class_name;
    HWND window = nullptr;
    if (RegisterClassW(&cls) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        window = CreateWindowExW(WS_EX_APPWINDOW, class_name, L"Toy Story 2: Archipelago commands", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 600, 400, owner, nullptr, cls.hInstance, nullptr);
    }
    if (window) {
        bool show;
        {
            std::lock_guard lock(panel_mutex);
            panel = window;
            show = !closing;
        }
        if (show) {
            ShowWindow(window, SW_SHOWNORMAL); // WM_SIZE lays out the controls before the text is set.
            update_messages(window);
            SendMessageW(window, activate, 0, 0);
        } else {
            DestroyWindow(window);
        }
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { DestroyWindow(window); continue; }
            if (msg.message == WM_KEYDOWN && msg.hwnd == GetDlgItem(window, command_edit)) {
                if (msg.wParam == VK_RETURN) { submit(window); continue; }
                if ((msg.wParam == VK_UP || msg.wParam == VK_DOWN) && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_CONTROL) >= 0) {
                    recall(msg.hwnd, msg.wParam == VK_UP);
                    continue;
                }
            }
            if (!IsDialogMessageW(window, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
    } else log("Could not open the Archipelago command window.");
    std::lock_guard lock(panel_mutex);
    running = false;
}

void open_command_panel(HWND owner) {
    std::unique_lock lock(panel_mutex);
    if (panel && !closing) { PostMessageW(panel, activate, 0, 0); return; }
    if (running) return;
    running = true;
    closing = false;
    try { std::thread(panel_thread, owner).detach(); }
    catch (const std::system_error&) {
        running = false;
        lock.unlock();
        log("Could not start the Archipelago command window.");
    }
}
} // namespace

void command_log(std::string_view message) {
    append_line(message, {});
}

void bind_command_key(int key) {
    command_key = key;
    if (!key) return;
    const auto binding = key >= VK_F1 && key <= VK_F24 ? "F" + std::to_string(key - VK_F1 + 1) : "virtual key " + std::to_string(key);
    log("Press " + binding + " in Toy Story 2 to open Archipelago chat and commands.");
}

void poll_commands() noexcept {
    if (!command_key) return;
    static bool held = false;
    const bool down = GetAsyncKeyState(command_key) < 0;
    if (std::exchange(held, down) || !down) return;
    HWND window = GetForegroundWindow();
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId()) return;
    try { open_command_panel(window); }
    catch (...) {} // An optional window must not interrupt the game's callbacks.
}

void close_commands() noexcept {
    std::lock_guard lock(panel_mutex);
    closing = true;
    if (panel) PostMessageW(panel, WM_CLOSE, 0, 0);
}
} // namespace ap
