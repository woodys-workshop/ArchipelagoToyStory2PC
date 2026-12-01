#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ap {
// Only during install_frames on the game thread. Stages one verified E8 rel32 call.
// All feature installers finish before any operand is changed. Duplicate sites are refused.
bool register_game_call(std::uintptr_t site, std::uintptr_t original,
                        std::uintptr_t replacement, std::string& reason);

// Replace code bytes and restore the page protection. False if the page cannot be made writable.
bool write_code(std::uintptr_t site, const void* bytes, std::size_t size);

// register_game_call for a native function given by address or pointer and a replacement function.
template<class Original, class Replacement>
bool register_game_call(std::uintptr_t site, Original original, Replacement* replacement, std::string& reason) {
    return register_game_call(site, reinterpret_cast<std::uintptr_t>(original),
                              reinterpret_cast<std::uintptr_t>(replacement), reason);
}
}
