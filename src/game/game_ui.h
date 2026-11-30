#pragma once
#include <string>

namespace lobbyscreening {
enum class ConsoleAction { Open, Close, Toggle };
enum class CommandRegistration { Registered, Unavailable, NameConflict, Failed };
using ConsoleCallback = void (*)(ConsoleAction);
bool activate_game_ui();
bool disconnect_game(); // No arguments; caller must verify the current target on the game thread.
bool override_dedicated_server(const std::string& address);
bool restore_dedicated_server(); // Game window thread, restores only our unchanged override.
CommandRegistration register_lobby_command(ConsoleCallback callback);
}
