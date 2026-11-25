# 《求生之路 2》Steam 大厅字段说明

这份手册介绍 LobbyScreening 搜索结果中的字段、常见取值和筛选方法。字段来自 Steam 大厅数据及插件自己的记录。

> 大厅元数据由游戏或大厅提供，可能不准确或已经过期。官方接口、社区记录和本机观察分别标注；没有可靠依据的值保留为“待确认”。

## 快速理解

一个大厅的记录可以简化成下面这样：

```json
{
  "id": "<大厅 ID>",
  "steam_member_count": 1,
  "steam_member_limit": 8,
  "server": null,
  "metadata": [
    { "key": "Game:campaign", "value": "L4D2C1" },
    { "key": "Game:state", "value": "lobby" },
    { "key": "Members:numPlayers", "value": "99" },
    { "key": "Members:numSlots", "value": "8" }
  ]
}
```

上面是删减示例：战役是“死亡中心”，状态是“大厅”；大厅声明 `99` 人、`8` 个名额，而 Steam 接口返回的大厅成员数是 `1`。**两种人数不是同一个字段，也不能单凭差异认定恶意。**

`metadata` 中的每项都是 `key`（字段名）和 `value`（值），值以字符串保存。下面列出的取值主要来自本机搜索记录，不保证涵盖所有可能情况。

## 大厅基本信息

这些字段位于大厅记录中，不属于 `metadata`：

| 字段 | 说明 |
| --- | --- |
| `id` | 大厅的 Steam ID，用于区分大厅；不是玩家 ID。 |
| `steam_member_count` | Steam 接口返回的大厅成员数，不一定等于游戏服务器里的实时人数。 |
| `steam_member_limit` | Steam 接口返回的大厅成员上限。 |
| `server` | Steam 接口或大厅元数据提供的服务器信息，可能包含 IP、端口和 Steam ID；`address_source` 标明地址来源，`null` 表示未取得信息。 |
| `install_state` | 插件推断的地图安装状态：`installed` 已找到，`not_installed` 可能未安装，`unknown` 未知。它不是大厅原始字段。 |
| `metadata` | 大厅提供的原始字段列表。 |
| `metadata_errors` | 读取元数据失败的次数或触及安全上限的次数；大于 `0` 时，字段可能不完整。 |

`steam_member_count` 和 `steam_member_limit` 显示为 `null` 时，表示插件没有取得可用值，不能直接理解为人数或上限是 `0`。未加入大厅时，也不保证能取得房主或完整成员名单。

当前版本只显示搜索结果提供的信息，不会为了读取详情临时加入大厅，也不主动查询延迟。

## 游戏信息：`Game:*`

| 字段 | 常见值 | 说明 |
| --- | --- | --- |
| `Game:campaign` | `L4D2C1`、`L4D2C13`、`CarriedOff` | 战役 ID；可以是官方战役，也可以是附加战役。 |
| `Game:chapter` | `1`、`2`、`3` 等 | 章节编号，具体含义要结合战役和模式。 |
| `Game:mode` | `coop`、`versus` 等 | 游戏模式，见下表。 |
| `Game:state` | `lobby`、`game`、`finale` | `lobby` 通常是大厅；`game` 和 `finale` 通常归入游戏中。 |
| `Game:difficulty` | `easy`、`normal`、`hard`、`impossible` | 分别是简单、中等、困难、专家；也观察到 `Easy` 等首字母大写的值。 |
| `Game:dlcrequired` | `0` | DLC 要求相关字段。其他 Source 游戏的调试记录将 `0` 与不要求 DLC 一同显示，但 L4D2 中各位的具体含义仍待确认。 |
| `Game:maxrounds` | `3` | 名称提示可能是最大回合数；社区服务器查询也出现 `3`，但实际生效规则待确认。 |
| `Game:sk_versus` | `0`、`19`、`25` 等 | 社区 L4D2 匹配日志中也出现此字段；具体用途和计算方式未找到可靠说明。 |
| `Game:vanilla` | `0`、`1` | 可能与原版规则有关；社区服务器查询示例有 `0`，但 `0` 和 `1` 的确切含义待确认，不能据此判断是否有插件。 |

上述字段的参考线索：[L4D2 社区匹配日志](https://github.com/Detanup01/gbe_fork/issues/169)、[L4D2 社区服务器查询示例](https://github.com/Yepoleb/l4d2query) 和 [Portal 2 匹配日志](https://steamcommunity.com/app/620/discussions/0/141136086915121419/)。Portal 2 的日志只能用作对照，不能直接当作 L4D2 的定义；服务器查询示例也不等同于 Steam 大厅查询。

### 游戏模式

| 值 | 含义 |
| --- | --- |
| `coop` | 战役合作 |
| `realism` | 写实 |
| `versus` | 对抗 |
| `survival` | 生存 |
| `scavenge` | 清道夫 |
| `mutation2` | Headshot：枪枪爆头 |
| `mutation3` | Bleed Out：血流不止 |
| `mutation5` | Four Swordsmen：四剑客 |
| `mutation7` | Chainsaw Massacre：电锯屠杀 |
| `mutation8` | Iron Man：钢铁人 |
| `mutation9` | Last Gnome On Earth |
| `mutation15` | Versus Survival：生存对抗 |
| `community3` | Riding My Survivor：骑师派对 |

这些突变模式名称可参照 [Steam 社区模式列表](https://steamcommunity.com/sharedfiles/filedetails/?id=3472891644) 和 [社区插件源码中的模式对照](https://github.com/zonde306/l4d2sc/blob/master/l4d2_abm.sp)。

### 官方战役 ID

| ID | 战役 | ID | 战役 |
| --- | --- | --- | --- |
| `L4D2C1` | 死亡中心 | `L4D2C8` | 毫不留情 |
| `L4D2C2` | 黑色狂欢节 | `L4D2C9` | 坠机险途 |
| `L4D2C3` | 沼泽激战 | `L4D2C10` | 死亡丧钟 |
| `L4D2C4` | 暴风骤雨 | `L4D2C11` | 寂静时分 |
| `L4D2C5` | 教区 | `L4D2C12` | 血腥收获 |
| `L4D2C6` | 短暂时刻 | `L4D2C13` | 刺骨寒溪 |
| `L4D2C7` | 牺牲 | `L4D2C14` | 最后一搏 |

此表使用 LobbyScreening 当前的显示名称；附加战役有自己的 ID，不包含在表中。

## 战役资料：`Game:MissionInfo:*`

| 字段 | 常见值或示例 | 说明 |
| --- | --- | --- |
| `Game:MissionInfo:Author` | `Valve`、作者名称 | 地图作者，不一定是房主或服主。 |
| `Game:MissionInfo:BuiltIn` | `1`、`0` | 通常 `1` 表示内置战役，`0` 表示非内置。 |
| `Game:MissionInfo:DisplayTitle` | `Carried Off`、`#L4D360UI_CampaignName_C1` | 战役标题；以 `#` 开头的值是游戏内的本地化标记。 |
| `Game:MissionInfo:InfectedOnly` | `0`、`1` | 根据社区反编译结果，游戏读取战役文件的 `infectedonly`，将 `0` 转为 `0`、非零值转为 `1`；具体影响待确认。 |
| `Game:MissionInfo:MissionFile` | `missions/campaign1.txt` | 战役描述文件路径，不是正在运行的 `.bsp` 地图文件。 |
| `Game:MissionInfo:SurvivorSet` | `1`、`2` | 通常 `1` 对应初代幸存者组，`2` 对应二代幸存者组。 |
| `Game:MissionInfo:Version` | `1`、`3`、`15` 等 | 战役资料版本，不是游戏程序版本。 |
| `Game:MissionInfo:Website` | 网址 | 战役资料里的网址，可能为空或失效。 |
| `Game:MissionInfo:addon` | `0`、`1` | 通常 `0` 表示非附加战役，`1` 表示附加战役；不能据此判断本机是否已安装。 |
| `Game:MissionInfo:workshopid` | `0`、创意工坊 ID | 相关的创意工坊条目 ID；`0` 表示没有提供有效的非零 ID。 |

插件会结合本机地图文件和 Steam 创意工坊状态推断是否安装；找到文件不代表已启用，无法确定时显示“未知”。

`InfectedOnly` 的读取方式来自社区对 [L4D2 服务端匹配模块的反编译](https://binaries.l4d2node.org/b/matchmaking_ds_srv.so/f/0x00038ab0)，不是 Valve 发布的字段说明。

## 模式与下载资料

这些字段可能描述附加模式或下载内容，具体对应关系仍需验证。

| 字段 | 常见值或示例 | 说明 |
| --- | --- | --- |
| `Game:ModeInfo:DisplayTitle` | 空字符串 | 模式的显示名称。 |
| `Game:ModeInfo:addon` | `0` | 与附加模式有关的标识，具体含义待确认。 |
| `Game:ModeInfo:workshopid` | `0`、创意工坊 ID | 模式相关的创意工坊 ID。 |
| `Game:DownloadInfo:Author` | 作者名称 | 下载内容的作者。 |
| `Game:DownloadInfo:DisplayTitle` | 标题 | 下载内容的名称。 |
| `Game:DownloadInfo:Website` | 网址 | 下载内容提供的网址。 |
| `Game:DownloadInfo:workshopid` | 创意工坊 ID | 下载内容相关的创意工坊条目 ID。 |

## 人数：`Members:*`

| 字段 | 常见值或示例 | 说明 |
| --- | --- | --- |
| `Members:numPlayers` | `1`、`4`、`99` | 大厅声明的玩家人数。 |
| `Members:numSlots` | `4`、`8`、`9` | 大厅声明的名额数。 |
| `Members:numMachines` | `1`、`2`、`99` | 关联的客户端机器数；一份社区 L4D2 调试日志在 `Members` 下同时列出它、`machine0` 和玩家。准确计数规则待确认，不应直接当作人数或 IP 数。 |

例如 `Members:numPlayers=99`、`Members:numSlots=8` 表示**声明人数超过声明容量**，不代表真实人数一定是 `99`。可以用 LobbyScreening 的“隐藏声明人数超过容量”观察其他结果，但该条件也可能误隐藏正常房间。

## 服务器与网络

以下都是大厅提供的字段，不能单独证明服务器的真实地址或归属。

| 字段 | 常见值或示例 | 说明 |
| --- | --- | --- |
| `Options:server` | `official`、`listen`、`dedicated`、`group` | 分别与官方、主机本地、专用、Steam 组服务器选项有关；它是大厅声明，`official` 不足以证明实际服务器由 Valve 运营。 |
| `Options:serverlist` | 服务器列表相关值 | 具体格式和用途待确认。 |
| `Options:action` | `custommatch` | 与匹配动作有关，具体含义待确认。 |
| `Options:createreason` | `searchempty` | 创建原因相关。Alien Swarm 的 Source SDK 源码把 `searchempty` 用于搜索无结果后创建公开大厅；L4D2 是否完全相同仍需验证。 |
| `Server:server` | `dedicated` | 服务器相关声明，不是服务器地址。 |
| `Server:type` | `dedicated` | 声明的服务器类型。 |
| `System:access` | `public` | 游戏声明的访问设置，不等同于直接读取 Steam 大厅权限。 |
| `System:lock` | 空字符串 | 与锁定状态可能有关；空值不能证明大厅可以加入。 |
| `System:netflag` | `teamlobby` | 可能与队伍大厅有关，具体含义待确认。 |
| `System:network` | `LIVE` | 游戏声明的网络环境标识。 |

参考：[L4D2 匹配调试日志](https://github.com/Detanup01/gbe_fork/issues/169)、[社区关于服务器类型的讨论](https://steamcommunity.com/app/550/discussions/1/3819658451377480334/) 以及 [Alien Swarm SDK 创建大厅的源码](https://github.com/Source-SDK-Archives/source-sdk-alien-swarm/blob/main/game/client/swarm/gameui/swarm/basemodpanel.cpp)。Alien Swarm 是同属 Source 引擎的另一款游戏，该源码只是旁证。

## 筛选示例

在 LobbyScreening 中设置“Steam 搜索条件”，然后重新开始搜索：

| 想找什么 | 设置 |
| --- | --- |
| 只找大厅阶段 | 字符串：`Game:state` `=` `lobby` |
| 只找死亡中心 | 字符串：`Game:campaign` `=` `L4D2C1` |
| 排除声明超过 8 人的结果 | 数字：`Members:numPlayers` `<=` `8` |
| 优先显示声明人数接近 2 的结果 | 接近值：`Members:numPlayers`，目标值 `2` |

接近值只改变排序，不会排除其他结果。多个条件会同时生效；大厅字段缺失、填写不实或大小写不同都可能影响匹配。在 LobbyScreening 的 Steam 搜索条件中选择“仅游戏”时，插件会分别查询 `game` 和 `finale`。

一份 [社区 L4D2 匹配调试日志](https://github.com/Detanup01/gbe_fork/issues/169)中，搜索设置出现过 `Near Members:numPlayers=99`。这是该次搜索使用的**排序目标**，不是某个大厅实际有 `99` 人的证明；这份日志来自模拟环境，也不能据此断定所有版本都这样搜索或解释异常房间的来源。

主界面的战役、状态、难度和人数异常复选框是**本地显示筛选**，可随时调整；它们不会删除完整记录。Steam 单次最多返回 50 个结果，分批搜索也不保证找全。

## 日志文件

调试日志默认关闭，手动启用后搜索记录和手动导出保存在插件目录旁的 `..\LobbyScreening\sessions`。文件为 JSONL 格式：每一行是一个 JSON 对象。

| 字段 | 说明 |
| --- | --- |
| `timestamp_utc` | 记录时间，使用 UTC。 |
| `status`、`error` | 记录状态和错误；例如 `success` 成功、`failed` 失败、`timeout` 超时。 |
| `query` | 本批搜索使用的条件。 |
| `returned` | 本批返回的大厅数量。 |
| `possibly_truncated` | 是否达到设置的结果上限；`true` 表示可能遗漏。 |
| `lobbies` | 本批大厅记录。 |
| `display_filter` | 导出显示列表时使用的本地筛选条件。 |
| `key_bytes_hex`、`value_bytes_hex` | 遇到非 UTF-8 文本时保留的原始字节。 |

旧版记录可能已随旧目录更名到 `..\LobbyScreening\sessions`，也可能仍在 `..\LobbyShield\sessions` 或 `%LOCALAPPDATA%\LobbyShield\sessions`。记录可能包含大厅 ID 或服务器地址，分享前请先检查。

## 参考资料

- [Steamworks：Steam 大厅与匹配](https://partner.steamgames.com/doc/features/multiplayer/matchmaking)
- [Steamworks：ISteamMatchmaking 接口](https://partner.steamgames.com/doc/api/ISteamMatchmaking)
- [Steamworks：ISteamUGC 接口](https://partner.steamgames.com/doc/api/ISteamUGC)
- [社区 L4D2 匹配日志](https://github.com/Detanup01/gbe_fork/issues/169)：字段、人数排序示例。
- [社区 L4D2 服务器查询工具](https://github.com/Yepoleb/l4d2query)：服务器返回数据示例，并非大厅接口文档。
- [社区 L4D2 服务端反编译](https://binaries.l4d2node.org/b/matchmaking_ds_srv.so/f/0x00038ab0)：战役资料读取线索。
- [Alien Swarm SDK 源码镜像](https://github.com/Source-SDK-Archives/source-sdk-alien-swarm/blob/main/game/client/swarm/gameui/swarm/basemodpanel.cpp)：另一款 Source 游戏的创建原因线索。
- 本机旧版搜索记录与游戏战役资料；字段名称和示例取值整理于 2026-11-25。
