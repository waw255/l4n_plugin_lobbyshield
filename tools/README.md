# 独立工具

`steam_lobbies.py` 是早期大厅查询脚本，不参与插件构建。

需要 64 位 Python、已登录的 Steam 和 `steam_api64.dll`。脚本先查自身目录，再查 SteamVR 目录。DLL 不随项目分发。

它独立初始化和关闭自己的 Steam 会话；游戏内插件复用游戏会话，两者实现独立。

```text
python tools/steam_lobbies.py
```
