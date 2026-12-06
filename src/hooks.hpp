#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace ap {
// Stage one verified E8 rel32 call on the game thread. Duplicate sites are refused.
bool register_game_call(std::uintptr_t site, std::uintptr_t original,
                        std::uintptr_t replacement, std::string& reason);

// Code from the identified executable, relocated to its loaded address.
const std::uint8_t* original_game_code(std::uintptr_t site, std::size_t size);
std::uintptr_t original_game_callee(std::uintptr_t site, std::uint8_t* args = nullptr, std::size_t args_size = 0);
enum class GameHooks { none, profile_menu, gameplay };
bool set_game_hooks(GameHooks wanted, std::string& reason);
// The game thread selected AP play or opened the authenticated profile's Load Game screen.
bool save_binding_ready();

// An unaligned value in code or file bytes, by default a 32-bit operand.
template<class T = std::uint32_t> T operand(const void* address) {
    T value;
    std::memcpy(&value, address, sizeof(value));
    return value;
}

// Replace code bytes and restore the page protection. False if the page cannot be made writable.
bool write_code(std::uintptr_t site, const void* bytes, std::size_t size);

// Set a value for the enclosing scope and put the previous one back on exit.
template<class T> struct ScopedValue {
    T& setting;
    T original;
    ScopedValue(T& setting, T value) : setting(setting), original(std::exchange(setting, value)) {}
    ~ScopedValue() { setting = original; }
};

// register_game_call for a native function given by address or pointer and a replacement function.
template<class Original, class Replacement>
bool register_game_call(std::uintptr_t site, Original original, Replacement* replacement, std::string& reason) {
    return register_game_call(site, reinterpret_cast<std::uintptr_t>(original),
                              reinterpret_cast<std::uintptr_t>(replacement), reason);
}
}
