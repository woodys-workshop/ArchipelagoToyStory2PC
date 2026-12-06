#pragma once

#include "api.hpp"

namespace ap {
// Configure only for an enabled client. Poll from menu, selector and gameplay frames outside world_mutex.
void configure_commands(const Config& config);
#ifdef _WIN32
void bind_command_key(int key);
void poll_commands() noexcept;
void close_commands() noexcept;
#else
inline void bind_command_key(int) {}
inline void poll_commands() noexcept {}
inline void close_commands() noexcept {}
#endif

// The caller holds world_mutex and displays the reply after releasing it.
std::string client_command(World& state, std::string_view line, std::vector<std::string>& video_links);

// Mirror player-visible log lines here, including formatted AP PrintJSON messages.
void command_log(std::string_view label, std::string_view public_url);
bool coinlog_enabled();
bool quick_loads_enabled(const World& state); // Native entry and results prompts; caller holds world_mutex.
int jump_scare_mode(const World& state); // 0: full, 1: quiet, 2: off; caller holds world_mutex.
}
