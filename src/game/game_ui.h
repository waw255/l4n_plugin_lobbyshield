#pragma once
#include <string>

namespace lobbyscreening {
enum class ConsoleAction { Open, Close, Toggle };
enum class CommandRegistration { Registered, Unavailable, NameConflict, Failed };
using ConsoleCallback = void (*)(ConsoleAction);
bool activate_game_ui();
bool disconnect_game(); // Game thread; verified automatic target or explicit player disconnect.
bool override_dedicated_server(const std::string& address);
bool restore_dedicated_server(); // Game window thread, restores only our unchanged override.
CommandRegistration register_lobby_command(ConsoleCallback callback);
}
