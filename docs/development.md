# 开发说明

## 源码分类

| 目录 | 内容 |
| --- | --- |
| `src/plugin/` | L4N 入口、插件 ABI、版本模板 |
| `src/core/` | 大厅数据、筛选、搜索规划、成员匹配与建房状态机、质量观察、分页和时间 |
| `src/steam/` | Steam 动态接口、大厅搜索、成员聊天、服务器查询 |
| `src/game/` | 原生建房、玩法同步、大厅上下文、连接采样、游戏线程桥接 |
| `src/maps/` | 本地 VPK 扫描、战役和章节解析 |
| `src/server/` | 服务器数据、名单筛选、排序和选服匹配 |
| `src/storage/` | JSON 配置、SQLite 缓存、后台写入队列 |
| `src/ui/` | 页面状态、输入路由和 D3D9 渲染 |
| `src/ui/widgets/` | 表格、分页、面板、划词和右键菜单 |
| `src/ui/theme/` | 配色、背景图片和主题设置 |
| `src/ui/input/` | Windows 中文输入 |
| `tests/unit/` | 数据、配置、状态机和控件测试 |
| `tests/integration/` | Steam / Windows 适配器、DLL 和游戏文件校验 |
| `tests/hosts/` | 独立 D3D9 窗口宿主 |
| `tests/fakes/` | 模拟 Steam、输入系统和控制台 DLL |
| `tools/` | 独立查询工具、MSVC 编码启动器 |
| `scripts/` | 供 AI 使用的安装辅助脚本 |
| `third_party/` | 第三方源码与协议 |

自有头文件从 `src/` 根引用，例如 `#include "storage/config.h"`。生成的 `version.h` 放在构建目录。各目录的构建目标分别写在 `src/CMakeLists.txt` 和 `tests/CMakeLists.txt`。

`overlay.cpp` 按输入、频道配置、匹配流程、房主流程、服务器、页面布局和渲染生命周期分区。通用控件放在 `widgets/`，不要在各页重复实现。

## 构建和检查

使用 Windows x86 MSVC 开发者命令行：

```text
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

产物仍为 `build/LobbyScreening.dll`。仅构建插件可在配置时加 `-DBUILD_TESTING=OFF`。测试使用模拟接口和独立宿主，不启动游戏；`engine_binary_check` 在本机有对应游戏文件时核对指纹。

## 线程和接口约定

- 渲染线程串行推进控制器和匹配状态，再绘制界面。窗口消息通过原子变量和队列交接，不直接修改页面状态。
- Steam 会话归游戏所有。插件只使用已加载的接口，不初始化或关闭该会话。
- Steam 大厅搜索共用一个请求槽。频道和匹配各存结果，下一批等待上一批回调或超时。
- 大厅搜索回调读取当前批次并入队；成员和聊天回调投递事件。控制器在 `tick()` 中合并结果。
- 原生建房、改玩法和断开连接在游戏窗口线程执行。跨线程通过 Bridge 发消息，调用引擎时不持有插件锁。
- 建房任务代次随开始、结束递增；Bridge 丢弃未执行的旧请求，已执行结果带原代次，不能重新启动已结束的任务。
- 大厅权限、物理游戏状态和任务阶段独立维护。网络观察只在建房任务使用固定窗口，成员匹配保持原有规则。
- 自动断开前重新核对连接身份，不能断开玩家后来切换的服务器。
- JSON 和 SQLite 通过同一写入队列保存。自动记忆提交快照，手动保存作为写入屏障。详见[文件读写](storage.md)。
- 背景图片异步解码，D3D 纹理在渲染线程创建和释放。设备 Reset 前释放相关资源。

`hosting_ui_fixture` 复用实际界面和驱动，以模拟原生适配器测试权限切换、聊天、取消、冻结队列和成功关窗。测试接口只出现在 `build/fixtures/` 的测试 DLL 中，正式 DLL 不包含这些导出。

## 本地资料

`local-only/` 被 Git 忽略，用于研究记录、历史备份和临时工具。游戏数据、编译产物和个人配置也不放入源码提交。
