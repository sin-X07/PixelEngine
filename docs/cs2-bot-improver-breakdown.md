# CS2-Bot-Improver BOT 逻辑详细拆解

> 拆解时间：2026-12-01。来源：主仓库 + 9 个子模块仓库的实际源码（C# / C++），非 README 宣传语。
> 主仓库：https://github.com/ed0ard/CS2-Bot-Improver（1,415★，AGPL-3.0）
> 版本依据：BotAimImprover 2.1.8、Smarter-Bot 1.10.6、NadeSystem 1.2.3、BotBuyPatch 1.0.16、BotRandomizer 1.3.5、BotAI 1.9.1。

## 先说最重要的结论（读完再看细节）

1. **主仓库只是打包/集成仓**，真正的 BOT 逻辑分布在 9 个 git 子模块里，见下表。
2. **大部分“智能”仍在 CS2 原生 `CCSBot` 里**。这些插件的主流手法不是“写一个新的 BOT 大脑”，而是三招：① Hook / 内存补丁改原生 BOT 的分支条件与阈值；② 每 tick 强制改写原生 BOT 的消极计时器；③ 用预录数据表查表重放。唯一的例外是 NadeSystem（数据驱动的投掷决策）和 BotBuy（退款+重买的经济补丁）。
3. **README 宣称 ≠ 代码实现**，已核实两处出入：① “HLTV 职业选手特征映射到 BOT 行为”——代码里不存在，BotRandomizer 只做外观；② “修复大多数卡住情况”——BotController 代码里根本没有卡住检测与修复，真正的脱困逻辑在 BotState.Movement.cs 里（见 §3）。
4. **这是 CounterStrikeSharp / C# 插件 + Metamod 原生插件，跑在 CS2 Source 2 引擎上，不是 C++。学设计，别抄代码。**

### 子模块一览

| 子模块 | 仓库 | 语言 | 职责（一句话） |
|---|---|---|---|
| BotAI | ed0ard/CS2-BotAI | C# + 二进制补丁 | 改引擎原生 BOT 的分支/阈值（41 个内存补丁） |
| BotState | ed0ard/CS2-Smarter-Bot | C# | 每 tick 微调原生 BOT：急停、下蹲、假拆、闪光判定、FOV |
| BotAimImprover | ed0ard/CS2-Bullseye-Bot | C# | 瞄准点选择（17 个身体部位 + 4 套优先级） |
| NadeSystem | ed0ard/CS2-Bot-NadeSystem | C# | 投掷物：预录 lineup 查表重放 + 情境决策 |
| BotVision | XBribo/CS2-Bot-Vision | C++（Metamod） | 烟雾密度建模，改写“烟雾是否挡视线” |
| BotController | XBribo/CS2-Bot-Controller | C# + C++（Metamod） | 接管 BOT 的执行层：移动量、按键注入、录制回放 |
| BotBuy | ed0ard/CS2-Bot-Buy | C# | 经济补丁：退款+重买、队内掉枪、护甲代买 |
| BotRandomizer | ed0ard/CS2-Bot-Randomizer | C# | 外观随机：皮肤、刀、手套、探员、音乐盒 |
| BotHider | XBribo/CS2-Bot-Hider | C# | 身份伪装：假名、假 SteamID、假头像、假 ping |
| （主仓自带） | RoundDamageRecap | C# | 回合伤害回顾（纯展示，与 BOT 行为无关） |
| （主仓自带） | Panel | Apple-Style-GUI | Windows 启动器面板（与 BOT 行为无关） |

---

## 1. 总体架构：插件如何组合、谁负责什么、tick / 事件流

### 1.1 分层模型

```
┌─────────────────────────────────────────────────────────────┐
│  CS2 引擎原生 CCSBot（决策、寻路、状态机、开火，全部原生）   │
│  nav mesh 寻路 / 行为树 bt_config.kv3 / botprofile.db 模板   │
└──────────────────────────▲──────────────────────────────────┘
        ▲ 内存补丁 / Hook     ▲ 每 tick 改字段      ▲ 查表重放
┌───────┴────────┐  ┌─────────┴─────────┐  ┌────────┴────────┐
│ BotAI（41 补丁）│  │ BotState（微调层） │  │ NadeSystem（数据）│
│ 改分支/阈值     │  │ 改计时器/急停/假拆 │  │ 触发圆查表扔雷   │
└────────────────┘  └───────────────────┘  └─────────────────┘
┌────────────────┐  ┌───────────────────┐  ┌─────────────────┐
│ BotAimImprover │  │ BotVision（烟雾）  │  │ BotBuy（经济）   │
│ 改瞄准点        │  │ 改烟雾可见性判断   │  │ 退款+重买        │
└────────────────┘  └───────────────────┘  └─────────────────┘
┌────────────────┐  ┌───────────────────┐  ┌─────────────────┐
│ BotController  │  │ BotRandomizer      │  │ BotHider         │
│ 执行层接管      │  │ 外观随机           │  │ 身份伪装         │
└────────────────┘  └───────────────────┘  └─────────────────┘
```

- **决策权归属**：回合计划、选点、寻路、目标选择、开火决策全部由原生 `CCSBot` 完成；插件层不产生“意图”，只在既有决策的缝隙里修正。唯一有独立决策的是 NadeSystem（扔不扔、扔哪条 lineup）和 BotBuy（换不换枪）。
- **行为树参数**：原生 BOT 的行为树参数由 `overrides/scripts/{Low,Medium,High}/bt_config.kv3` 提供（见 §7），难度分档本质是“换 botprofile.db 模板 + 换 bt_config.kv3 参数表”。
- **原生配置**：`cfg/my_bot_normal_config.cfg` 是三档共用的原生参数开关（如 `bot_difficulty 5`、`bot_eco_limit 2800`、`bot_allow_rogues 0`、`bot_defense_rush_chance 0`、`bot_defer_to_human_goals 0`、`sv_bot_buy_molotov_weight 6` 等）。

### 1.2 插件间如何通信

没有统一的消息总线，通信方式有四种，各管各的：

| 方式 | 用途 | 代码依据 |
|---|---|---|
| **CounterStrikeSharp 插件 capability** | BotState 通过 capability `"botcontroller:api"` 取 BotController 的 API（切枪、压制 +use、锁武器），取不到就记日志跳过 | `BotState.Controller.cs:BotControllerBridge`，`OnAllPluginsLoaded` 解析 |
| **控制台命令跨插件调用** | BotState 发 `bv_reveal add/remove/clear {slot}` 命令，驱动 BotVision 的 reveal 名单（透烟揭示） | `BotState.SmokeReveal.cs:RevealThroughSmoke` |
| **共享引擎实体/字段** | Rush 天线归属写进一个 `info_target` 实体的 `TeamNum` 供行为树读取；掉落枪写 `OriginalOwnerXuid` 归属 | `BotState.RushAntenna.cs`、`BotBuy.cs:SetWeaponOriginalOwner` |
| **游戏事件** | 各插件各自监听 `EventRoundStart / EventPlayerHurt / EventBombBegindefuse / EventWeaponFire` 等，互不调用 | 各插件 `RegisterEventHandler` |

### 1.3 Tick / 事件流（每 tick 的固定顺序）

以 BotState 为例（`BotState.Tick.cs:OnTick`，由 `Load()` 注册 `Listeners.OnTick`）：

1. `ProcessFlashbangAvoidance()`——全图闪光弹预判掷骰；
2. `ExpireReveals(Server.CurrentTime)`——过期透烟揭示；
3. 遍历 `NativeAPI.GetMaxClients()` 个 slot（不用 `Server.MaxPlayers`，因其会缓存主菜单的 1 人上限），跳过非 BOT / 无效 pawn / 被玩家接管的 BOT；
4. 每个 BOT 依次：`InterruptReload()`（换弹打断）→ 门冷却判断 → `UpdateBotBehavior()`（强制改写原生计时器）→ `UpdateBotCombat()`（急停/狙击后撤/下蹲）→ `UpdateBotMovement()`（空中姿态/门/梯子，返回 false 则跳过后两步）→ `RecoverStuckBot()`（卡住恢复）→ `ApplyMapMovementFix()`（地图特例）。

另有独立的 1 秒重复计时器：`_gunReequipTimer = AddTimer(1.0f, ReequipGunForActiveBots, REPEAT)`（拿刀闲逛纠正）。

NadeSystem 另起一套扫描节奏：`_tick % 4 == 0` 时 `CheckBotZones()`，`_tick % 256 == 0` 时 `PruneCooldowns()`。

> → 对 PixelEngine 的借鉴：插件分层“原生决策 + 补丁微调 + 数据查表”的结构可以直接映射——PixelEngine 的 BOT 决策树是原生层，规则教练是“每 tick 改写 BOT 字段/计时器”的微调层，投掷物 AI 是“预录 lineup 查表”的数据层；三层之间用事件 + 共享字段通信，不要搞统一消息总线。

---

## 2. 瞄准（Bullseye-Bot / BotAimImprover v2.1.8）

> 文件：`CS2-Bullseye-Bot/BotAimImprover.cs`（407 行，单文件插件）。

### 2.1 这个插件只做一件事：瞄准点选择

核心结论：**它不控制反应时间、不做压枪/后坐力补偿、不做甩枪、不加人性化抖动**。它只在引擎原生 `PickNewAimSpot` 函数执行完之后，把原生选的瞄准点（只有 GUT 或 HEAD 两种）替换成自己算的点。README 里的“人性化瞄准、喷火、甩枪、躲闪光”分别在别处：甩枪/压枪在 BotAI 内存补丁（§2.5），躲闪光在 BotState.Flashbang（§5.4），反应时间在 bt_config.kv3（§7）。

实现机制：

- **Hook 点**：内存特征码定位原生 `PickNewAimSpot`（Windows 与 Linux 各一串 signature，`LinuxSignature = "55 48 89 E5 41 55 …"`），以 `HookMode.Post` 挂 `OnPickNewAimSpotPost`，只覆盖 `m_targetSpot` 的 12 个字节（xyz 三个 float）。加载前先校验 4 个 Schema 字段存在（`CCSPlayerPawn:m_pBot`、`CCSBot:m_targetSpot / m_enemy / m_isEnemyVisible`），缺失则插件直接停用。
- **门控**：`bot.IsEnemyVisible` 为假时直接返回，不做任何事（原生用的是上次已知位置）。

### 2.2 17 个瞄准点（全身派生点）

每个点用敌人的局部坐标系定义：`pos.xy = origin.xy + RIGHT × Lateral`（RIGHT 由敌人 yaw 算出），`pos.z = origin.z + eyeZ × Frac`。高度分数来自 tm_phoenix / ctm_sas 模型的脊柱骨世界高度，横向偏移来自 hitbox 半径 + 实测肩/肘宽度。

| # | 名称 | 高度（eyeZ 占比） | 横向（单位） |
|---|---|---|---|
| 0 | HEAD | 1.00 | 0 |
| 1 | NECK | 0.97 | 0 |
| 2 | JAW | 0.92 | 0 |
| 3 | CHEST | 0.82 | 0 |
| 4 | GUT | 0.67 | 0 |
| 5 | PELVIS | 0.60 | 0 |
| 6/7 | LEFT/RIGHT_CHEST | 0.82 | ∓8 |
| 8/9 | LEFT/RIGHT_SHOULDER | 0.92 | ∓8 |
| 10/11 | LEFT/RIGHT_GUT | 0.67 | ∓7 |
| 12/13 | LEFT/RIGHT_THIGH | 0.38 | ∓5 |
| 14/15 | LEFT/RIGHT_SHIN | 0.15 | ∓5 |
| 16 | FEET | +5（绝对 z 抬升） | 0 |

### 2.3 四套优先级表（按模式与武器切换）

| 优先级表 | 首选顺序 | 用途 |
|---|---|---|
| `_priorityHead` | HEAD → NECK → JAW → CHEST → GUT → PELVIS → 两侧胸/腹 → 肩 → 腿 → FEET | `bot_aim head` 模式 |
| `_priorityJaw` | JAW → NECK → HEAD → CHEST → GUT → PELVIS → … | MIXED 模式默认（非 body 武器） |
| `_priorityTrunk` | GUT → PELVIS → CHEST → 两侧腹/胸 → 肩 → JAW → NECK → HEAD → … | `bot_aim body` 模式；狙击枪在 head 模式下也用此表 |
| `_priorityBody` | GUT → PELVIS → 两侧腹 → CHEST → 两侧胸 → 肩 → JAW → NECK → HEAD → … | `bot_aim body` 模式（另一套躯干优先） |

**模式切换**（`bot_aim` 命令）：

- `mixed`（默认）：狙击/高散布武器（AWP、SSG08、P90、Bizon、Nova、XM1014、Sawedoff、MAG-7、左轮）→ `_priorityTrunk`（躯干优先）；其余武器 → `_priorityJaw`（下巴优先，次选脖子、头）。
- `head`：AWP → `_priorityTrunk`，其余 → `_priorityHead`。
- `body`：全部武器 → `_priorityBody`。

**选择算法**：按优先级表逐个点做射线检测（`PointVisibleFromEye`，从 BOT 眼位向目标点 trace，`TraceOptions.InteractsWith = Masks.SolidBrushOnly`，`res.Fraction >= 0.999f` 才算可见），第一个可见的点即胜出，写入 `m_targetSpot`。全部点都不可见则不改（保留原生选择）。

### 2.4 反应时间（不在瞄准插件里，在 bt_config.kv3）

三档难度的 `reaction_time`（`overrides/scripts/{Low,Medium,High}/bt_config.kv3`）：**Low 0.05、Medium 0.05、High 0.0**。关键发现：Low 与 Medium 的反应时间完全相同，只有 High 是 0，难度差异主要在瞄准插值与角度容忍，不在反应时间。配套的瞄准插值参数：

| 参数 | Low | Medium | High |
|---|---|---|---|
| `aim_target_acquisition_lerp_time`（索敌瞄准插值，越小越快） | 0.15（偏差 0.05） | 0.05（偏差 0.05） | **0.005**（偏差 0） |
| `aim_target_tracking_lerp_time`（跟枪插值） | 0.15 | 0.01 | 0.01 |
| `aim_target_tracking_focus_interval`（跟枪重聚焦间隔） | 0.1（偏差 0.05） | 0.05（偏差 0.02） | **0.01**（偏差 0） |
| `aim_max_duration`（单次瞄准最长耗时） | 0.6（偏差 0.3） | 0.05 | **0.01** |
| `aim_new_target_angle_tolerance`（切目标角度容忍） | 90.0 | 30.0 | **360.0** |
| `aim_target_acquisition_angle_penalty`（大角度转火惩罚） | 1.0（偏差 0.5） | 0.0 | 0.0 |
| `aim_target_acquisition_angle_penalty_reduction_ratio` | 0.15 | 0.0 | 1.0 |
| `aim_ready_angle_tolerance` | 3.0 | 0.1 | 1.0 |
| `aim_punch_angle_reaction_chance`（受击后准星恢复反应率） | 0.95 | 1.0 | 1.0 |

### 2.5 压枪 / 甩枪 / 散布（在 BotAI 内存补丁里，不在瞄准插件里）

| 补丁（`BotAI/gamedata.json`） | 机制 | 数字 |
|---|---|---|
| `AttackState_SkipSniperSpreadCheck` | 删掉狙击枪散布上限比较（`projected spread = rangeToEnemy × weapon inaccuracy`），狙击枪可甩狙 | AWP 上限 50.0、其他狙击枪 25.0 被 NOP 掉 |
| `SprayAllDistances_ForceHoldTrigger` | 火力间隔超 1 tick 时原本会松开扳机，补丁清标志位，全距离压枪不松扳机 | — |
| `AttackState_SkipFireRateCheck` | 跳过 `CBtActionAttack` 的下次开火时间戳检查 | 偏移 `+0xAC` |
| `AttackState_SkipSteadyFireShortcut` | 跳过 `HasViewBeenSteady` 检查 | — |
| `AttackState_SkipZoomFireShortcut` | 跳过 `IsWaitingForZoom` / 附近枪声检查 | — |
| `AttackState_CanStrafe_jne` | 跳过开火前的 `CanStrafe` / trace 结果门 | — |
| `ReloadCheck_LowerAmmoThreshold` | 换弹阈值 | `reloadAmmoRatio` 0.6f → **0.2f**（弹药剩 20% 才换弹） |

### 2.6 人性化（抖动 / 失误 / 下蹲 / 躲闪）

这个项目里**没有“瞄准抖动 / 散布 / overshoot”的显式人性化代码**。最接近“拟人化噪音”的是三处：

1. **按武器分档的随机战斗下蹲**（`BotState.Combat.cs:OnWeaponFire`，开火瞬间掷骰子决定 `bot.IsCrouching`）：步枪（AK/Galil/SG556/FAMAS/M4/AUG/M249）**0.50**，Negev **0.90**，USP/沙鹰 0.30，Glock/HKP2000/P250/Five-Seven 0.20，Elite/Tec-9/CZ75/左轮/SCAR-20/G3SG1 0.10，MP5SD/UMP-45/P90/霰弹/SSG08/AWP 0.05，MAC-10/MP9/Bizon 0.03。
2. **按武器类型分档的急停**（同文件，开火瞬间改速度）：手枪与部分冲锋枪（Glock/HKP2000/P250/Five-Seven/CZ75/Tec-9/MAC-10/MP9）速度 >70 时等比缩放到 70；步枪/狙击/机枪（USP/沙鹰/SSG08/AWP/SCAR-20/G3SG1/Galil/AK/SG556/FAMAS/M4/AUG/M249/Negev）速度直接清零。
3. **战斗躲闪率拉满**（BotAI 补丁 `AttackState_DodgeChance100_Always`）：原本需 `skill > 0.5 && (Outnumbered || CanSeeSniper)` 才把躲闪率设 100%，补丁改为无条件走 100% 躲闪分支；`LowSKill_JumpChance0` 把 `RandomInt(0,3)` 改为 `RandomInt(0,2)`，战斗躲闪不再跳（导航跳跃不受影响）。

另有**视角漂移归零**：`Upkeep_BotCOS_ZeroDrift` / `Upkeep_BotSIN_ZeroDrift` 删掉非狙击枪的视角漂移（yaw 上 `driftAmplitude * BotCOS(33 * curtime)`、pitch 上 `driftAmplitude * BotSIN(13 * curtime)` 被归零）——这是反人性化（让 BOT 更稳），不是加抖动。

### 2.7 防闪（在 BotState.Flashbang，不在瞄准插件）

见 §5.4。核心是“提前掷骰子决定这颗闪是否生效”，不是转身躲闪。

> → 对 PixelEngine 的借鉴：
> - **瞄准点不要只写 HEAD/BODY 两个点**：做一张 17 点的“全身派生点”表（头/脖/下巴/胸/腹/盆骨/双侧肩胸腹/大腿/小腿/脚），高度用“eyeZ 占比”、横向用“左右偏移”两个数定义，再配 3–4 套优先级表（爆头优先/下巴优先/躯干优先），按武器类型切换——AWP/霰弹/高散布枪默认躯干优先，步枪默认下巴优先（比纯爆头更像人）。
> - **选点算法只要“按优先级逐个射线检测，第一个可见的胜出”**：PixelEngine 里就是从 BOT 位置向每个候选点做射线遮挡检测，Fraction ≥ 0.999 才算可见，不用写复杂的评分函数。
> - **反应时间不要每档都变**：Low/Medium 都是 0.05、只有 High 是 0，难度感主要靠瞄准插值时间（0.15→0.05→0.005）与切目标角度容忍（90°→30°→360°）拉开——tactics.ini 的难度模板可以照抄这个思路。
> - **人性化噪音最便宜的做法是“按武器分档的随机下蹲率 + 按武器分档的急停”**：步枪开火后 50% 下蹲、Negev 90%、狙击 5%，手枪限速 70、步枪直接停步；humanizer 层的随机数必须走独立 RNG 流（`rng_humanizer_`），绝不碰全局 `rng_`。

---

## 3. 移动与卡住修复（BotState.Movement + BotAI 补丁 + BotController）

> 文件：`CS2-Smarter-Bot/BotState.Movement.cs`（332 行）、`CS2-BotAI/gamedata.json`（41 补丁中的移动组）、`CS2-Bot-Controller`（执行层）。

### 3.1 寻路本身：全部是原生的

**代码中未发现导航网格、寻路、路径点跟随的实现**。BotController 的 `IBotControllerApi` 里没有任何 `MoveTo / GoTo / SetWaypoint / FindPath` 方法；BotState.Movement.cs 也不做路径规划。分工是：

- **引擎原生 BOT 自己寻路**（nav mesh），未上锁时 `CCSBot::Update` 照常跑；
- **上层插件只给移动量**：接管后调用方每 tick 自己算方向，调 `StartUsercmdMovement(slot, forwardMove, leftMove)` 填两个 -1~1 的模拟量（原生层 `std::clamp(…, -1.0F, 1.0F)`，**没有“走/跑”两档速度开关**），再翻译成移动按钮（`forwardMove>0`→`kInForward`；`<0`→`kInBack`；`leftMove>0`→`kInMoveLeft`；`<0`→`kInMoveRight`），写进 `CBaseUserCmdPB.forwardmove/leftmove` 与 subtick 的 `analog_forward_delta/analog_left_delta`。
- **朝向没有直接 API**：没有 `SetYaw/SetViewAngles`；只能通过录制回放的 `ReplayCommandFrame`（pitch/yaw/roll + mouseDx/mouseDy）写回视角，或回放时调原生 `CCSPlayerPawn::SetEyeAngles`（yaw 归一化到 [-180,180)）。

BotController 的接管机制是**三档锁**（`Types.cs:LockKind`）：`All=0`（停 Update+Upkeep）、`Aim=1`（仅停 Upkeep）、`Weapon=2`（只锁武器槽）；上锁后 `HookedUpdate()` 用 `Supersede` 掉 `CCSBot::Update` 并写 `m_botAiTickedFlag=1`，`HookedViewUpdate()` 拦截 `Upkeep/UpdateLookAngles`。

### 3.2 卡住检测与修复：真正的逻辑在 BotState.Movement.cs

先纠正 README 的说法：**BotController 代码里根本没有卡住检测与修复**（全文无 `stuck/Stuck/Unstick` 标识符）。真正的脱困在 `BotState.Movement.cs:RecoverStuckBot`，且只在原生 `bot.IsStuck` 为真时介入：

**判定“真卡住”（双条件，任一满足即脱困）**：

| 条件 | 阈值 |
|---|---|
| A | `elapsed >= 1.0f` 且期间最大速度 `maxSpd <= 10f`（1 秒几乎不动） |
| B | `elapsed >= 3.0f` 且 `maxSpd > 10f` 且位移 `dist2D < 75f`（3 秒在原地打转） |

**脱困动作（“后跳脱困”，每轮最多一次，`_stuckJumpDone` 守卫）**：

1. 取消下蹲，`_stuckJumpCount++`；
2. 按 `jumpCount % 2` 交替取 `sideSign = ±1f`；
3. 朝 `baseYaw + 180° ± 30°` 方向注入速度 **100f**（即向后跳，并左右交替偏 30°）；
4. 把原生 `RepathTimer` 清零（强制重寻路），重置计时起点。

**闲置重寻路（非卡住时的兜底）**：2D 速度 `< 5f` 持续 **5 秒**，且距上次重寻路 `>= 5f` 秒、不在攻击、不在拆包，则清下蹲、重置 `RepathTimer`、调用 `ResetLookAroundForBot`。

### 3.3 空中 / 梯子 / 门的边缘处理（`UpdateBotMovement`）

- **梯子**：`MoveType == MOVETYPE_LADDER` 或 `LadderNormal` 任一分量非 0 即判定在梯子；离开梯子后仍有 **5.0 秒**冷却（`_ladderExitTime`）。
- **空中加速**：空中（非梯子冷却且 `GroundEntity` 无效）时，若不在拆包则 `IsCrouching = true`（跳蹲）；若不在攻击，则沿视线前后方向做空中加速：目标速度 `±215f`（以前后速度分量 `±20f` 为阈值判断方向，否则用 `_lastForwardDir`，默认 `+1f`），加速度 `accel = 12f`，`tickInterval = 0.015625f`，每 tick 只加速不减速。落地（`prevInAir && !inAir`）取消下蹲。
- **门事件**：`OnDoorOpen / OnDoorClose` 后 **1.0 秒**冷却（`_doorEventCooldown[idx] = now + 1.0f`），冷却期内 `UpdateBotMovement` 直接 `return false`，把移动完全交还原生引擎（同时 `OnTick` 会跳过 `RecoverStuckBot`）。
- **地图特例**：`ApplyMapMovementFix` 仅 `de_inferno`，BOT 位于 `(285, 450)` 周围 **50** 单位内（下水道）时强制重置 `RepathTimer`。

### 3.4 身法补丁（BotAI，改原生躲闪分支）

| 补丁 | 机制 |
|---|---|
| `AttackState_DodgeDuringReload` / `SniperCrouchDodge_jb` | 强制置起“换弹时躲闪”与“蹲姿躲闪”标志 |
| `AttackState_RetreatOnSniper_Disable` | 删掉“看到狙击手就撤退”分支（保留被压制/人少分支） |
| `AllSkill_KeepMoving_WhenSeeSniper` | 看到狙击手也继续移动 |
| `Vision_AlwaysWatchApproachPoints` 等 5 个 `Vision_*` 补丁 | 躲闪选点不再要求“看见敌方狙击手”、不再要求 `skill > 0.5`、跳过 2000 单位距离限制、看向检查失败也继续躲闪 |
| `EscapeFromBomb_OnEnter/OnUpdate_NoEquipKnife`、`EscapeFromFlames_OnEnter_NoEquipKnife` | 逃离炸弹/火焰时调 `EquipKnife` 的 call 被 NOP 掉，逃跑时保持手持武器 |
| `Idle_IsSafeAlwaysFalse` | `IdleState::OnUpdate` 的 `IsSafe` 判断改成无条件走 false 路径，不再因“安全”而切刀/掏雷闲站 |
| `HasVisitedEnemySpawn` | `CCSBot::Reset` 里把 `m_hasVisitedEnemySpawn`（偏移 `0x5FD`）强制写 1，BOT 不再把“去过敌方出生点”当首要目标 |

### 3.5 录制回放：人工路线绕开卡点（BotController 的 MotionRecording）

BotController 的另一核心功能是**录制真人移动并在 BOT 身上回放**，是“绕开已知卡点”的人工手段：

- **原生层**（`MotionRecorder.h`）：每 tick 抓 `MovementSnapshot`（Pre/Post 两份：origin/vel/pitch/yaw/roll、`entityFlags`（bit0=`FL_ONGROUND`、bit1=`FL_DUCKING`）、`moveType`、三平面按钮、`duckAmount`（0=站立，1=全蹲）/`duckSpeed`、`ladderNormal` 等），每 tick 最多 **36 个 subtick**（`kMaxSubtickPerTick=36`）；`ReplayTick` 固定 **256 字节**。
- **C# 层**（`MotionRecording.cs` + `RecordingSessions.cs`）：Brotli 压缩 JSON 存为 `<名字>.json.br`（默认名=SteamID），放插件目录 `recordings/`；按 **512 条一批**流式写，先写临时文件再 `File.Move` 原子替换；加载时校验 `Commands.Length == Ticks.Length`；`Tickrate` 常量 **64**，录制 tickrate 不符时警告。
- **回放执行**：逐 tick 把录好的 `CBaseUserCmdPB`（按钮、移动量、视角、鼠标、武器选择、subtick）重新注入 BOT 的 `PlayerRunCommand`，并用锁 `Supersede` 掉 `CCSBot::Update/Upkeep`；命令：`!record [fileName]` / `!stoprecord` / `!replay <slot> [fileName]` / `!stopreplay <slot>`。

> → 对 PixelEngine 的借鉴：
> - **卡住检测用双阈值**：1 秒速度≈0（maxSpd ≤ 10）或 3 秒位移 < 75，就判卡住；脱困动作是“向后跳 100 速度、左右交替偏 30°、强制重寻路”，每轮最多一次——PIX-40 第 9 项方向反转诊断和第 10 项 hold 点都可以直接套用这套“检测—脱困—重寻路”模板。
> - **闲置重寻路是独立兜底**：速度 < 5 持续 5 秒就重算 A*，与卡住脱困分开，不要混成一个条件。
> - **移动只给 -1~1 模拟量**：上层（规则教练/决策）只输出“朝目标方向的前后/左右分量”，底层再换算成速度与朝向，决策与执行解耦——方向反转问题就收敛到“分量符号算错”这一个点上。
> - **脱困不能指望执行层兜底**：BotController 里根本没有卡住检测，这正说明要在决策层自建三件套——① 每 0.5 秒记一次位置，2 秒内位移 < 8 世界单位且正在执行移动指令则判卡住；② 修复按“跳 → 后退 0.5 秒 → 左右横移 → 重算 A* 换路”逐级升级，每级限时、失败才升级；③ 连续 3 次脱困失败则把该目标点加入临时黑名单并回退到上一个路径点。
> - **录制回放当人工路径点**：先由真人/脚本走一遍关键路线录成 tick 流，BOT 回放它来绕开已知卡点，比临时写脱困逻辑更快见效（PixelEngine 的 dev_replay_runner 已有录制/回放骨架，可以复用思路）。

---

## 4. 投掷物（NadeSystem v1.2.3）

> 文件：`CS2-Bot-NadeSystem` 12 个 `.cs` 文件；数据：`addons/counterstrikesharp/data/NadeSystem/grenades/de_dust2_{smoke,flash,he,molotov}.json`，合计 **402 条** lineup（smoke 121、flash 136、he 51、molotov 94）。

### 4.1 一句话总模型

**BOT 不自己瞄准、不自己走位、不计算弹道**——它只是在移动中“踩进”一张预录 lineup 的触发区，插件按条件放行后，直接在录制时记录的出手点以记录的速度把投掷物实体“凭空生成”出来（重放）。最难的“在哪站、往哪瞄、跳不跳、跑不跑”全部前置到人工录制与数据里，运行时 BOT 只做“我在哪个触发圆里 + 落点有没有敌人 + 冷却/配额够不够”三层布尔判断。

### 4.2 JSON 数据格式：每条 lineup 的字段

四个文件都是顶层 JSON 数组，每条记录由 `GrenadeData` 类承载（`NadeSystem.Models.cs:GrenadeData`，加载时 `LoadDb`）：

| 字段 | 类型 | 含义 |
|---|---|---|
| `id` | string（GUID） | 唯一标识。用于冷却（`_cooldowns` 按 `GrenadeId`）、`_mapNadesById` 索引。**注意数据瑕疵**：de_dust2 四文件里 id 大量重复——flash 136 条仅 106 个唯一 id，he 51 条仅 49 个，molotov 94 条仅 78 个，smoke 121 条仅 100 个；`BuildGrenadeIndexes` 用 `TryAdd`，重复 id 只保留第一条 |
| `mapName` | string | 所属地图，如 `"de_dust2"`（加载时以此字段为准过滤当前地图，文件名约定只是约定） |
| `grenadeType` | string | `"flash" \| "smoke" \| "he" \| "molotov"`（加载时统一转小写）。若 `description` 含 `decoy` 则加载时被改写为 `"decoy"` |
| `projectilePosition` | `{x, y, z}` | **录制时投掷物脱手瞬间的生成点**，同时也是触发区的圆心 |
| `projectileVelocity` | `{x, y, z}` | **录制时记录的出手速度矢量**。执行时原样用作新生投掷物的初速度；其 XY 方向被用作“朝向判定”的参考方向 |
| `landingPosition` | `{x, y, z}` | **录制时投掷物的落点**。执行时不用于弹道计算，只用于决策校验（敌人是否在落点附近、烟雾重叠、是否往烟里扔燃烧弹） |
| `description` | string 或 `null` | 标签字段。代码只解析两种前缀：以 `CT` 开头 → `TeamTag = "CT"`；以 `T` 开头 → `TeamTag = "T"`；其余 → `""`。其他文字（如 `"跳投"`、`"Xbox烟"`、`"狗洞烟"`）纯属人工备注，代码不解析 |

另有两个不序列化的计算属性：`ZoneX/ZoneY/ZoneZ`（= `projectilePosition` 的坐标），`ZoneRadius`（smoke 为 `150`，其余为 `100`）。

de_dust2 四文件里 `description` 的实际分布：smoke：`null` 106 条、`"T"` 10 条、`"CT"` 1 条、`"跳投"` 2 条、`"Xbox烟"` 1 条、`"狗洞烟"` 1 条；flash：`null` 135 条、`"CT"` 1 条；he：全部 51 条为 `null`；molotov：`null` 93 条、`"T"` 1 条。即**带队标、受开局时间表约束的 lineup 只有 13 条**，其余 389 条全回合可用。

**数据来源**：这些 JSON 是 `convert_lineups.py` 从 NadeLauncher 的录制文件剥离转换来的，只保留上述 6 项，原始录制里的站位、瞄准、按键方式在转换时被丢弃。录制本身由外部插件 NadeLauncher 完成，不在本仓库内。

### 4.3 一条 lineup 如何被选中与执行

**选中：按 BOT 所在区域选，不按目标区域、不按回合阶段选**（回合阶段只对带队标条目起二次过滤）：

1. 加载时 `BuildGrenadeIndexes` 把每条 lineup 按触发圆（圆心 `projectilePosition.XY`、半径 `ZoneRadius`，decoy 为 200）注册进 256×256 的空间网格 `_grenadeZoneGrid`（`GrenadeZoneGridSize = 256f`，`GetGrenadeZoneGridCell` 用 `Floor(x/256)`，含负坐标）。
2. 每 4 tick，`CheckBotZones` 取 BOT 当前格的候选列表，按**文件加载顺序**逐条检查，第一条全部通过即选中，随即 `break`（每 BOT 每扫描一次只扔一颗）。**没有任何按落点、按距离、按优先级的排序或打分**。
3. 选中条件链（按代码顺序）：在冷却中则跳过 → 区域内 → 概率失败冷却中则跳过 → 烟雾 1 秒防抖 → 烟雾落点 100 内重叠预检 → 对方有活人 → 朝向判定 → 模式分支（max 的精简检查，或 normal/more/less 的 `TryConditionalReplay` 情报/概率检查）。

**没有“走向 lineup”的逻辑**：代码中未发现任何寻路、移动到站位点、或把 BOT 导航到触发区的行为。BOT 是在正常移动中偶然踩进触发区才触发。

**执行 = `TryReplay → SpawnProjectile`，直接生成投掷物实体**，BOT 本人不做任何瞄准、走位、跳跃动作：

- 生成位置与速度：**原样取** `g.ProjectilePosition` 与 `g.ProjectileVelocity`（与 BOT 当时实际位置无关——只要 BOT 在触发圆内，哪怕离记录出手点有 100 多单位，投掷物也会在记录点生成）；
- 朝向角仅由速度矢量算出（`yaw = Atan2(vy, vx)`，`pitch = -Atan2(vz, 水平分量)`），只决定投掷物模型朝向，不参与弹道；
- 按类型走不同原生创建路径：flash 用 `Utilities.CreateEntityByName<CFlashbangProjectile>("flashbang_projectile")` 并设 `InitialPosition/InitialVelocity`、`Elasticity = 0.33f`、两次 `Teleport` + `DispatchSpawn`；smoke 用原生 `CSmokeGrenadeProjectile::Create`，he 用 `CHEGrenadeProjectile::Create`，molotov 用 `CMolotovProjectile::Create`（均为内存签名函数）；decoy 复用 flash 实体并由 `StartDecoyFlashLoop` 每 1 秒杀掉重建、直到速度 < 5 才停（以防其起爆）；
- 物品定义号：smoke `45`、flash `43`、he `44`；molotov 按阵营：CT `48`（燃烧弹）、T `46`；
- 生成后：`Thrower / OriginalThrower / OwnerEntity` 均指向 BOT 的 pawn，`TeamNum` 设为 BOT 队伍；调 `AnnounceGrenadeThrow` 发无线电与音效；记冷却、记数量、把 BOT 加入 `_replayBots`，1 秒后移除（1 秒内该 BOT 不再触发新 lineup）。

**代码中未发现** `jump` / `running` / `standing` 投掷方式字段、瞄准点字段、站位点字段。`description` 里的 `"跳投"` 只是文字备注，不影响执行。

### 4.4 区域检测：触发圆 + 垂直容差 + 朝向判定

- **区域定义**：圆心 = lineup 的 `projectilePosition` 的 XY，半径 `ZoneRadius`（smoke `150`，flash/he/molotov `100`，decoy `200`）。判定为 2D 距离：`dx*dx + dy*dy <= ZoneRadius²`。
- **垂直容差**：`dz = botPos.Z + 64 - projectilePosition.Z`，要求 `|dz| <= 85`（64 为眼睛高度偏移）。即 BOT 所在高度与录制出手点高度差超过 85 即不触发（防上下层误触发）。
- **朝向判定**（`FacesThrowDirection`）：BOT 的视线 yaw 与该条 lineup 记录速度的 XY 方向点积 `dot >= 0`，即夹角 ≤ 90° 才放行（注释称 "Direction Judge 90°"）。适用范围：normal/more/less 模式下对 smoke 与 flash 检查，max 模式下只对 smoke 检查；he/molotov 不做朝向检查。`velLen <= 0` 或取不到 `EyeAngles` 时默认放行。
- **扫描频率**：每 4 tick 一次；冻结期不扫描；每 BOT 每扫描最多一颗。

### 4.5 决策逻辑：四种投掷物的触发条件

通用门槛（任一即跳过）：模式为 `off`；回合已结束；冻结期；非 BOT / 被真人接管 / 已死亡 / 正在执行一次重放；对方队伍已无活人。

**模式**：`bot_nades <off|less|normal|more|max>`，默认 `normal`。

| 类型 | 共同前提 | 专属条件 |
|---|---|---|
| **smoke** | 通过 `PassesTeamAndScheduleCheck` | ① 落点 250 内无已在冷却中的其他烟；② 落点 2200 内必须有敌人；③ 若已下包，落点 1000 内必须有敌人，否则不扔；④ normal/less 且开局 5 秒内，每队只允许 1 颗早期烟；⑤ 概率门：统计 BOT 800 范围内友军/敌军占比，`threshold = nearbyFriend/totalFriends × 0.5 + nearbyEnemy/totalEnemies × 0.5`，`threshold < 1` 时按该概率随机放行 |
| **flash** | 通过 `PassesTeamAndScheduleCheck`；必须存在“可致盲敌人” | ① `EvaluateFlashTargets`：敌人活着、眼睛（脚底 +64）距落点 ≤ 1300、落点在其视野内（水平夹角 `deltaYaw ≤ 0.927 rad ≈ ±53°`，垂直 `deltaPitch ≤ π/4 = ±45°`），且 `FlashHasLoS` 射线检测（`Masks.SolidBrushOnly`，仅世界几何，`Fraction >= 0.99`）通过；② 情报门（§4.6）；③ “盲敌比例”窗口（§4.7） |
| **he / molotov** | 无 `PassesTeamAndScheduleCheck` | ① BOT 自己开火后 1 秒内不扔（`FiredRecently(bot, 1f)`）；② 落点 200（3D 距离）内必须有活着的敌人，否则不扔；③ 情报门（§4.6）；④ molotov 专属：落点与任何冷却中烟雾弹落点距离 < 200 时不扔（“不往烟里扔燃烧弹”） |

**回合阶段与阵营时间表**：只有 `description` 以 `T`/`CT` 开头的 lineup 才受约束：`PassesTeamAndScheduleCheck` 先比对 BOT 阵营与 `TeamTag`，再查 `ThrowSchedule`。`de_dust2_T = 13f`、`de_dust2_CT = 13f`：带队标的 lineup 必须在冻结结束（`_freezeEndTime`）后 **13 秒内**触发，超时即失效。其他地图各不相同（de_mirage 21 秒、de_vertigo 11 秒、de_overpass 20 秒）；表中没有的地图不设限。无队标的 lineup 不受回合阶段限制。

**`max` 模式大幅简化**：不走 `PassesSituationalCheck`，只做精简检查——smoke 除区域/重叠/朝向外无附加条件；flash 只要 `BlindableEnemies.Count > 0`；he/molotov 开火后 1 秒内不扔、落点 **300** 内（比 normal 的 200 更宽松）有敌人才扔；molotov 仍禁往烟里扔。数量上亦无限制。

### 4.6 情报门（关键细节：方向是反的）

`PassesSituationalCheck` 里 HE/molotov/flash 的情报门查的**不是 BOT 是否知道敌人，而是敌人是否已掌握 BOT**：

```csharp
bool anyInfo = nearbyEnemies.Any(e => HasInformationOn(e, bot));
```

`HasInformationOn(enemy, target)` 为真当且仅当以下任一成立：

- **声音**：`target` 最近发出的 `EventPlayerSound` 的半径能覆盖到 `enemy`（声音事件带 `Radius`/`Duration`，存入 `_playerSounds`，过期丢弃）；
- **视野**：`EnemySeesTarget`——优先读目标 `EntitySpottedState.SpottedByMask` 的官方 spotted 位（按 `enemy.Slot` 取位）；读不到时回退几何判定：距离 ≤ 1300、水平 ±53°（`0.927 rad`）、垂直 ±45°、且 `FlashHasLoS` 视线畅通。

若**没有任何**附近/可致盲敌人掌握 BOT 的情报，则按概率放行（`Random.Shared.NextDouble() >= prob` 即拒绝，并记一次概率失败冷却）：

| 类型 | normal / less（无情报） | more（无情报） |
|---|---|---|
| HE | 20% | 50% |
| molotov | 60% | 80% |
| flash | 80% | 100%（即无情报也必扔） |

### 4.7 闪光弹专属：盲敌比例窗口（12 秒）

- 每个 BOT 维护 `_botInFlashZone`（进入某闪光触发区即记入，离开即清除），同一 BOT 在同一区域内只触发一次；
- 每次触发时按“可致盲敌人数 / 敌方总活人数”查表得概率 `ratio`，并把 `(当前时间 + 12s, ratio)` 写入 `_botFlashRatioWindow`；
- 12 秒窗口内再次触发时，若 `ratio < 1` 则按该 `ratio` 再掷一次骰，失败即 `break`。

查表（`GetFlashRatioThreshold`）：全盲或 4/5 → 100%；3/4 → 90%；2/3 → 80%；3/5 → 70%；2/4 或 1/2 → 60%；2/5 → 50%；1/3 → 30%；1/4 → 20%；1/5 → 10%；其余（包括 0 可致盲）→ 0%（永不扔）。

### 4.8 数量限制：off / less / normal / more / max

计数结构：`RoundCounter { Flash, Smoke, HE, Molotov }`。分两套计数器：`_roundCountByTeam`（key 为队伍号 2=T / 3=CT），`_roundCountByBot`（key 为 BOT 编号，仅 less 模式用）。每回合开始全部清空。

| 档位 | 计数口径 | 具体上限（以 5 BOT 的一队为例） |
|---|---|---|
| **off** | — | 一颗不扔 |
| **less** | **每 BOT 每回合** | smoke ≤ **1**；molotov ≤ **1**；HE ≤ **1**；flash ≤ `ammo_grenade_limit_flashbang`（默认 **2**）；四种合计 ≤ **4** |
| **normal** | **每队每回合** | smoke ≤ `teamSize`（**5**）；HE ≤ `teamSize`（**5**）；molotov ≤ `teamSize`（**5**）；flash ≤ `ammo_grenade_limit_flashbang × teamSize`（默认 **10**）；另有总闸：flash + HE + molotov 合计 ≤ `3 × teamSize`（**15**） |
| **more** | — | **无数量上限**（与 normal 仅有的两个区别就是回合上限与早期烟雾上限），但仍走 normal 的情报/概率决策（概率更宽松） |
| **max** | — | **无数量上限**，且决策也简化 |

另有两条与数量平行的**经济闸**（`Lifecycle.cs:GetRoundSpendCap, HasLockedNadeMoney, SpendLockedNadeMoney`）：

- 单价：T 阵营 flash `200` / smoke `300` / HE `300` / molotov `400`；CT 阵营 molotov/燃烧弹 `500`，其余同 T。
- 每 BOT 每回合花销上限：手枪局（`TotalRoundsPlayed == 0` 或 `== mp_maxrounds/2`）为 **800**；非手枪局且 BOT 账户 < **2800**（赛前记入 `_poorBots`）为 **500**；其余为一套全价：T `200+300+300+400 = 1200`，CT `200+300+300+500 = 1300`。
- 执行时先校验“冻结结束时快照的钱”（`_roundNadeMoneyPerBot`）扣掉已锁定的花销后仍够付本颗价格，不够则不扔；够付且未超花销上限才从 `money.Account` 真扣钱。

### 4.9 冷却与重复：三层冷却 + 两层防抖

全部以 `Server.CurrentTime` 比较过期时间（`NadeSystem.cs:CooldownSec`）：

| 机制 | 键 | 时长 | 说明 |
|---|---|---|---|
| 按 lineup 的重放冷却 `_cooldowns` | lineup `id` | smoke **19s**、flash **4s**、HE **5s**、molotov **10s**、decoy **600s**（≈每回合一次） | 成功后 `RegisterCooldown`；过期项由每 256 tick 的 `PruneCooldowns` 清理。同一 `id` 在不同类型文件里重复出现时共享冷却 |
| 概率失败冷却 `_probFailCooldown` | lineup `id` | **3s** | 情报门掷骰失败时记；3 秒内直接跳过该条，不再反复掷骰。仅 he/molotov/flash |
| 烟雾单 BOT 防抖 `_smokeCooldownBots` | BOT 编号 | **1s** | smoke 在 `PassesSituationalCheck` 失败时把 BOT 加入集合，1 秒后移除；期间该 BOT 的所有烟雾候选都被跳过 |
| 重放中锁定 `_replayBots` | BOT 编号 | **1s** | 成功后加入，1 秒后移除；期间跳过该 BOT（防连续触发多颗） |
| 闪光比例窗口 `_botFlashRatioWindow` | BOT 编号 | **12s** | 见 §4.7 |
| 闪光区域去重 `_botInFlashZone` | BOT 编号 → lineup id 集合 | 直到离开该区域 | 同一 BOT 在同一闪光触发区内只触发一次 |

另有两条按队伍/回合的冷却在特殊逻辑里：报复性 HE/molotov 每队 **7 秒**，燃烧弹逃生烟每队 **20 秒**。每回合开始清空全部状态。

### 4.10 队友保护：很弱，且基本是事后补救

- **闪光弹**：每次成功重放 flash 后，把**同一队伍所有 BOT**的 `_botFlashImmunityUntil` 设为 `当前时间 + 2f`；`OnPlayerBlind` 里若受害 BOT 在免疫期内，则把 `BlindDuration / BlindStartTime / BlindUntilTime / FlashDuration / FlashMaxAlpha` 全部清零，即直接取消本次致盲。拆包时的即时闪光同理，只给拆包者本人 2 秒免疫。**代码中未发现**投掷前检查队友是否在闪光落点视野内、是否面向闪光、或据此取消投掷；`EvaluateFlashTargets` 只统计敌方可致盲人数，队友不在计算内；也没有“投掷前警告队友转身”的逻辑——`AnnounceGrenadeThrow`（无线电 `"Flashbang in the hole"` + 语音）是在投掷物已经生成后才发的。
- **HE / 燃烧弹**：`PassesSituationalCheck` 只查“落点 200 内有无敌人”，**代码中未发现**任何“落点附近有无队友则不扔”的判断；max 模式的 300 检查同样只查敌人。燃烧弹唯一的“友军相关”约束是“不往烟里扔”（落点与冷却中烟雾落点 < 200 即禁），那是为了不浪费火，不是保护队友。
- **间接保护**：开火后 1 秒禁扔 HE/molotov，客观上减少了交火混战中乱扔爆炸物的概率，但注释意图是战斗节奏，不是队友保护。

### 4.11 特殊投掷物（事件驱动，不走通用决策）

文件 `NadeSystemPlugin.SpecialGrenades.cs` 只有四种情景逻辑，**代码中未发现**反 rush 闪、retake 闪、燃烧弹封路/区域拒止这类具名战术：

| 情景 | 触发 | 机制 |
|---|---|---|
| **拆包烟 + 拆包闪**（`OnBombBeginDefuse`） | BOT 开始拆包；每回合各限一次 | 拆包者有拆包钳或 `Random < 0.33` 时脚边（`+5` 高度）零速度生成一颗烟；`Random < 0.20` 时脚边以速度 `(0, 0, -800)` 生成闪光弹，并给拆包者本人 2 秒闪光免疫 |
| **下包烟**（`OnBombBeginPlant`） | BOT 开始下包；每回合限一次 | `Random < 0.33` 时下包者脚边零速度生成一颗烟 |
| **燃烧弹逃生烟**（`HandleMolotovEscape`，由 `OnPlayerHurt` 驱动） | BOT 受到武器名含 `inferno / molotov / incgrenade` 的持续伤害 | 首次受伤只记录开始时间；若伤害持续 **≥ 0.3 秒**，在受害者脚边立即生成一颗烟雾弹（灭火/掩护逃生），并把该队逃生烟冷却设为 **20 秒** |
| **报复性 HE / 燃烧弹**（`HandleRetaliationHE`，由 `OnPlayerHurt` 驱动） | BOT 被**敌方真人玩家**用 HE 或燃烧弹打伤；回合结束时不触发；受害者开火后 1 秒内不触发 | 从全部地图数据中筛出落点距攻击者位置 ≤ 200、且不在冷却中的 he/molotov lineup；排序为先满足朝向判定者优先，再按出手点距受害者距离升序；每队 **7 秒**冷却；每队每次受伤事件最多扔 `aliveTeamSize` 颗（受害者 800 范围内活着的队友数，最少 1 颗）；同样要过经济检查；不经过情报/概率门 |

上述拆包/下包/逃生烟闪都走 `TrySpawnInstantGrenade`：不查 lineup、不查区域、不查队伍回合限额，但查模式非 off、未被真人接管、对方有活人、账户够付单价、冻结快照够付、花销上限内才真扣钱。

decoy 的特殊地位：`description` 含 `decoy` 的 lineup 会被改写类型；在 `CheckBotZones` 里 decoy **绕过全部决策检查**（只要在 200 半径 / `|dz| ≤ 85` 内且不在 600 秒冷却中即扔），不计数、不扣钱、不锁 BOT。README 说明其用途是“先扔一颗诱饵弹打碎窗户，再触发原 lineup”。

> → 对 PixelEngine 的借鉴：
> - **预录坐标 + 按区域查表是核心可抄思路**：BOT 不需要实时解算抛物线瞄准，只需策划/实测录好“出手点 + 出手速度 + 落点”三元组，运行时 BOT 走进以出手点为圆心的触发圆即查表重放，把投掷物 AI 从“几何求解”降级为“数据驱动的条件触发”，对 2D 俯视角尤其友好（只需把 3D 的 XYZ 压成 XY + 落点，朝向判定压成 2D 点积）。
> - **触发区半径按类型区分**（烟 150、其他 100）可直接抄为“烟雾触发容差大于伤害弹”，因为烟雾落点精度要求低、容错应更大。
> - **落点反向校验比出手校验更重要**：HE/燃烧弹只看“落点 200 内有没有敌人”而不看 BOT 看不看得见敌人，可照抄为“落点格 3×3 内有敌人才扔”，避免 BOT 对着空地浪费投掷物。
> - **情报门要反过来想**：它查的是“敌人是否已发现我”而非“我是否发现敌人”，PixelEngine 的视野锥/声音系统可直接复用——被敌人看到或听到时才值得扔闪/雷，否则按低概率掷骰，天然带出“偷袭时不乱扔”的行为。
> - **闪光弹用“可致盲比例”查表定概率**（全盲 100%、1/5 仅 10%、0 则不扔）比固定概率更像人，可用“落点视野锥内敌人数 / 敌方活人数”做同一张表。
> - **烟雾要防“开局 5 秒全队一起扔光”**：normal/less 的“每队开局 5 秒内只 1 颗早期烟”可直接抄为规则教练的开局烟雾配额，避免 5 个 BOT 在出生点同时交烟。
> - **数量上限要分“每队每回合”与“每人每回合”两档**（normal 按队：烟/雷/火各 ≤ 队伍人数、闪 ≤ 2×人数、闪+雷+火 ≤ 3×人数；less 按人：烟/雷/火各 ≤ 1、合计 ≤ 4），PIX-40 第 7 项燃烧弹分配待定项可直接套用“每队每回合燃烧弹 ≤ 队伍人数、每人 ≤ 1”的配额写法。
> - **冷却要分三层**（按 lineup 的 19/4/5/10 秒重放冷却、概率失败后 3 秒禁重试、每 BOT 1 秒重放锁），可照抄为“同一 lineup 冷却 + 掷骰失败短冷却 + 扔完 1 秒硬直”，防 BOT 在触发区边缘反复横跳刷道具。
> - **队友保护别只做“事前检查”，要做“事后免疫”**：它投掷后给全队 2 秒致盲免疫并在 `OnPlayerBlind` 里直接清零致盲，可照抄为“己方闪光弹命中队友时若在投掷后 2 秒窗口内则伤害/致盲归零”，比纯事前距离检查更鲁棒。
> - **特殊投掷物不要混进通用决策，要走事件驱动**：拆包烟/闪、下包烟、着火逃生烟、被炸报复雷全部由 `OnBombBeginDefuse / OnBombBeginPlant / OnPlayerHurt` 事件触发且每回合/每队限次，PIX-40 的“燃烧弹封路/反 rush”待定项可照此拆成“下包开始 33% 概率脚边烟、着火持续 0.3 秒脚边烟、被燃烧弹打伤后 7 秒队冷却内向攻击者落点扔一颗报复雷”三条独立事件规则。
> - **朝向判定只要一个点积**（BOT 朝向与记录速度方向夹角 ≤ 90° 即 `dot >= 0`），可照抄为“BOT 朝向与记录出手方向夹角 ≤ 90° 才允许触发”，一 cheap 修复方向反转类 bug（朝反了就不扔，而不是扔反方向）。
> - **必须给每条 lineup 补一个“目标区域/意图”标签**：它只有出手点圆心，没有“这颗烟是封哪”，教练无法按战术意图选弹，只能按 BOT 脚下位置被动触发——PixelEngine 录 lineup 时要多记“意图（封 A 大/断中路/烧包点）+ 适用回合阶段”。

---

## 5. 策略与决策（Smarter-Bot / BotState v1.10.6）

> 文件：`CS2-Smarter-Bot` 17 个文件、3,152 行，`partial class BotState : BasePlugin`，`ModuleName="Smarter-Bot"`。

### 5.1 先说结论：它不是“战术大脑”

**这个子模块不是一个战术大脑，而是一层贴在 CS2 原生 `CCSBot` AI 之上的补丁/微调层**——回合计划、寻路、选点、选目标、开火决策全部仍由原生 BOT 完成，本插件只改原生字段/计时器、Hook 原生函数、并通过可选的外部 `BotControllerApi` 注入按键/切枪。

**代码中未发现**：回合战术/计划选择与分配、eco/买枪、包点选择与防守分工、回防人数与时机、拆包掩护、跟随/集火/交叉火力/队友位置感知、目标选择、撤退/推进决策、压枪/后坐力控制、架枪/hold 点、烟雾弹与闪光弹的投掷决策、转身躲闪。

### 5.2 回合级决策：没有选计划，只有“清状态 + 解锁 + 复位”

回合开始时（`BotState.Lifecycle.cs:OnRoundStart`）只做三件事：`ClearFovObservers()`、`ReleaseKnifeLocks()`、`StopDefuseReveal()`、`ClearReveals()`、`_eliminationHandled=false`、`_isFreezeTime=true`，再依次调用 `ResetMovementRoundState()` / `ResetCombatRoundState()` / `ResetWeaponsRoundState()` / `ResetBombRoundState()` / `ResetFlashbangRoundState()`。

`OnPlayerSpawn`：下一帧执行 `ApplyBotState(player)`；`OnRoundFreezeEnd`：`_isFreezeTime=false`，对全部 BOT 再执行一次 `ApplyBotState`。而 `ApplyBotState`（`BotState.Behavior.cs`）只做两件事：`bot.SafeTime = 0f`（去掉原生开局安全期），`bot.HasVisitedEnemySpawn = true`。

唯一带“Rush”字样的文件与战术 Rush 无关：`BotState.RushAntenna.cs` 是**专属地图 `rush_001` 的天线归属广播器**——`PublishRushAntennaOwner()` 每 `RushAntennaPublishInterval = 0.1f` 秒执行一次，用 `TryReadRushAntenna()` 读 `radar_element` 实体 `ant.base.radar` 的 `m_nElementColor`（1=中立/0 队、3=CT、4=T），把结果发布成一个 `info_target` 实体，其 `TeamNum` 即归属方（注释明说“Behavior trees cannot run console commands, so the owner is published as an info_target”）；同时 `LockRushRoundTime()` 把 `mp_roundtime` 强制锁为 `RushRoundTime = 0.75f`。非 `rush_001` 地图时全部直接返回。

### 5.3 每 tick 强制改写原生 BOT 的“消极计时器”（本模块“让 BOT 更积极”的全部手段）

`UpdateBotBehavior`（`BotState.Behavior.cs`）每 tick 对每个 BOT 无条件写死以下原生值：

| 字段/计时器 | 写死的值 | 含义 |
|---|---|---|
| `IsSleeping` / `AllowActive` / `IsRapidFiring` | `false` / `true` / `true` | 永不睡觉、永远可行动、永远可速射 |
| `PeripheralTimestamp` / `FireWeaponTimestamp` | `0.0f` | 取消周边视觉/开火延迟 |
| `AlertTimer` | `Duration=600.0f`，`Timestamp=now+600`，`Timescale=1.0f` | 警觉 600 秒 |
| `IgnoreEnemiesTimer` / `PanicTimer` / `SurpriseTimer` | `Duration=0`，`Timestamp=0` | 永不忽略敌人、永不恐慌、永不被吓到 |
| `IsEnemySniperVisible` / `SawEnemySniperTimer` | `true` / `Duration=600`，`Timestamp=now+600` | 永远认为敌方狙击手可见（用于触发躲避） |
| `IsWaitingBehindFriend` / `PoliteTimer` | `false` / `Duration=0`，`Timestamp=0` | 不等队友、不礼让 |

`ResetLookAroundForBot` 是辅助复位：`InhibitLookAroundTimestamp=0`、`CheckedHidingSpotCount=0`、`LookAroundStateTimestamp=0`，在开始拆包、狙击 peek 后撤、假拆搜敌、闲置重寻路时被调用。

### 5.4 团队协作：没有跟随/集火，只有 4 处全局广播 + 1 处反向协作

**代码中未发现跟随、集火、交叉火力、包抄、队友位置感知等显式协作逻辑。** 没有“队友在哪、敌人在哪”的共享黑板，没有给某个 BOT 指定跟随对象或集火目标的代码。仅有的团队级行为：

1. **下包后全员加速**：`OnBombPlanted` 遍历全部未被接管的 BOT，把每个人的 `HurryTimer.Duration=40.0f`、`Timestamp=now+40`、`Timescale=1.0f`，并设 `IsRunning=true`。不分攻守方、不分包点、不指定谁去哪。
2. **伤害信息共享（透烟）**：`OnPlayerHurt`——只要一个 BOT 被打伤，攻击者 slot 就被 `RevealThroughSmoke(attacker.Slot, HurtRevealSeconds=0.8f)` 透过烟雾揭示给**全体** BOT（通过向外部 BotVision 插件发 `bv_reveal add {slot}` 命令）。窗口可延长、不叠加。
3. **拆包者位置共享（透烟）**：`OnBombBeginDefuse` 记录 `_defuserSlot` 并启动 `StartDefuseRevealCycle()`，周期性把拆包者揭示给全体 BOT（见 §5.5）。
4. **Rush 地图天线归属广播**：`PublishRushAntennaOwner` 把天线归属写进一个 `info_target` 实体的 `TeamNum`，供行为树读取——本模块唯一的“共享态势”发布机制，且只在 `rush_001` 生效。
5. **反向协作——取消原生礼让**：`UpdateBotBehavior` 把 `IsWaitingBehindFriend=false`、`PoliteTimer` 清零，即**主动关掉原生“在队友身后等待/礼让”的行为**，让 BOT 不再互相等。

### 5.5 下包 / 拆包 / 回防（`BotState.Bomb.cs`，360 行）

**下包点选择、包点防守分工、回防路线/时机判断全部由原生 BOT 完成，本模块没有。** 本文件只做三件事：下包后催促、假拆包、拆包者透视。

**下包后催促**（唯一的“回防”逻辑）：`OnBombPlanted` 全员 `HurryTimer=40 秒` + `IsRunning=true`。没有“几人回防、谁回防、走哪条路、是否等队友”的判断。

**假拆包**（本文件核心，约 2/3 篇幅）：`OnBombBeginDefuse` 在 BOT 开始拆包且场上还有活着的敌人时掷骰子：

- 基础概率：有拆包钳（`itemSvc.HasDefuser`）时 `baseFakeChance=0.20`，无钳时 `0.66`；
- 衰减：`fakeChance = baseFakeChance * Math.Pow(0.66, fakeDefuseCount)`，即每假拆一次，本回合内概率 ×0.66；
- 冷却：`_fakeDefuseCooldown[slot] = now + holdSeconds + searchSeconds`，冷却期内不再掷。

掷中后 `ScheduleFakeDefuse` 随机两个时长：**先真拆 `holdSeconds`（`FakeDefuseHoldMinSeconds=0.1f` ~ `FakeDefuseHoldMaxSeconds=0.8f` 秒，目的是让拆包音响一下引敌人出来）**，然后 `FinishFakeDefuse` 松开 Use 键、进入 **`searchSeconds`（`FakeDefuseSearchMinSeconds=2.0f` ~ `FakeDefuseSearchMaxSeconds=4.0f` 秒）的搜敌阶段**：

- 用 `BotControllerBridge.StartUsercmdSuppression(_botController, slot, UseButtonMask)` 持续压制 `+use`，防止原生状态机立刻重新进入拆包；
- `_fakeDefuseGuardUntil[bot.Handle] = now + searchSeconds`，并由 `OnDefuseBombPre` Hook 在守卫期内拦截原生 `CCSBot::DefuseBomb` 的再次进入（返回 `HookResult.Stop`）；
- `bot.StateTimestamp = now - 2.0f` + `ResetLookAroundForBot(player)`，让 BOT 恢复正常索敌；
- 把该 BOT 加入 `_fakeDefuseSearchingBots`，调用 `ApplyFovPatches()` 给**全进程**临时上 360° FOV 补丁（见 §8.3）；`searchSeconds` 后 `EndFakeDefuseSearch` 取消压制，最后一个搜敌 BOT 结束时 `RestoreAllFovPatches()` 还原；
- `_fakeDefuseCounts[bot.Handle]++`，并把 slot 记入 `_pendingDefuseRestore`。

**敌方死光后的补拆**：`RestoreDefuseAfterElimination`（由 `OnPlayerDeath` 触发）——确认受害方无人生还后，对 `_pendingDefuseRestore` 里的每个 BOT 调用 `ForceDefuseBombState(slot)`，下一帧直接调用原生 `_defuseBombFunction.Invoke(bot.Handle)` 把原生状态机推回 `DefuseBomb`（调用前先 `CancelFakeDefuseSuppression` 并清除 `_fakeDefuseGuardUntil`，否则自己的守卫会拦住这次进入）。

**Hook 本身**：`InstallDefuseBombHook` 用特征码定位原生 `CCSBot::DefuseBomb`（Windows 特征 `48 8D 91 08 04 00 00 E9 ? ? ? ?`，Linux 特征 `48 8D B7 00 04 00 00 E9 ? ? ? ?`），以 `HookMode.Pre` 挂 `OnDefuseBombPre`；失败则记日志且假拆功能禁用。

**拆包者透视**（在 `BotState.SmokeReveal.cs`）：`OnBombBeginDefuse` 同时启动 `StartDefuseRevealCycle()`：先等 `DefuseHiddenSeconds=3.5f` 秒，然后每 5 秒一个周期揭示拆包者 `DefuseRevealSeconds=1.5f` 秒；`OnBombAbortDefuse / OnBombDefused / OnBombExploded` 均调用 `StopDefuseReveal()` 结束。

### 5.6 战斗行为（`BotState.Combat.cs`）

**没有目标选择（打谁）、没有撤退/推进决策、没有压枪/控枪逻辑。** 开火与否、瞄准谁由原生 BOT（`bot.IsAttacking` / `bot.IsAimingAtEnemy`）决定，本模块只在开火事件前后做三件“体感”微调：急停、狙击 peek 后撤、随机下蹲。

**急停**（`OnWeaponFire`，开火瞬间）：若不在空中且不在梯子附近、武器不是刀/电击枪，则按武器类型直接改速度——手枪与部分冲锋枪速度 >70 时等比缩放到 70；步枪/狙击/机枪速度直接清零（见 §2.6）。

**狙击 peek 后撤**（`UpdateBotCombat`）：若本 tick 正在攻击且本轮攻击中开过火（`_hasFiredThisAttack`），武器是 `weapon_awp` 或 `weapon_ssg08`，则沿与上次横移方向（`_lastLateralDir`）相反的方向注入速度 `250f`（由视线 yaw 算出横向单位向量 `rx=-sin(yaw)`、`ry=cos(yaw)`，乘 `-lastDir * 250f` 叠加到 `AbsVelocity`），然后 `ResetLookAroundForBot(player)`。`_lastLateralDir` 在**非攻击**时记录：横向速度分量 `|latSpd|>10f` 时记 `+1f / -1f`。

**瞄准与下蹲**：攻击中时 `bot.EyeAnglesUnderPathFinderControl=false`、`InhibitLookAroundTimestamp=0`（不让寻路接管视角、不抑制环视）；若 `IsAimingAtEnemy && !curIsAttacking`，则强制 `bot.IsAttacking=true`；攻击结束的 tick 取消下蹲。随机战斗下蹲概率表见 §2.6。

### 5.7 武器切换管理（`BotState.Weapons.cs`）

**没有买枪、没有按局势/距离/经济选枪、没有武器偏好表。** 本文件只做三件“切枪时机”管理，全部依赖可选的外部 `BotControllerApi`（取不到时记日志并跳过）。

**换弹打断**（`InterruptReload`，每 tick 调用）：若 `bot.IsEnemyVisible` 且正在换弹（`IsReloading` 读 `m_bInReload`），且距上次打断超过 `ReloadInterruptCooldown=0.75f` 秒，则在全武器栏里选**有弹的主武器优先**（`GearSlot==GEAR_SLOT_RIFLE && Clip1>0` 立即返回，否则记下第一个 `GEAR_SLOT_PISTOL && Clip1>0` 作备选）；先切到刀（`KnifeDefinitionIndex=9001`，利用切刀取消换弹），下一帧 `SwitchBackAfterReloadInterrupt` 再切回选中的枪。

**拿回枪**（`ReequipGunForActiveBots`，1 秒定时器）：若双方仍有活人、BOT 没在拆包、当前正拿着刀，则 `GetReequipWeapon` 选一把有弹的枪切回：主武器优先（`WeaponHasAmmo`：`Clip1>0 || Clip2>0 || ReserveAmmo[0]>0`），否则手枪；两把都没弹则不动。注释明说目的就是“阻止 BOT 在还有敌人时拿着刀闲逛”。

**团灭后的刀 + 检视**：`OnPlayerDeath` 在非死斗（排除 `game_type==1 && game_mode==2`）时检查：若受害方无人生还，则胜方全部存活 BOT 切刀并锁定刀槽（`LockKnife` → `LockTarget.Slot3`），随后 `QueueInspectInjection` 下一帧注入一次检视（`InspectButtonMask`）；锁记录在 `_knifeLockedBotSlots`，回合开始 `ReleaseKnifeLocks()` 解锁。`MaybeInspectOnKill`：击杀者为 BOT 时 **10%** 概率注入一次检视；若本次击杀刚触发团灭切刀则跳过。

### 5.8 闪光弹应对（`BotState.Flashbang.cs`，555 行，本模块最复杂的文件）

**核心思想不是“躲闪”，而是“提前掷骰子决定这颗闪对该 BOT 是否生效”**——代码中未发现转身、背身、移动规避等躲闪行为。

`ProcessFlashbangAvoidance()`（每 tick 第一步执行）：

- 追踪全部 `flashbang_projectile` 实体，首次见到记 `_flashThrownAt[entIndex]=now`，引信 `FlashFuseSeconds=1.5f`，`detonateAt = thrownAt + 1.5`；实体消失后决策保留 2 秒供 `OnPlayerBlind` 匹配，过期（`now - DetonateAt > 2f`）清理。
- 对每个活着的未接管 BOT、每颗未爆炸的闪，**只在 BOT 第一次同时满足两个条件时掷一次骰子**（`_flashRolledByBot` 记已掷过的闪；已掷过的只刷新 `LastSeen`）：
  1. **在 FOV 内**：`IsInFov(pawn, fpos, FlashFovHorizDeg=110f, FlashFovVertDeg=90f)`，水平/垂直各取半角判定（yaw/pitch 差归一化到 ±180°）；
  2. **视线通畅**：`BotCanSee` 从眼位向闪做 `Trace`（`Masks.SolidBrushOnly`），`Fraction >= 0.999f` 才算看见。
- 掷骰概率只取决于**看到闪时距爆炸的剩余毫秒数**（越早看到越可能躲开）：`msLeft<=150` → 0.05；`<=250` → 0.20；`<=400` → 0.50；`<=600` → 0.90；否则 **0.95**。结果存入 `_flashDecisions[(bot, flash)]`。

生效/失效的两道关：

- `OnBotBlindPre`：Hook 原生 `CCSBot::Blind`（Windows/Linux 各一串特征码），若匹配到的决策 `Avoided==true` 且不在已致盲窗口内，返回 `HookResult.Stop` 阻止原生致盲 AI 处理；
- `OnPlayerBlind`：用 `TryMatchFlashDecision` 按 `|DetonateAt - now|` 最近（容差 `FlashMatchSlackSeconds=0.25f`）匹配决策；若 `Avoided` 且未处于已致盲期，则 `BlindDuration=0` 并清零 `BlindStartTime / BlindUntilTime / FlashDuration / FlashMaxAlpha`；否则把 `_flashBlindUntil[bot]=now+origBlind`，此后 `InCommittedBlind` 为真时后续闪光不再掷骰、也不清除致盲（“一次没躲掉就吃满”）。

调试：`css_botstate_flashdebug` 命令开关 `_debugFlash`，向服务器 stdout 与全体人类玩家控制台广播每颗闪的可见时长、概率与掷骰结果。

> → 对 PixelEngine 的借鉴：
> - **每 tick 强制改写原生 BOT 的“消极计时器”**：把睡觉/忽略敌人/恐慌/惊吓计时器清零、警觉拉满 600 秒，是零成本让 BOT 全程积极的最廉价手段，可直接对应 PixelEngine 里每 tick 复位 BOT 的 `sleep/ignore/panic` 标志。
> - **换弹打断**：敌人可见且正在换弹时先切刀取消换弹、下一帧切回有弹主武器（步枪优先、手枪备选、0.75 秒冷却），可直接抄成 PixelEngine 的“见敌打断换弹”规则。
> - **狙击开火后反向横移 250 撤回掩体**：AWP/SSG08 开火后沿反横移方向给一个速度脉冲并复位环视，可抄成 PixelEngine 狙击 BOT 的“打一枪缩回来”行为。
> - **假拆包**：有钳假拆率 0.20、无钳 0.66、每次假拆后概率×0.66，先真拆 0.1–0.8 秒放出拆包音再松手搜敌 2–4 秒，可直接抄成 PixelEngine 拆包 BOT 的“假拆骗人”战术卡（PIX-40 拆包相关行为的直接参考）。
> - **下包后全员 40 秒 Hurry**：下包事件一到就给全体 BOT 上 40 秒加速/奔跑，是最简单的“回防/守包提速”全局规则，可抄成 PixelEngine 下包后的全队 `hurryUntil=now+40`。
> - **受击者透烟 0.8 秒 + 拆包者每 5 秒透 1.5 秒**：把“谁打伤我、谁在拆包”做成带过期时间的全队共享揭示，是规则教练“信息共享”最轻量的实现（一次伤害事件即可产生一次全队情报）。
> - **闪光弹“看见越早越可能躲开”概率表**：剩余 150/250/400/600ms 对应躲开率 0.05/0.20/0.50/0.90/0.95，只在 FOV（110°/90°）+视线通畅时掷一次骰子，可直接抄成 PixelEngine 被闪判定的“反应时间掷骰”。
> - **团灭后胜方切刀检视、平时拿刀闲逛 1 秒纠正**：用“有无活着的敌人”做切枪状态机的兜底条件，是 PixelEngine“回合结束 BOT 收枪庆祝、开局/接敌必须持枪”的一句话规则。
> - **“战术大脑”要自己写，别指望插件层有**：BotState 证明了“微调层”只能做到这个程度——真正的回合计划、分路、包点分配、集火、回防人数判断必须由 PixelEngine 的规则教练自己实现（PIX-37 的 37 项接线正是这个位置）。

---

## 6. 经济（BotBuy v1.0.16）

> 文件：`CS2-Bot-Buy/BotBuy.cs`（1093 行）。先说总前提：**BotBuy 不是从零做购买决策的经济 AI，而是“补丁”**——它在 CS2 原生 BOT（`bot_loadout` / `bot_eco_limit` 驱动）已经买完的基础上，用“退款+重买”（`Swap()` = `Refund()` + `Buy()`）做换枪、补装备和队内转移；`OnRoundStart` 开头若 `bot_loadout` 非空则直接返回，全部逻辑跳过。

### 6.1 购买决策：没有 full buy / force buy / eco / save 四档判定，只有三条钱线 + 回合边界

代码里**不存在** `full buy / force buy / eco / save` 的显式分档枚举，也没有“按经济分档选枪”的决策表。实际起作用的是三个写死的金额阈值和两个回合边界函数：

| 阈值 | 数值 | 作用 |
|---|---|---|
| 穷人线 | `Account < 2800` | 回合开始时划入 `_poorPlayersByTeam`（穷人名单，含真人玩家）；决定谁能收队友掉的枪、谁不买拆包钳 |
| 富人线 | `Account >= 2900`（掉枪）/ `>= 5200`（换重武器） | 富 BOT（仅 BOT）给穷队友掉枪；≥5200 才有概率换 SCAR-20 / G3SG1 / M249 |
| Force buy 区间 | `1000 < Account < 2800` 且**全队 BOT 都在此区间** | 全队同时 force buy：0.4s 后全队共用**一次** `roll`，`roll < 0.10` 换手枪（CT USP/P2000→Five-Seven，T Glock→Tec-9），`0.10 ≤ roll < 0.20` 买冲锋枪（CT MP9，T MAC-10），其余 80% 什么都不做。注意是全队同一次随机数，不是每人独立掷 |

回合边界（只看已打回合数，不看比分）：

- `IsFirstRoundOfHalf()`：`TotalRoundsPlayed == 0 || == half || == maxRounds || 加时每半段起点`，其中 `mp_maxrounds` 默认 24、`mp_overtime_maxrounds` 默认 6，`half = maxRounds / 2`。
- `IsSecondToLastRoundOfHalf()`：`played == half - 2 || played == maxRounds - 2`。
- `OnRoundFreezeEnd`：若是半场倒数第二回合，把 `bot_eco_limit` 设为 **0**，否则设回 **2800**，注释写明意图是“Don't save money in the last round of each half”（半场最后一回合不存钱）。`bot_buy.cfg` 内容就是 `bot_loadout ""`，`my_bot_normal_config.cfg` 默认 `bot_eco_limit 2800`。

其余购买全部挂在 `OnRoundStart` 里按固定延迟执行的 timer 上（0.4s 手枪局/force buy/换枪、0.5s SCAR 退款、0.6s 优势换枪、1.0s 护甲修正、2.0s 掉枪、2.5s 护甲赠送、3.0s 拆包钳）。**没有“攒钱/eco”逻辑**：除 `bot_eco_limit` 这一行外，代码从不主动让 BOT 少花钱；所谓 eco 只是“钱不够 → `Buy()` 里 `money < price` 返回 false → 买不成”的被动结果。

### 6.2 武器偏好：没有按 BOT 分配的偏好表，只有全队统一的概率换枪

代码里**没有**“某 BOT 偏好步枪/狙击/冲锋枪”的个人偏好字段，所有换枪都是对全队 BOT 掷同一个分布。已确认的换枪规则（均在 `OnRoundStart` 的 timer 里，`Swap()` = 先 `Refund()` 原枪再 `Buy()` 新枪，买不起则买回原枪）：

- **手枪局（仅半场第一回合，按开局金额分流）**：`money == 800`（竞技手枪局）与 `money == 1000`（休闲手枪局）两套概率表。800 时 CT：50% 买 kevlar、15% 双持、10% P250、8% 沙鹰、8% CZ75、7% Five-Seven、2% R8；T：50% kevlar、15% 双持、12% P250、8% 沙鹰、2% R8、13% Tec-9。1000 时 CT：20% 双持、30% 沙鹰、15% CZ75、30% Five-Seven、5% R8；T：20% 双持、10% P250、25% 沙鹰、5% R8、40% Tec-9。
- **加时第一回合（`money == 10000`）**：先买 `item_assaultsuit`；CT：35% M4A1、35% M4A1-S、20% AWP、10% SCAR-20；T：70% AK-47、20% AWP、10% G3SG1。这是全文件**唯一主动 `Buy("weapon_awp")` 的地方**。
- **HKP2000 → USP**：80% 概率。
- **AUG 换 M4**：6% 保留 AUG，47% 换 M4A1，47% 换 M4A1-S。
- **P90 换冲锋枪**：30% Bizon、10% MP7、10% MP5SD、10% UMP-45，40% 保留 P90。
- **XM1014 换枪**：50% 换 Negev；CT 另有 10% 换 MAG-7，T 另有 15% 换 Sawed-Off。
- **SSG08 换枪**：5% 换沙鹰（先退掉 USP/P2000 或 Glock 再换）；5%–45% 换 MAC-10（T）/ MP9（CT）；低重力（`sv_gravity == 230f`，即跳狙飞人模式）时整段跳过。
- **SCAR-20 / G3SG1 持有保护**：回合开始主武器是 SCAR-20 或 G3SG1 的 BOT，0.5s 后若主武器已不是该枪，则把当前主武器退掉（字面逻辑如此，意图应为保住重狙）。
- **优势局换重武器（Big Advantage）**：非半场第一回合且 `Account >= 5200` 时，10% 换 SCAR-20（CT）/ G3SG1（T），10%–14% 换 M249。

价格表（`Buy()` / `Refund()` 共用，单位 $）：kevlar 650、assaultsuit 1000（`armor > 99` 时补头盔只算 350）、defuser 400（仅 CT）、沙鹰 700、MAC-10 1050、MP9 1250、AK-47 2700、M4A1/M4A1-S 2900、AUG 3300、SSG08 1700、AWP 4750、SCAR-20/G3SG1 5000、M249 5200；另有阵营锁（Tec-9/Five-Seven、MAC-10/MP9、AK/M4 等 `canBuy = isT/isCT`，买错阵营直接失败）。

**AWP 购买条件**：除加时第一回合 20% 概率外，常规回合**没有任何主动买 AWP 的逻辑**——AWP 只能来自 CS2 原生 BOT 自己的 `bot_loadout` 购买，BotBuy 不干预。

**退款限制（防刷钱的关键设计）**：`CanRefund()` 在半场第一回合永远允许退款；其他回合只有“上一回合结束时没带在身上的武器”才能退。实现是 `OnRoundEnd` 调 `SavePreviousInventory()` 把每 BOT 的武器/金钱/护甲存进 `_prevWeapons/_prevMoney/_prevArmor`（按 `GetBotIndex()` 分配的自增序号索引），`OnPlayerDeath` 调 `ClearPreviousInventory()` 清掉阵亡者记录（即死后解锁退款限制）。

**队内掉枪**：2.0s timer，非半场第一回合；穷人（`< 2800`，含真人）中无主武器者被随机打乱，每名富 BOT（`>= 2900`）最多送 `richMoney / price` 把（上限 3 把），价格 CT 2900 / T 2700，枪固定为 M4A1 或 M4A1-S（CT 二选一）/ AK-47（T），钱从富 BOT 账上扣，并在队内聊天刷一句 `"{富BOT}: {穷队友}, I dropped a weapon for ya"`。`HasPrimaryWeapon()` 判定主武器的方式是前缀匹配：`weapon_ak/m4/aug/galilar/famas/awp/ssg08/mp/ump/p90/bizon/nova/mag7/sawedoff/xm1014/negev/m249`。掉落枪写 `OriginalOwnerXuid` 归属富 BOT（`SetWeaponOriginalOwner`），`OnItemPurchase` 对 BOT 购买的枪同样打归属标记。

### 6.3 护甲、投掷物、拆包钳

- **护甲**：两条独立逻辑。① 手枪局/加时直接买；② **护甲赠送循环**（2.5s timer）：每队循环找“有主武器但 `ArmorValue == 0`”的 BOT 队友，由队内最富且非穷人的 BOT 代买，买家 `Account >= 650` 才出手；T 阵营只买全甲（买家钱 `< 1000` 直接终止循环），`buyerMoney >= 1000` 买 `item_assaultsuit`（1000），否则买 `item_kevlar`（650），钱从买家账上扣。③ **护甲修正**（1.0s timer，非半场第一回合）：若上回合结束护甲 `prevArmor` 在 41–99 之间、而当前护甲 `> 99` 且有头盔，则退掉 `item_assaultsuit` 再免费发一件并把护甲值还原为 `prevArmor`（避免原生 BOT 满甲后又花 350 补头盔的浪费）。
- **投掷物：代码中未发现。** `BotBuy.cs` 全文没有任何手雷购买：`Buy()` 的 switch 只有 kevlar / assaultsuit / defuser / taser / 各系枪械，`default: canBuy = false`，手雷不在其中。投掷物购买只在主仓库 cfg 里由原生参数控制：`my_bot_normal_config.cfg` 设 `bot_allow_grenades 0`，同时 `sv_bot_buy_smoke_weight 0`、`sv_bot_buy_flash_weight 0`、`sv_bot_buy_decoy_weight 0`、`sv_bot_buy_molotov_weight 6`、`sv_bot_buy_hegrenade_weight 0`（即原生层面也只留了燃烧瓶权重 6）。
- **拆包钳（defuser）**：3.0s timer，仅 CT；跳过条件三条：① 穷人（`< 2800`）不买，**例外是半场第一回合且 `Account == 500` 整**；② `Account < 400` 不买；③ 已有拆包钳（`itemServices.HasDefuser`）不买。价格 400，`Buy()` 内另有 `canBuy = isCT` 的阵营锁。
- **电击枪**：价格表里有 `weapon_taser` 200，但全文件没有任何调用 `Buy("weapon_taser")` 的地方，属于只定价不执行。

### 6.4 是否根据对手经济、回合数（赛点）调整购买

- **对手经济：代码中未发现。** 全文件只读本方 BOT 自己的 `InGameMoneyServices.Account`，从不读取敌方任何人的金钱、比分或装备。
- **回合数：只有半场边界，没有赛点/比分逻辑。** 唯一与回合数有关的调整就是 §6.1 的两条：半场第一回合走手枪局/加时表、`IsSecondToLastRoundOfHalf()` 时 `bot_eco_limit` 置 0（末轮不存钱）。没有读 `CTScore/TScore`、没有“赛点全买/赛点存钱”的判断。
- **地图例外**：`aim_rush` 与 `rush_001` 两张图直接跳过全部购买逻辑。

> → 对 PixelEngine 的借鉴：
> - **经济分档不要写四档枚举，写三条钱线**：穷人线（< 2800，收枪/不买钳）、富人线（≥ 2900 掉枪、≥ 5200 换重武器）、force-buy 区间（1000–2800 且全队都在区间内才全队一起 force），判定只读己方金钱不读对手。
> - **换枪用“退款+重买”而不用直接发枪**：`Swap = Refund + Buy`，买不起自动买回原枪，并用“上回合结束库存”限制非首回合退款，防止刷钱。
> - **手枪局按开局金额分流概率表**：800/1000/10000 三档金额各一张百分比表（kevlar 50%、沙鹰 8% 这类写死数字），比写一堆 if 更易调。
> - **队内掉枪只送给“穷且无主武器者”**：富 BOT 最多送 3 把、按价格扣钱、枪固定为 M4/AK 级，并给掉落枪打归属标记防重复拾取。
> - **护甲代买循环**：每回合找“有主武器但 0 甲”的队友，由最富队友代买，T 只买全甲（1000），CT 钱不够时退而买 kevlar（650）。
> - **拆包钳只买给 CT 且设三重门**：穷人不买（半场首回合剩 500 整例外）、钱 < 400 不买、已有不买，价格 400 单独成项（PixelEngine 的 CT 买钳机制已实现，可对照这三重门复核）。
> - **末轮不存钱**：半场倒数第二回合把存钱上限（`bot_eco_limit`）置 0，平时 2800，用一个变量而不用改购买代码。
> - **AWP 要设硬门槛**：常规回合不主动买，只在加时首回合（10000）或金钱 ≥ 5200 的优势局按 10–20% 概率出，避免每局满地 AWP。
> - **给玩家留全局 override**：控制台输武器名强制全体 BOT 换枪、`bot_buy`（清空 loadout）恢复正常购买，是成本最低的“经济”调试接口。

---

## 7. 个性与难度（BotRandomizer + botprofile.db + bt_config.kv3）

### 7.1 HLTV 职业选手映射：只在 README 宣称，代码里不存在

**在 BotRandomizer 的代码里：代码中未发现。** `BotRandomizer.cs` 与 `Cosmetics/` 全部 11 个文件没有任何 HLTV 字段，没有 rating / K-D / ADR / KAST / 选手名表，也没有任何把选手映射到反应时间、瞄准、激进度的结构体或函数——这个插件只管外观（见 §7.2），不管行为。

职业选手名字实际出现的地方只有两处，且都与行为无关：① `Commands.txt` 里的 28 支职业队阵容（`bot_add_ct "ZywOo"` 等，含 Falcons、Vitality、Spirit、FaZe、NAVI 等队，每队 5 人），只是用 `bot_add` 指定 BOT 名字；② `botprofile.db`（Valve 原生 BOT 配置，二进制格式）内部的模板与名字。

主仓库 README Features 表只写了一句宣称：“Pro and random player names, with pro characteristics based on HLTV stats”，FAQ 也只说 Medium 是“基于 HLTV 数据的混合难度（默认）”，但**没有任何代码文件给出“哪个选手的哪个统计字段 → 哪个行为旋钮”的映射**。想加“职业选手性格”时，必须先有“选手名 → 模板”的映射表再谈数值映射，不要学它只在 README 里宣称。

### 7.2 BotRandomizer：纯外观随机，与行为彻底分离

**名字：BotRandomizer 不生成名字。** 全插件没有任何改名逻辑；BOT 名字来自 CS2 原生 `botprofile.db` 或 `bot_add "名字"` 命令。

**外观生成**（`CosmeticRoller.RollLoadout`，按队伍一次掷出整套）：`BotCosmeticLoadout` 包含 `Team / AgentModel / AgentDefIndex / MusicKit / Knife / Glove`，武器皮肤按需惰性生成并缓存在 `Loadout.Weapons` 字典里（`GetOrCreateWeapon()`，同一把枪全场只掷一次）。触发点：换队时 `OnPlayerTeam` 重掷（保留音乐盒 `preserveMusic: true`）、重生时 `OnPlayerSpawn` 应用、控制台 `br_reroll [all|slot]` 排队到下次安全重生时重掷（`_pendingRerolls`）。状态按 slot 存（`CosmeticStateStore`，断线/换队清掉，`Generation` 防旧 timer 误应用到新 BOT）。

| 外观项 | 掷骰规则 |
|---|---|
| **刀** | 11 种带权重：蝴蝶刀 25、爪子刀 21、M9 刺刀 17、刺刀 7、骷髅刀 7、短剑 6、爪刀 5、折叠刀 4、猎手 3、经典 3、熊刀 2；前四种合计占 70%。刀皮按 `cosmetic_catalog.json` 里的 `knifeFinishPreferences` 权重选 finish，磨损取 `DefaultWear()` = clamp(0.01, WearMin, WearMax) |
| **手套** | 从 catalog 的 `Gloves` 列表按权重选，运动手套（5030）权重 4、专家手套（5034）权重 3、其余 2 |
| **探员模型** | 按队伍从硬编码表里均匀随机（`Pick()` 无权重），CT 约 35 个、T 约 43 个 `AgentDefinition(DefIndex, ModelPath)`；同一 roll 同时给 pawn 模型与开场介绍实体用，保证开场画面与进游戏的模型一致 |
| **武器皮肤** | 先按稀有度权重选 paint 池（消费级 1、工业级 3、军规级 10、受限级 22、保密级 23、隐秘级 40、违禁级 1），再在池内均匀选；印花按阈值掷：`craftRoll < 35` 无印花，35–47 一张、47–55 两张、55–63 三张、63–88 四张、88+ 五张（上限 `MaximumStickers = 5`），2 张重复率 25%、3 张 28%、4 张 41%、5 张 21%，四张印花时全息/金色权重调高；挂件 70% 概率出，seed 取 1–100000，位置查 `charm_placements.json`。磨损用 `WeaponWearAllocator.Reserve()` 分配，优先 0.01（`preferredTick = 10`），并用 `(PaintKit, WearTick)` 缓存保证同一磨损值不被两个不同皮肤组合重复占用，每张图重置 |
| **音乐盒** | 从 catalog 的 `MusicKits` 列表均匀随机，写 `InventoryServices.MusicID` + `MusicKitID`；MVP 时 `OnRoundMvp` 把事件的 `Musickitid` 改成该 BOT 的音乐盒并播它 |

**是否影响行为：不影响。** 所有外观只通过 `CosmeticApplicator` 写模型/物品属性（`SetOrAddAttributeValueByName` 内存签名）与 `GiveNamedItem` hook 注入 `CEconItemView`，不碰瞄准、移动、经济等任何行为参数；`RandomizerOptions` 的 8 个开关（Enabled/Weapons/Knives/Gloves/Agents/Music/Stickers/Charms）也全是外观开关。另注意：README 宣称的“头像（avatar）和个人资料”在 BotRandomizer 代码里**不存在**，`CosmeticScope` 只有 Weapons/Knife/Gloves/Agent/MusicKit 五项；头像/资料属于另一个插件 BotHider。

### 7.3 “性格”参数：代码中未发现

BotRandomizer 里没有激进/保守、偏好武器、偏好位置这类字段；`BotCosmeticLoadout` 只有外观字段。整个 Improver 项目里最接近“性格”的东西是两处与 Randomizer 无关的配置：① 主仓库 `cfg/my_bot_normal_config.cfg` 的原生参数（`bot_allow_rogues 0`、`bot_defense_rush_chance 0`、`bot_defer_to_human_goals 0` 等，全是统一开关而非按 BOT 的性格）；② `botprofile.db` 模板（Valve 原生格式，二进制未解析）。`bot_aim`（head/body/mixed）与 `bot_nades`（off/less/normal/more/max）是**全局**命令，不是按 BOT 的性格参数。

### 7.4 难度分档 Low / Medium / High：两层叠加

**第一层：换文件**——把 Low/Medium/High 文件夹里的 `botprofile.db` 复制到 `game/csgo/overrides`（即换整套 BOT 模板与名字池）。`botprofile.db` 是 Valve 原生的 BOT 配置数据库（CS 1.6/CS:GO/CS2 沿用至今的格式），内含 BOT 名字池与按模板（Template）继承的数值档案。本次只做了文本层阅读，未解析二进制内容，因此不能逐字段列出三份 `.db` 各自改了哪些数值。另注意：README 写的是“把其中的 `botprofile.vpk` 复制到 `game/csgo/overrides`”，但仓库里实际文件是 `botprofile.db`，不是 `.vpk`。另有 `overrides/archived/` 下 medium_difficulty / mixed_aim / only_headshot / only_bodyshot / scouts 五份旧版。

**第二层：换参数表**——对应档位的 `overrides/scripts/{Low,Medium,High}/bt_config.kv3`（行为树瞄准/环视/反应/战斗参数）。逐项对比结果（`attack` 表三档**完全相同**）：

| 参数 | Low | Medium | High |
|---|---|---|---|
| `aim_target_acquisition_lerp_time` | 0.15（偏差 0.05） | 0.05（偏差 0.05） | **0.005**（偏差 0） |
| `aim_target_acquisition_angle_penalty` | 1.0（偏差 0.5） | 0.0 | 0.0 |
| `aim_target_acquisition_angle_penalty_reduction_ratio` | 0.15 | 0.0 | 1.0 |
| `aim_target_acquisition_angle_tolerance` | 1.0 | 0.0 | 0.0 |
| `aim_target_tracking_lerp_time` | 0.15 | 0.01 | 0.01 |
| `aim_target_tracking_focus_interval` | 0.1（偏差 0.05） | 0.05（偏差 0.02） | **0.01**（偏差 0） |
| `aim_ready_angle_tolerance` | 3.0 | 0.1 | 1.0 |
| `aim_new_target_angle_tolerance` | 90.0 | 30.0 | **360.0** |
| `aim_max_duration` | 0.6（偏差 0.3） | 0.05 | **0.01** |
| `aim_punch_angle_reaction_chance` | 0.95 | 1.0 | 1.0 |
| `look_around_awareness_yaw_range`（环视 yaw 范围） | 60 | 50 | 60 |
| `look_around_awareness_pitch_range` | 30 | 10 | **0** |
| `look_around_focus_interval` | 0.2（偏差 0.05） | 0.2（偏差 0.2） | 0.1（偏差 0） |
| `look_around_lerp_time` | 0.15 | 0.3 | 0.01 |
| `reaction_time` | **0.05** | **0.05** | **0.0** |
| `combat_crouch_chance`（战斗下蹲率） | 0.3 | 0.4 | 0.5 |
| `combat_dodge_command_duration`（闪避时长） | 0.95（偏差 0.15） | 1.2（偏差 0.2） | 0.95（偏差 0.15） |

三个重要发现：① **Low 与 Medium 的 `reaction_time` 都是 0.05**，只有 High 是 0.0，难度差异主要在瞄准插值/容忍度而不在反应时间；② **`attack` 表（开火持续时间/间隔/冷却，按武器大类分行：刀/手枪/冲锋枪/步枪/霰弹/狙击/机枪/C4/电击枪/手雷/装备）三档逐行完全相同**，例如步枪均为 `[0.23, 0.11, 0.05, 0.15, 0.05]`、手枪/冲锋枪/霰弹均为 `[0.75, 0.25, 0.05, 0.0, 0.0]`、狙击均为 `[0.75, 0.25, 0.05, 0.1, 0.0]`——即三档不改开火节奏；③ **FOV、血量、经济参数在 kv3 里不存在**：没有 FOV/视野距离字段（只有环视 yaw/pitch 范围），没有血量字段，没有任何经济字段。

此外还有一层原生难度参数（`cfg/my_bot_normal_config.cfg`，三档共用同一份）：`bot_difficulty 5`、`custom_bot_difficulty 5`、`sv_auto_adjust_bot_difficulty false`、`bot_autodifficulty_threshold_high 20.0`、`bot_autodifficulty_threshold_low -20.0`、`sv_compute_per_bot_difficulty true`（按每 BOT 单独算难度）。

**全局命令**（README Commands，无 `bot_difficulty` 命令）：`bot_aim mixed/head/body`；`bot_nades off/less/normal/more/max`；`br_reroll`（重随所有 BOT 饰品，下次重生生效）；控制台输入武器名（如 `awp`）即让全体 BOT 从下回合起用该枪，`bot_buy`（`exec bot_buy.cfg`，即清空 `bot_loadout`）恢复正常购买；支持的 28 个武器名见 README 列表。

> → 对 PixelEngine 的借鉴：
> - **难度分两层叠加**：换整套模板文件（botprofile.db 式）+ 换一份行为参数表（bt_config.kv3 式），tactics.ini 里的难度模板只改瞄准插值/角度容忍/反应时间/环视范围，不改开火节奏表（CS2 三档的 attack 表完全相同）——G40 难度分档可以直接照抄这个分层。
> - **反应时间不必每档都变**：Low 与 Medium 都是 0.05，只有 High 是 0，难度感主要靠瞄准插值时间（0.15→0.05→0.005）与切目标角度容忍（90°→30°→360°）拉开。
> - **外观与行为彻底分离**：皮肤/刀/手套/探员/音乐盒只写模型与物品属性，绝不碰行为参数；想加“职业选手性格”时，把名字、HLTV 统计、行为旋钮三者分开存，先有“选手名 → 模板”的映射表再谈数值映射。
> - **外观随机用加权掷骰 + 唯一性缓存**：稀有度权重（隐秘 40 vs 消费级 1）、刀型权重（蝴蝶 25 最高）、磨损优先 0.01 并用 `(皮肤, 磨损)` 缓存防重复，是可以直接抄进 tactics.ini 外观段的现成权重表。
> - **给玩家留全局 override**：`bot_aim head/body/mixed`、`bot_nades off/less/normal/more/max`、`br_reroll` 这类全局命令 + 控制台输武器名强制全体 BOT 换枪，是成本最低的“难度/风格”调试接口。

---

## 8. 视觉（BotVision C++ + BotState 自定义 FOV）

### 8.1 BotVision：不是“给 BOT 一个眼睛”，而是改写“烟雾是否挡视线”

> 文件：`CS2-Bot-Vision/src/`（C++，Metamod 插件，`plugin.cpp:GetDescription()` 即 `"Volumetric smoke bots."`）。

BotVision hook 三个引擎函数：

- `CBotManager::IsVisibleThroughSmoke(from, to)`——烟雾视线判断；
- `CCSBot::IsVisiblePos`（可选）——进入时按当前 BOT 取每 BOT 的密度阈值；
- `CCSBot::IsVisiblePlayer`（可选）——识别“被 reveal 的玩家”。

**它不提供“敌人位置/距离/是否可见”的查询 API**：`BotVision.h` 暴露的全是插件管理接口——`Install/Remove`、`GetHitCount/GetBlockedCount`（统计）、`SetSmokeMode/GetSmokeMode`、`SetDensityThreshold/GetDensityThreshold`、`SetBotDensityThreshold/GetBotDensityThreshold`、`AddRevealSlot/RemoveRevealSlot/ClearReveals/GetRevealMask`、`TestLos`（调试用射线查询）、`GetActiveEffectCounts`。**没有“返回可见敌人列表/最近敌人/敌人坐标”的函数**；敌人位置、距离仍由引擎 `CCSBot::IsVisiblePlayer/IsVisiblePos` 内部算，BotVision 只在烟雾那一环把“可见/不可见”的答案改掉。

**FOV 角度：代码中未发现具体度数**。`CCSBot::IsVisiblePlayer` 的 hook 签名里确实有一个 `testFov` 参数，但 hook 体原样放行，只在进出时压栈/恢复 `g_currentPlayerRevealed`，不改 FOV、不设角度阈值。FOV 判断仍在引擎原函数里做。

**距离衰减：代码中未发现**。烟雾遮挡只看“视线段穿过的烟雾密度积分是否 ≥ 阈值”，不看观察者与目标的距离；`BlocksSight(density, threshold)` 就是 `density > 0 && density >= threshold`，没有距离项。

**遮挡判定两层**：① 墙体等硬遮挡由引擎原有 trace 负责，BotVision 不碰；② 烟雾遮挡由 BotVision 接管：`HookedIsVisibleThroughSmoke` 在体积模式下调 `smoke_density::Density(from, to, corrected=true)` 算密度，再与阈值比较；若 `blocked` 则计数并返回 false。非体积模式（`mode==1`）时直接放行引擎原函数。

### 8.2 烟雾密度建模：体素积分 + HE/子弹“打洞”

**总体模型：不是“烟雾弹=一个球”，而是“引擎体素烟雾 + 弹孔修正”的密度积分**：

- **烟雾本体**：复用引擎自己的烟雾体积（`SmokeBindings::Bindings` 里 `density` 即引擎 `GetSmokeDensityInLine(from, to, output)`，沿视线段积分体素密度）。烟雾体积以 **32×32×32 体素网格**建模：`SmokeSources.h:SourceCenter()` 把 packed `cell`（低 8 位 x、次 8 位 y、再 8 位 z，各 0~31）换算成世界坐标 `origin + (i-16)*20 + 10`，即**每格 20 单位，网格半边 320 单位**。
- **持续时间**：代码里没有“烟雾弹持续 N 秒”的常量——烟雾体积的生死由引擎烟雾实体链表决定；BotVision 只在 `HasActiveSmoke()` 为真时才启用修正。

**密度阈值（核心可调参数）**：

- 全局默认 **0.23**（`config.cpp:kDefaultDensityThreshold=0.23F`，以毫为单位存 `threshold*1000` 的 int，避免浮点比较抖动）。
- 判定：`BlocksSight(density, threshold) = density > 0.0F && density >= threshold`。
- **每 BOT 可覆盖**：`SetBotDensityThreshold(slot, value)`（负值清回全局）；`HookedIsVisiblePos` 进入时按当前 BOT 查缓存阈值（256 条目、4 路探测，有效条目 1024 次后刷新，无效 BOT 32 次；改任意 BOT 阈值时 `g_cacheGeneration++` 全缓存失效）。
- 模式：`bv_smoke_mode 0`=密度模式（默认），`1`=原版模式；`bv_density_threshold <d>` 改全局阈值；`bv_bot_density <slot> <d>` 改单 BOT 阈值。

**“烟雾洞”修正（最精细的部分）**：引擎体素密度是“理想烟雾”，实际对局里 HE 爆炸与子弹会把烟雾打出“洞”——BotVision 在引擎算密度的同时，用 detour 逐体素修正：

- **HE 洞**：`HoleCache` 最多存 **5 个** HE 事件；每个 HE 事件存爆炸中心、时间、受影响的烟雾列表；`Prepare(now)` 只保留 `age < 5` 秒的（即 **HE 洞持续 5 秒**），`impulse = pow(1-Smooth(age/2), 128)`，`recovery = pow(Smooth((age-0.5)/4.5), 1.8)`；`HeFactor()` 里距爆心 **250 单位内**（`distance2 < 62500`）才起作用；只有“爆炸时烟雾已存在且爆心距烟雾源 <256 且 trace 可达”才登记；HE 事件只对“爆炸后 0.4 秒才生成的烟雾”生效。
- **子弹洞**：最多存 **16 条**弹道（环形覆盖）；`Prepare(now)` 只保留 `0 < age < 1` 秒的（即 **子弹洞持续 1 秒**）；霰弹枪 def **25/27/29/35** 的 scale 为 **0.25**，其余为 1.0；影响半径 `rejectDistance = 32/scale`、支撑半径 `20/scale`，`ApplyBullet(density, influence) = density - (density+0.05)*influence`。
- **修正注入方式**：`HookedLine()` 拦截引擎 `GetSmokeDensityInLine`；`HookedTraversal()` 拦截烟雾体积遍历，把每个体素的回调换成“先算引擎原始密度，再按 HE/子弹洞调一遍”；`GeometryCache`（32768 条目）缓存逐点几何结果；帧末 `AfterGameFrame` 在无烟雾或无有效查询时停用 line detour，省开销。

**能否“看穿烟雾边缘”、能否在烟雾中感知敌人**：

- **边缘**：没有“边缘豁免”或“边缘减密度”的特殊规则。密度是沿整条视线段的积分，视线擦过烟雾边缘时积分值自然小，更容易低于 0.23 阈值而被判定可见——这是积分模型的自然结果，不是单独写的边缘逻辑。**代码中未发现“边缘多少单位内可见”的常量**。
- **烟雾中感知敌人**：只有两条路：① 密度 < 阈值（烟雾淡、或被 HE/子弹打出洞、或视线只擦过边缘）；② 该敌人 slot 在 reveal 名单里（`bv_reveal add`），直接返回可见。**没有“烟雾内敌人轮廓/声音/脚步透视”等其他感知通道**；听觉是 BotAI 的事，与 BotVision 无关。

**视觉信息如何提供给瞄准/决策**：既不是 API 回调，也不是共享内存，而是“hook 引擎判断函数，返回值即信息”——决策/瞄准插件照常调引擎的 `CCSBot::IsVisiblePlayer/IsVisiblePos`，BotVision 在底层把“烟雾是否挡住”这个子判断的答案改掉。`BotVision.h` 的全部对外函数都是配置与诊断。更新频率：按需、同步——每次引擎调 `IsVisibleThroughSmoke` 就触发一次密度查询；同一帧内同时间的查询复用快照。调试接口：`bv_test_los x1 y1 z1 x2 y2 z2` 输出 `raw/adjusted/threshold/raw_blocked/blocked/he/bullets`；`bv_status` 输出模式与统计。

### 8.3 自定义 FOV（BotState 的 BotFov 体系，与 BotVision 是两套机制）

`BotFovOptions`（`BotState/BotFov.cs`）：默认 `Enabled=true`，**`HorizontalDegrees=180`，`VerticalDegrees=180`**。`FromDegrees(horizontal, vertical?)`：单角度简写时，若为 180 或 360 则垂直角取相同值，否则按 16:9 公式推导垂直角 `2*atan(tan(h/2)/(16/9))`；`Validate()` 要求水平/垂直角在 `1..180` 之间，或 **360（全向模式，要求两个角同时为 360）**。

`BotViewFrustum`：纯数学视锥，无引擎调用——由 eye/angles 与 FOV 选项构造 6 个半空间（`Front / Left / Right / Bottom / Top`，360 时 `Omnidirectional=true`），`Contains(point)` 用点积判定（`Dot(d, Front)>0` 且其余 `>=-0.0001f` 容差），180 时即前向半球。

**为什么需要内存补丁 / Hook**：原生 `CCSBot::IsVisible` 有一个布尔参数 `testFov` 控制是否做 FOV 门控，但 CounterStrikeSharp 没有暴露改它的 API；插件想自定义 BOT 的视野角，只能在原生函数入口挂 Hook，把 `testFov` 改写掉，再用自己的视锥做判定。`BotFovHooks.cs` 挂两个重载：`IsVisible(player)` 与 `IsVisible(position)`；在 `BotFovQueryContext` 作用域内以 `testFov=0` 重调原生函数（保留原生目标校验、距离限制、采样顺序与可见部位掩码），只替换掉“中心点/采样点 FOV 测试”。点在视锥外则直接返回 0（不可见）；在视锥内则同样以 `testFov=0` 调原生函数——注释强调“在视锥内不等于可见，引擎仍会检查失明、烟雾与遮挡”。任意异常则 fail-closed 返回 0。

`BotFovSignatures.cs`：因为原生函数没有导出符号，只能靠**字节特征码**定位，且分平台、分版本（WindowsPlayer / WindowsPosition、LinuxPlayer / LinuxPosition 四串特征码，含 `?` 通配符）。这就是“需要内存补丁”的根因：**没有官方接口，只能按二进制特征找函数入口并改写调用参数**。

**另一套独立的 360° 补丁（仅用于假拆搜敌）**：`BotState.FovPatches.cs` 与上面是两套机制——`ApplyFovPatches()` 在假拆搜敌阶段直接**改写进程可执行内存**，把 `IsVisiblePos / IsVisiblePlayer` 里的 FOV 参数清零，实现临时的全向 360° 感知（Windows：`movzx r13d, r8b` → `xor r13d, r13d; nop`；Linux：`je` → `jmp`、6 字节 `jne` → 6 个 `NOP`）。写内存前校验原字节等于 `Expected`，否则拒绝；Windows 用 `VirtualProtect` + `FlushInstructionCache`，Linux 用 `mprotect`；任一补丁失败则全部还原；`RestoreAllFovPatches()` 倒序写回原字节。仅当 `CustomFovActive` 为假时才启用（两者互斥）；在 `EndFakeDefuseSearch`（无搜敌 BOT 时）、`ResetBombRoundState`、`OnRoundStart`、`Unload` 时还原。

另注意：闪光弹判定用的 FOV 是另一套独立常量（`FlashFovHorizDeg=110f`、`FlashFovVertDeg=90f`，见 §5.8），与自定义 FOV 无关。

命令：`css_bot_fov status | native | <horizontal> [vertical]`（需 `@css/root` 权限）。

### 8.4 BotHider：身份化妆层，不是行为层

**结论：没有实质影响——只改名字/外观/隐藏 BOT 身份，不改移动、瞄准、决策、感知。** 改的东西：名字（写 `player.PlayerName`）、SteamID（写 `CBasePlayerController:m_steamID`）、Ping、准星代码、记分板徽章（写 `m_rank`）、战队标签、头像（从 `addons/avatars/` 读 PNG）、`IsBot` 伪装（Harmony 补丁 `CCSPlayerController.IsBot` 的 getter——若原值已是 true 不动，否则改写为 `IsManagedBot(slot)` 的结果；这是唯一可能间接影响其他插件的点：别的插件若用 `IsBot` 判断“这是不是 BOT”，会被骗过）。**代码中未发现**任何移动、瞄准、武器、寻路、感知、决策、购买、语音的调用。对 PixelEngine 而言它对应的只是“给 BOT 一个假名/假头像/假 ping”，与 BOT 强弱无关。

> → 对 PixelEngine 的借鉴：
> - **烟雾只改可见性判断**：视觉插件不要自己维护敌人列表，只在“视线是否被挡”这一函数里返回 bool，瞄准/决策照常用 120°扇形 + 射线遮挡，改动面最小。
> - **烟雾建模可直接降维抄到 2D**：① 烟雾不用画成圆形贴图了事，改成“网格密度场”（如每格 20 世界单位的 32×32 密度格，视线段采样累加密度）；② 遮挡只用一个阈值判定（密度 ≥ 0.23 即挡，默认 0.23 是现成起点），每 BOT 可按难度覆盖；③ HE/子弹“打洞”机制可简化为“爆炸/弹道命中烟雾格时，该格密度在 5 秒（HE）/1 秒（子弹）内按 `1-Smooth(age/2)` 衰减”，让烟雾后的 BOT 在火力压制下短暂可见，比“烟雾内全盲/全可见”的二值判断真实得多；④ 视线擦过烟雾边缘时密度积分自然小，不用单独写边缘规则。
> - **全局阈值 + 每 BOT 覆盖**：烟雾/视野的遮挡阈值先设全局默认值（如 0.23），再允许按 BOT 难度覆盖，低难度 BOT 阈值高（更难看穿烟雾），高难度阈值低。
> - **FOV 做成可配的独立视锥而非写死 120°**：水平/垂直角分离、默认 180°、支持 360° 全向模式、单角度按 16:9 推导另一角，可抄成 PixelEngine 把 BOT 视野扇形改成 `horizontal/vertical` 双参数 + 假拆搜敌时临时放宽到 360° 的设计。
> - **reveal 名单是反面教材**：它允许指定 slot 无视烟雾直接看见敌人——PixelEngine 不要抄成正式机制，只可作调试开关，否则等于内置透视。
> - **展示与行为分离**：名字/头像/准星/ping 只写展示层字段，绝不碰 AI 状态，BOT 强弱与“像不像真人”是两条线。

---

## 9. 不可迁移的部分（CS2 专属，别硬抄）

| 东西 | 为什么不可迁移 |
|---|---|
| 内存补丁 / 特征码 Hook（BotAI 的 41 个补丁、BotFovHooks、PickNewAimSpot hook） | 依赖 Source 2 引擎二进制布局与函数签名；PixelEngine 是自己的 C++ 代码，有源码，直接改源码或加配置开关，不要搞二进制补丁 |
| nav mesh 寻路 | CS2 的导航网格是引擎内置的；PixelEngine 用 A* + 碰撞矩形，寻路要自己维护 |
| `botprofile.db` / `botprofile.vpk` 二进制模板 | Valve 原生 BOT 配置格式；PixelEngine 对应的是 `tactics.ini` 三层继承（Default → Template → 单 BOT 覆盖），不要解析 Valve 格式 |
| `bt_config.kv3` 行为树参数 | CS2 原生行为树的参数表；PixelEngine 的行为树/决策树是自己的实现，参数名与语义都不同，只能借鉴“哪些旋钮值得有”（瞄准插值、角度容忍、反应时间、环视范围） |
| CounterStrikeSharp 插件模型 / Metamod | CS2 的插件加载与事件体系；PixelEngine 是单体 C++ 程序，插件边界不存在 |
| 烟雾体素（32×32×32 体素网格、引擎 `GetSmokeDensityInLine`） | 依赖 Source 2 的体积烟雾实现；PixelEngine 的烟雾是 2D 贴图 + 碰撞区，要自己建密度场（见 §8 借鉴） |
| `bot_eco_limit` / `bot_loadout` 等原生 cvar | CS2 原生经济参数；PixelEngine 的经济在自己代码里 |
| 武器/投掷物实体生成（`CSmokeGrenadeProjectile::Create` 等内存函数） | 依赖引擎实体系统；PixelEngine 的投掷物是自己的实体类 |
| HLTV 数据 | 没有代码映射，只有 README 宣称；想做“职业选手性格”要自己建数据表 |
| 录制回放的 `CBaseUserCmdPB` / subtick 注入 | 依赖 Source 2 的用户命令管线；PixelEngine 的回放是自己的 dev_replay 体系 |

---

## 附：文件索引（便于按图索骥）

| 主题 | 关键文件 |
|---|---|
| 瞄准点选择 | `CS2-Bullseye-Bot/BotAimImprover.cs` |
| 难度参数表 | `cs2-bot-improver/overrides/scripts/{Low,Medium,High}/bt_config.kv3` |
| 原生配置开关 | `cs2-bot-improver/cfg/my_bot_normal_config.cfg` |
| 内存补丁清单 | `CS2-BotAI/gamedata.json`（41 个补丁）、`CS2-BotAI/BotAI.cs`、`CS2-BotAI/MemoryPatch.cs` |
| 每 tick 微调 | `CS2-Smarter-Bot/BotState.Tick.cs`、`BotState.Behavior.cs` |
| 战斗微调 | `CS2-Smarter-Bot/BotState.Combat.cs` |
| 移动/卡住 | `CS2-Smarter-Bot/BotState.Movement.cs` |
| 假拆包 | `CS2-Smarter-Bot/BotState.Bomb.cs` |
| 闪光判定 | `CS2-Smarter-Bot/BotState.Flashbang.cs` |
| 透烟揭示 | `CS2-Smarter-Bot/BotState.SmokeReveal.cs` |
| 自定义 FOV | `CS2-Smarter-Bot/BotFov.cs`、`BotFovHooks.cs`、`BotFovSignatures.cs`、`BotState.FovPatches.cs`、`BotState.CustomFov.cs` |
| 投掷物决策 | `CS2-Bot-NadeSystem/NadeSystemPlugin.Decision.cs`、`NadeSystemPlugin.ZoneDetection.cs`、`NadeSystemPlugin.Cooldowns.cs` |
| 投掷物执行 | `CS2-Bot-NadeSystem/NadeSystemPlugin.Replay.cs` |
| 投掷物数据 | `cs2-bot-improver/addons/counterstrikesharp/data/NadeSystem/grenades/de_dust2_{smoke,flash,he,molotov}.json`（402 条） |
| 特殊投掷物 | `CS2-Bot-NadeSystem/NadeSystemPlugin.SpecialGrenades.cs` |
| 经济 | `CS2-Bot-Buy/BotBuy.cs` |
| 外观随机 | `CS2-Bot-Randomizer/BotRandomizer.cs`、`Cosmetics/CosmeticRoller.cs`、`Cosmetics/RandomizerAssets.cs` |
| 移动执行层 | `CS2-Bot-Controller/csharp/BotControllerApi/IBotControllerApi.cs`、`BotControllerImpl/BotControllerApiImpl.cs` |
| 录制回放 | `CS2-Bot-Controller/csharp/BotControllerImpl/MotionRecording.cs`、`RecordingSessions.cs` |
| 烟雾视觉 | `CS2-Bot-Vision/src/features/smoke/SmokeVision.cpp`、`SmokeDensity.cpp`、`SmokeEffects.cpp` |
| 身份伪装 | `CS2-Bot-Hider/csharp/BotHiderImpl/BotHiderImplPlugin.cs` |
| 命令总表 | `cs2-bot-improver/README.md`（Commands 章节）、`cs2-bot-improver/Commands.txt` |

---

*本文档由 Muse 拆解，源码版本为 2026-12-01 克隆的各仓库 main 分支浅拷贝。凡写“代码中未发现”处，均指在上述已读文件里确实没有对应实现，不代表整个 CS2 引擎没有。*
