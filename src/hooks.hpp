#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ap {
// Stage one verified E8 rel32 call on the game thread. Duplicate sites are refused.
bool register_game_call(std::uintptr_t site, std::uintptr_t original,
                        std::uintptr_t replacement, std::string& reason);

// Code from the identified executable, relocated to its loaded address.
const std::uint8_t* original_game_code(std::uintptr_t site, std::size_t size);
std::uintptr_t original_game_callee(std::uintptr_t site, std::uint8_t* args = nullptr, std::size_t args_size = 0);
enum class GameHooks { none, profile_menu, gameplay };
bool set_game_hooks(GameHooks wanted, std::string& reason);

// Replace code bytes and restore the page protection. False if the page cannot be made writable.
bool write_code(std::uintptr_t site, const void* bytes, std::size_t size);

// register_game_call for a native function given by address or pointer and a replacement function.
template<class Original, class Replacement>
bool register_game_call(std::uintptr_t site, Original original, Replacement* replacement, std::string& reason) {
    return register_game_call(site, reinterpret_cast<std::uintptr_t>(original),
                              reinterpret_cast<std::uintptr_t>(replacement), reason);
}
}
