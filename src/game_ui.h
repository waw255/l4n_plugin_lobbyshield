#pragma once

namespace lobbyscreening {
enum class ConsoleAction { Open, Close, Toggle };
enum class CommandRegistration { Registered, Unavailable, NameConflict, Failed };
using ConsoleCallback = void (*)(ConsoleAction);
bool activate_game_ui();
CommandRegistration register_lobby_command(ConsoleCallback callback);
}
