# LobbyScreening

《求生之路 2》L4N 插件。筛大厅、找服务器、建房匹配。

**纯 AI 项目，100% AI 生成，全程 AI 开发，无人工修改。代码是 AI 写的，界面是 AI 做的，Bug 是 AI 修的，文档也是 AI 写的；AI 写、AI 改、AI 调试、AI 测试，AI 含量拉满。再强调一次：AI 生成，AI 生成，还是 AI 生成，从头到尾都是 AI。**

![LobbyScreening 功能总览](res/overview.png)

## 安装

1. 先安装 L4N。
2. 把编译好的 `LobbyScreening.dll` 拖进游戏目录的 `bin/neko/plugins/`。
3. 启动游戏，按 `Shift+F10` 打开。快捷键可在设置里改。

## 界面

**大厅频道**：按战役、模式、难度、空位和 Steam 字段筛选，查看详情，直接加入。

![大厅频道](res/lobby-channel.png)

**大厅匹配**：多选地图匹配，创建原生大厅，按 ID 加入。支持候选确认、网络观察和异常换房，建房与匹配配置分开保存。

![大厅匹配](res/lobby-matching.png)

**服务器**：Steam 组、互联网、游玩历史、收藏夹。支持搜索、关键词与 IP 黑白名单，查看玩家和规则。

![服务器](res/server-browser.png)

## 使用

- 双击大厅或服务器加入，双击配置加载；可在设置里关闭。
- “默认玩法”分别记住上次开始游戏、匹配大厅时的配置。
- 关闭主窗口，匹配继续在小窗口运行；停止任务点取消。
- 控制台输入 `lobbyshield` 开关界面，也支持 `open`、`close`、`toggle` 子命令。
- 设置里可改主题、背景、小窗口位置，也能打开配置目录。
- 配置、缓存和日志都在插件目录的 `LobbyScreening/` 下。调试日志默认关闭。

## 编译

需要 Windows、Visual Studio x86 C++、CMake 和 Ninja。在 x86 开发者命令行运行：

```text
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

产物：`build/LobbyScreening.dll`。`scripts/` 是供 AI 使用的安装辅助脚本。

[常用案例教程](docs/tutorial.md) · [开发说明](docs/development.md) · [Steam 字段](docs/steam-lobby-fields.md) · [文件存储](docs/storage.md) · [第三方声明](THIRD_PARTY_NOTICES.md) · [MIT 协议](LICENSE)
