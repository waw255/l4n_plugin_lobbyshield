# Lobby Screening

面向 32 位《求生之路 2》的 L4N 大厅筛选插件。它通过游戏已登录的 Steam 会话搜索、查看大厅；选择房间后可以交由 Steam 和游戏正常加入。

字段说明见 [求生之路 2 Steam 大厅字段说明](求生之路2-Steam大厅字段说明.md)。

## 使用

1. 自行启动游戏，在菜单或游戏内按 **Shift+F10** 打开 / 关闭窗口。打开时会释放游戏鼠标；关闭窗口会停止发起新的搜索请求。
2. 设置搜索条件后点击“搜索一轮”或“持续搜索”。下方的本地筛选立即影响显示；Steam 搜索条件在下次搜索时生效。
3. 点击“+ 字符串条件”或“+ 数字条件”添加条件，取消勾选可停用单条条件，点击“删除”移除。启用的条件需同时满足；接近值只改变排序。
4. 选择大厅后点击“加入游戏”，插件会先停止搜索，再由 Steam 处理加入请求。关闭窗口或加入时，已经发出的 Steam 搜索请求可能仍需等待其回调，但不会继续发起新批次。
5. 使用游戏原生大厅搜索前，请停止本工具并等待当前请求结束；两者可能互相取消。一次最多返回 50 条，分批搜索也不能保证找全。

## 配置

窗口右上角可保存、加载或还原筛选配置。点击“保存配置”，输入文件名并确认后会加入列表；同名文件不会被覆盖。选择配置后点击“加载所选”；“还原默认”恢复内置默认条件。

配置自动保存在插件目录相对路径 `LobbyScreening\cfg`，即本机 `E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\plugins\LobbyScreening\cfg`。插件加载时会创建 `default.cfg`；每次成功开始搜索会将当时的搜索和显示筛选写入 `last.cfg`，下次默认加载。窗口大小和位置也会记住；如果超出游戏画面，会在下次打开时恢复到可见范围。最大化按钮控制插件窗口，不改变游戏窗口模式。

附加战役安装状态由 Steam 创意工坊状态和本机地图文件尽力判断，找不到可靠证据时显示未知。人数异常仅是筛选线索，不代表恶意。

## 调试与导出

默认不记录搜索结果。展开“调试日志与导出”，手动勾选“记录搜索日志”才开始逐批保存；每次启动游戏默认关闭。也可以在日志关闭时手动导出显示列表或全部列表。日志和导出文件位于插件相邻的 `..\LobbyScreening\sessions`，即 `E:\SteamLibrary\steamapps\common\Left 4 Dead 2\bin\neko\LobbyScreening\sessions`；需要时自动创建。记录可能包含大厅 ID、服务器地址等信息，分享前请检查。

插件不要求 Steam 密码，不初始化或关闭游戏的 Steam 会话。游戏内覆盖层使用 L4N 的 D3D9 设备回调；鼠标释放、DXVK、窗口缩放以及 Steam 加入行为仍需在实际游戏中验证。

## 安装与卸载

构建后运行 `scripts\install.ps1`，在游戏关闭时安装 `LobbyScreening.dll` 到 `bin\neko\plugins`。脚本会先把旧版同名插件和 `LobbyShield.dll` 备份到项目的 `backups`，再移除旧插件，避免两个版本同时加载。如果新日志目录不存在，会将旧的 `bin\neko\LobbyShield` 目录更名为 `bin\neko\LobbyScreening`，保留历史记录；如果新目录已存在，旧目录保持原样。

卸载时关闭游戏并从 `bin\neko\plugins` 删除 `LobbyScreening.dll`。配置位于 `bin\neko\plugins\LobbyScreening`，日志位于 `bin\neko\LobbyScreening`，可按需自行删除。

## 构建与测试

要求 Visual Studio 的 x86 C++ 工具链、CMake、Ninja 和网络连接。CMake 下载并校验固定版本 Dear ImGui；它被静态链接。Ninja 构建会识别已安装的 MSVC 中、英文语言包，以正确追踪头文件依赖。

```text
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

不要在现有游戏进程里运行自动化测试；由用户自行启动游戏检查。第三方许可见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
