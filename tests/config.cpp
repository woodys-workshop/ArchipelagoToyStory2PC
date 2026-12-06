#include "../src/config.hpp"

#include <windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ap;

void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void check_client_options(const std::filesystem::path& path) {
    const std::string room = "[Archipelago]\nEnabled=true\nServer=ws://localhost:38281\nSlot=Buzz\n";
    IniStatus status{true, "stale error"};
    expect(!load_config(path, status) && !status.enabled && status.error.empty(), "missing INI should be quiet");
    auto read = [&](const std::string& text) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
        file.close();
        expect(file.good(), "could not write config fixture");
        auto config = load_config(path, status);
        expect(!config || (status.enabled && status.error.empty()), "valid INI status");
        return config;
    };
    auto dormant = [&](const std::string& text) {
        expect(!read(text) && !status.enabled && status.error.empty(), "unconfirmed opt-in should be quiet");
    };
    auto bad = [&](const std::string& text, const char* reason) {
        expect(!read(text) && status.enabled && status.error.find(reason) != status.error.npos, "missing BAD INI reason");
        expect(status.error.find("private") == status.error.npos, "BAD INI reason exposed fixture data");
    };

    const std::string without_enabled = "[Archipelago]\nServer=localhost\nSlot=Buzz\n";
    for (auto enabled : {"", "Enabled=false\n", "Enabled=1\n", "Enabled=maybe\n"}) {
        dormant(without_enabled + enabled + "[Client]\nCommandKey=119\nCoinLog=true\n");
    }
    auto defaults = read(room);
    expect(defaults && defaults->command_key == 119 && !defaults->coin_log && defaults->hints_menu, "default client settings");
    expect(defaults->runtime_directory() == path.parent_path() / "ToyStory2AP", "runtime files must be under scripts/ToyStory2AP");
    const std::string server_ini = "[Archipelago]\nEnabled=TrUe\nSlot=Buzz\nServer=";
    auto hosted = read(server_ini + "wss://archipelago.gg:38281");
    expect(hosted && hosted->endpoint.url == "wss://archipelago.gg:38281/", "valid hosted room address was rejected");
    auto companion = read("[Archipelago]\nEnabled = true\nServer = ws://OmitBuzz:room-test@127.0.0.1:43469\n"
                          "Slot = OmitBuzz\nPassword = room-test\n");
    expect(companion && companion->endpoint.url == "ws://127.0.0.1:43469/" && companion->player == "OmitBuzz" &&
           companion->password == "room-test", "companion-written room settings");
    auto check_endpoint = [&](const char* server, const char* url, bool secure) {
        auto config = read(server_ini + server + "\nPassword = field;#only");
        expect(config && config->player == "Buzz" && config->password == "field;#only",
               "only the INI fields supply room credentials");
        expect(config->endpoint.url == url && config->endpoint.secure == secure, "room connection URL");
    };
    check_endpoint("wss://other:p%40ss@[::1]:00443/a@b?q=x@y", "wss://[::1]:443/a@b?q=x@y", true);
    check_endpoint("ws://other@host?q=@x", "ws://host:38281/?q=@x", false);
    check_endpoint("host:42/path@name", "ws://host:42/path@name", false);
    check_endpoint("wss://host/a%2Fb?q=%40", "wss://host:38281/a%2Fb?q=%40", true);
    auto no_password = read(server_ini + "ws://other:private@host");
    expect(no_password && no_password->password.empty(), "userinfo cannot supply a missing Password");
    bad(server_ini, "Set Server");
    bad(server_ini + "wss://https://private:38281", "server port");
    for (auto server : {"ws://@host", "ws://private@@host", "ws://private%2@host", "ws://private%XZ@host", "ws://[private]@host"}) {
        bad(server_ini + server, "Malformed credentials");
    }
    for (auto server : {"ws://private@", "ws://private@/path", "ws://private@?q=host", "ws://private@:80"}) {
        bad(server_ini + server, "hostname");
    }
    for (auto server : {"ws://private@host:", "ws://private@host:0", "ws://private@host:65536", "ws://private@[::1]x"}) {
        bad(server_ini + server, "server port");
    }
    bad(server_ini + "ws://private@[::1", "IPv6");
    bad(server_ini + "https://private@host", "must use ws");
    bad(server_ini + "ws://private here@host", "Invalid server URL");
    bad(server_ini + "ws://" + std::string(2048, 'a') + "@host", "Invalid server URL");
    bad("[Archipelago]\nEnabled=true\nServer=ws://private@host\n", "Set Slot");
    bad("[Archipelago]\nEnabled=true\nSlot= \t\n", "Slot");
    auto custom = read(room + "[Client]\nCommandKey=120\nCoinLog=true\nHintsMenu=false\n");
    expect(custom && custom->command_key == 120 && custom->coin_log && !custom->hints_menu, "custom client settings");
    auto disabled_key = read("[CLIENT]\r\nCOMMANDKEY = 0\r\nCoinLOG = FALSE\r\nHINTSMENU = True\r\n" + room);
    expect(disabled_key && disabled_key->command_key == 0 && !disabled_key->coin_log && disabled_key->hints_menu,
           "disable binding before room section");

    for (auto setting : {"Seed=123", "[Options]\nskips=2", "[Generation]\nskips=\"easy\""}) {
        bad(room + setting, "Line 5");
    }
    for (auto value : {"", "-1", "255", "1000000000000", "F8", "119abc", "1.5"}) {
        bad(room + "[Client]\nCommandKey=" + value, "CommandKey");
    }
    for (auto fields : {"CoinLog=0", "CoinLog=1", "CoinLog=maybe", "CoinLog=", "Enabled=true", "CoinLog=true\ncoinlog=false",
                        "CommandKey=0\nCommandKey=119", "[Client]\nCoinLog=false", "HintsMenu=0", "HintsMenu=",
                        "HintsMenu=true\nhintsmenu=true"}) {
        bad(room + "[Client]\n" + fields, "Line ");
    }

    const std::string header = "\xef\xbb\xbf \t[ aRchipelago ]\r\n";
    const std::string enable = " \teNabLED = TrUe \t\r\n";
    for (auto field : {"Seed=private", "not a setting", "private=private"}) {
        bad(header + field + "\r\n" + enable, "Line 2:");
        bad(header + enable + field, "Line 3:");
    }
    bad("[Unknown]\nEnabled=false\n" + room, "Line 1:");
    bad("[Client\n" + room, "Line 1:");
    bad(header + enable + enable, "Duplicate setting");
    bad(header + "Password=" + std::string(1, '\0') + "\n" + enable, "UTF-8");
    bad(room + "Password=\xff", "UTF-8");
    dormant(header + "; Enabled=true\n# Enabled=true\nPassword=Enabled=true\nprivate\n");
    dormant(header + "[Client\n" + enable);
    dormant(header + "[Client]\n" + enable);
    dormant(header + "Enabled=false\n" + enable);
    dormant(header + enable + "Enabled=false\n");
    dormant(header + "Enabled=maybe\n" + enable);

    expect(!read(std::string("\xff\xfe[\0A\0", 6)) && !status.enabled && status.error.find("UTF-8") != status.error.npos,
           "undecodable INI without opt-in must be log-only");

    expect(!read(room + std::string(1024 * 1024, ';')) && !status.enabled && status.error.find("size limit") != status.error.npos,
           "oversized INI must be log-only");

    const auto locked = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    expect(locked != INVALID_HANDLE_VALUE, "could not lock fixture");
    const auto unreadable = load_config(path, status);
    CloseHandle(locked);
    expect(!unreadable && !status.enabled && !status.error.empty(), "read failure must be log-only");
}
}

int main() {
    wchar_t temp[MAX_PATH], path[MAX_PATH];
    auto length = GetTempPathW(MAX_PATH, temp);
    if (length == 0 || length >= MAX_PATH || !GetTempFileNameW(temp, L"apc", 0, path)) return 1;
    if (!DeleteFileW(path) || !CreateDirectoryW(path, nullptr)) return 1;
    try {
        check_client_options(std::filesystem::path(path) / "ToyStory2AP.ini");
        std::filesystem::remove_all(path);
        std::cout << "Client INI cases passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
