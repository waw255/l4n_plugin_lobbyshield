# LobbyScreening

《求生之路 2》L4N 插件：搜索、筛选、查看 Steam 大厅。

本插件由 AI 开发，未经人工修改。

## 功能

- 分批搜索大厅，自动去重。
- 字符串、数字、距离、空位和战役筛选。
- 查看大厅元数据和可用服务器信息。
- 配置保存、加载、删除。
- `lobbyshield` 控制台命令。
- 可自定义快捷键、中文输入、导出 JSONL。

## 界面

![大厅筛选界面](res/example-window.png)

- 左上：设置 Steam 搜索条件和本地显示筛选。
- 右上：保存、加载和删除筛选配置。
- 左下：浏览大厅列表；右下：查看详情或加入游戏。
- 右上角：设置快捷键和调试区。

## 安装

1. 安装 L4N，编译 `LobbyScreening.dll`。
2. 将 DLL 拖到游戏目录的 `bin/neko/plugins/`。
3. 启动游戏，按 `Shift+F10` 打开。

## 使用

- 控制台：`lobbyshield`、`lobbyshield open`、`lobbyshield close`、`lobbyshield toggle`。
- 设置：修改快捷键，显示调试区。
- 选中大厅后点“加入游戏”。
- 调试区默认隐藏，日志默认关闭。
- 配置位于 `bin/neko/plugins/LobbyScreening/`，记录位于 `bin/neko/LobbyScreening/`。

## 编译

需要 Windows、Visual Studio x86 C++、CMake 和 Ninja。在 x86 开发者命令行运行：

```text
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## 目录

- `src/`：插件代码。
- `tests/`：离线测试。
- `scripts/`：供 AI 使用的安装辅助脚本。
- `求生之路2-Steam大厅字段说明.md`：字段说明。
- `THIRD_PARTY_NOTICES.md`：第三方声明。
- `LICENSE`：MIT License。

## 说明

项目使用游戏已登录的 Steam 会话，不读取账号密码。Steam 单次最多返回 50 个大厅，分批搜索不保证完整。插件不包含 L4N 本体、Steam SDK 或游戏文件。
