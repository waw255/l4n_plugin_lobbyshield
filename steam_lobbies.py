import ctypes
import json
import os
import sys
import time
import winreg
from collections import Counter
from pathlib import Path


APP_ID = "550"
LOBBY_MATCH_LIST_CALLBACK = 510


def steam_path():
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as key:
        return Path(winreg.QueryValueEx(key, "SteamPath")[0])


def find_steam_api():
    candidates = [
        Path(__file__).with_name("steam_api64.dll"),
        steam_path() / "steamapps/common/SteamVR/bin/win64/steam_api64.dll",
        steam_path() / "steamapps/common/SteamVR/bin/vrwebhelper/win64/steam_api64.dll",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError("未找到 64 位 Steam API，请将 steam_api64.dll 放在程序旁边。")


class SteamLobbies:
    def __init__(self):
        os.environ["SteamAppId"] = APP_ID
        os.environ["SteamGameId"] = APP_ID
        self.dll = ctypes.CDLL(str(find_steam_api()))
        self._bind()
        if not self.dll.SteamAPI_InitSafe():
            raise RuntimeError("Steam API 初始化失败，请检查 Steam 是否已登录并拥有《求生之路 2》。")
        self.matchmaking = self.dll.SteamAPI_SteamMatchmaking_v009()
        self.utils = self.dll.SteamAPI_SteamUtils_v010()
        if not self.matchmaking or not self.utils:
            self.dll.SteamAPI_Shutdown()
            raise RuntimeError("Steam API 版本不兼容。")

    def _bind(self):
        pointer = ctypes.c_void_p
        uint64 = ctypes.c_uint64
        integer = ctypes.c_int
        boolean = ctypes.c_bool
        signatures = {
            "SteamAPI_InitSafe": (boolean, []),
            "SteamAPI_Shutdown": (None, []),
            "SteamAPI_RunCallbacks": (None, []),
            "SteamAPI_SteamMatchmaking_v009": (pointer, []),
            "SteamAPI_SteamUtils_v010": (pointer, []),
            "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter": (None, [pointer, integer]),
            "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter": (None, [pointer, integer]),
            "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter": (None, [pointer, ctypes.c_char_p, integer, integer]),
            "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter": (None, [pointer, ctypes.c_char_p, ctypes.c_char_p, integer]),
            "SteamAPI_ISteamMatchmaking_RequestLobbyList": (uint64, [pointer]),
            "SteamAPI_ISteamMatchmaking_GetLobbyByIndex": (uint64, [pointer, integer]),
            "SteamAPI_ISteamMatchmaking_GetLobbyDataCount": (integer, [pointer, uint64]),
            "SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex": (
                boolean, [pointer, uint64, integer, pointer, integer, pointer, integer]
            ),
            "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers": (integer, [pointer, uint64]),
            "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit": (integer, [pointer, uint64]),
            "SteamAPI_ISteamUtils_IsAPICallCompleted": (boolean, [pointer, uint64, ctypes.POINTER(boolean)]),
            "SteamAPI_ISteamUtils_GetAPICallResult": (
                boolean, [pointer, uint64, pointer, integer, integer, ctypes.POINTER(boolean)]
            ),
        }
        for name, (return_type, argument_types) in signatures.items():
            function = getattr(self.dll, name)
            function.restype = return_type
            function.argtypes = argument_types

    def close(self):
        self.dll.SteamAPI_Shutdown()

    def search(self, distance=1, maximum=200, timeout=22, max_players=None, state=None):
        self.dll.SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(self.matchmaking, distance)
        self.dll.SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(self.matchmaking, maximum)
        if max_players is not None:
            self.dll.SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(
                self.matchmaking, b"Members:numPlayers", max_players, -2
            )
        if state:
            self.dll.SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter(
                self.matchmaking, b"Game:state", state.encode("utf-8"), 0
            )
        call = self.dll.SteamAPI_ISteamMatchmaking_RequestLobbyList(self.matchmaking)
        if not call:
            raise RuntimeError("Steam 未能开始大厅搜索。")
        failed = ctypes.c_bool()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.dll.SteamAPI_RunCallbacks()
            if self.dll.SteamAPI_ISteamUtils_IsAPICallCompleted(self.utils, call, ctypes.byref(failed)):
                if failed.value:
                    raise RuntimeError("Steam 大厅搜索失败。")
                count = ctypes.c_uint32()
                ok = self.dll.SteamAPI_ISteamUtils_GetAPICallResult(
                    self.utils, call, ctypes.byref(count), ctypes.sizeof(count),
                    LOBBY_MATCH_LIST_CALLBACK, ctypes.byref(failed)
                )
                if not ok or failed.value:
                    raise RuntimeError("无法读取 Steam 大厅搜索结果。")
                return [self._lobby(index) for index in range(count.value)]
            time.sleep(0.05)
        raise TimeoutError("Steam 大厅搜索超时。")

    def _lobby(self, index):
        lobby_id = self.dll.SteamAPI_ISteamMatchmaking_GetLobbyByIndex(self.matchmaking, index)
        data = {}
        count = self.dll.SteamAPI_ISteamMatchmaking_GetLobbyDataCount(self.matchmaking, lobby_id)
        for data_index in range(count):
            key = ctypes.create_string_buffer(256)
            value = ctypes.create_string_buffer(8192)
            if self.dll.SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex(
                self.matchmaking, lobby_id, data_index, key, len(key), value, len(value)
            ):
                data[key.value.decode("utf-8", "replace")] = value.value.decode("utf-8", "replace")
        return {
            "id": str(lobby_id),
            "members": self.dll.SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(self.matchmaking, lobby_id),
            "limit": self.dll.SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit(self.matchmaking, lobby_id),
            "data": data,
        }


if __name__ == "__main__":
    try:
        steam = SteamLobbies()
        try:
            lobbies = steam.search(
                max_players=8 if "--filtered" in sys.argv else None,
                state="lobby" if "--lobby" in sys.argv else None,
            )
            if "--summary" in sys.argv:
                print("大厅数量:", len(lobbies))
                print("字段:", dict(Counter(key for lobby in lobbies for key in lobby["data"])))
                for field in ("Game:mode", "Game:state", "Game:campaign", "Game:chapter", "Game:difficulty", "Game:MissionInfo:DisplayTitle", "Members:numPlayers", "Members:numSlots", "Options:server", "System:access"):
                    print(field, dict(Counter(lobby["data"].get(field, "") for lobby in lobbies)))
                for lobby in lobbies[:8]:
                    print({
                        key: value for key, value in lobby["data"].items()
                        if any(term in key.lower() for term in ("server", "state", "access", "network", "mode", "num"))
                        and not any(term in key.lower() for term in ("name", "id", "adr", "ip", "steam", "xuid"))
                    })
            else:
                print(json.dumps(lobbies, ensure_ascii=False, indent=2))
        finally:
            steam.close()
    except Exception as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
