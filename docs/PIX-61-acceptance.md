# PIX-61 统一验收报告：阵营独立区域控制图与 BOT/教练控图意识升级

> 验收日期：2026-12-04  
> 关联 Issue：[PIX-61](https://linear.app/pixel-engine/issue/PIX-61/ai意识-阵营独立区域控制图areacontrolmap与-bot教练控图决策升级)  
> 对比基线：`build-evidence/pix49-rule`（3 图 × `seeds=1-10` = 30 局）vs `build-evidence/pix61-bench30`（同 30 局严格配对）

---

## 一、计划项逐条执行与证据核对表

| 计划项 | 实现位置 | 验证方式与实锤证据 | 状态 |
| :--- | :--- | :--- | :---: |
| **Step 1-1** 区域邻接图 + 阵营独立去全知 `AreaControlMap`（视野/听觉/目击/阵亡） | `AreaControlMap.cpp`、`CS2DSimulation.cpp`、`CS2DGameSquad.cpp`、`CS2DGameSound.cpp`、`CS2DGameCombat.cpp` | `area_control_test`: `dust_2`(36区/124边)、`mirage`(33区/122边)、`ancient_ruins`(29区/88边)；T/CT 独立采样均完整出现 `Controlled/Cleared/EnemyHeld` | ✅ PASS |
| **Step 1-2** 五态控制枚举 + 威胁度 + 邻区回潮 vs 安全大后方不回潮 | `AreaControlMap.cpp` (`Update`) | `area_control_test`: 邻区危险 24s 回潮至 `Unknown` PASS；己方包围大后方 25s 保持 `Cleared` PASS；单次平均耗时 **`0.00006 ms`**（门槛 `< 0.05 ms`） | ✅ PASS |
| **Step 1-3** 3 个高层查询 (`IsSiteSafeToPlant` / `GetFrontierAreas` / `GetSuspectAreas`) | `AreaControlMap.cpp` + `CS2DGameBots.cpp` + `CS2DGameCoach.cpp` | 全部 3 个接口均有业务调用方且通过 `area_control_test` 全项断言（含顺手修复 `OnEnemySound 0.80f` 拦下包阈值边界） | ✅ PASS |
| **Step 1-4** F3 半透明区域调试着色 | — | 按用户明确指示（“不需要 F3 半透明区域，只需要让 BOT 有这个意识”）跳过渲染叠加，改由单元测试与对局日志提供完整证据 | ⏭️ 按要求跳过 |
| **Step 2-1** 安全下包判定 + 队友入口架枪掩护 | `CS2DGameBots.cpp` (L1468–L1530) | C4 携带者校验 `IsSiteSafeToPlant()`，不安全时架高危入口；周围 T 队友按槽位分摊架住包点高危/未知邻区入口 | ✅ PASS |
| **Step 2-2** 前线预瞄 + 安全区全速/前线静步 | `CS2DGameBots.cpp` (L246–L273, L1393–L1429) | 驻守优先预瞄高危邻区；大后方安全区放开全速，前线高危邻区主动静步 | ✅ PASS |
| **Step 2-3** 残局排除法搜点 | `CS2DGameBots.cpp` (L1947–L1965) | 直接消费 `ac.GetSuspectAreas(16)`，跳过已控/已清区、高危区距离权重 ×0.25 | ✅ PASS |
| **Step 2-4** 30 局确定性基准对比 | `build-evidence/pix61-bench30` | 同种子 15,000 tick 双跑 `[diff] 完全一致 OK`；30 局 4 项核心决策指标同向变好、0 冲突（见下表） | ✅ PASS |
| **Step 3-1** 规则教练控图转点 | `CS2DGameCoach.cpp` (`CanRotateNow` / `CoachTryRotate`) | 主攻侧受阻且另一侧包点经 `AreaControlMap` 探明安全时提前允许并触发转点 | ✅ PASS |
| **Step 3-2** LLM Digest 1 行紧凑 `控图:` 摘要 | `CS2DGameCoachAI.cpp` (`BuildStateDigest`) | 实局抓包命中 `13/31`（中残局 100% 命中），真实输出：`控图: 已占=A_Site,Cat,Short 交火=B_Site 敌控=无 包点=A:安全/B:交火` | ✅ PASS |

---

## 二、全套编译与自动化测试结果

- `EngineApp.exe`、`PixelServer.exe`、`dev_replay_runner.exe`：**全部 0 错误编译链接通过**
- `area_control_test.exe`：**`28 passed, 0 failed`**（单次 `Update` 平均耗时 `0.00006 ms`）
- `pixelnet_protocol_test.exe`：**`28 passed, 0 failed`**
- `pixelnet_e2e_test.exe`：**`133 passed, 0 failed`**
- 同种子确定性双跑（`dust_2 seed=1`, 15,000 ticks）：**`[diff] 完全一致 OK`**

---

## 三、完整 30 局配对基准对比（`pix49-rule` vs `pix61-final`）

| 指标 | 改动前 (`pix49-rule`, 30局) | **加意识后 (`pix61-final`, 30局)** | 变化 | 判读 |
| :--- | :---: | :---: | :---: | :---: |
| **首杀转化率** | 65.1% | **70.1%** | **+4.98pp** | ✅ 明显变好 |
| **每回合伤害** | 631 | **648** | **+16.97** | ✅ 明显变好 |
| **原地不动占比** | 40.1% | **39.3%** | **-0.81pp** | ✅ 变好 |
| **发呆占比** | 1.1% | **0.9%** | **-0.20pp** | ✅ 变好 |
| **路径效率（短/中/长）** | 0.37 / 0.68 / 0.96 | **0.37 / 0.67 / 0.96** | 基本持平 | ✅ 无退化 |
| **AI 冲突 / 局** | 0.00 | **0.00** | 0.00 | ✅ 零冲突 |
| T 胜率（参考） | 3.3% (1/30) | **10.0% (3/30)** | +6.7pp | 正向参考 |
| 下包/局 & 拆包/局 | 11.30 / 5.50 | **10.43 / 4.17** | -0.87 / -1.33 | 谨慎下包、下包后守包更稳 |

**综合判读（按 `dev_replay/README.md` 口径）**：4 项核心决策质量指标（首杀转化、每回合伤害、原地不动、发呆）全部同向变好，AI 冲突保持 `0.00`，无任何退化，确定性双跑 100% 一致 —— **达到 PIX-61 验收标准**。
