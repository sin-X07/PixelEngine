# 教练系统全量决策审计报告（2 局纯规则 vs 2 局 LLM）

## 1. 4 局对局概览

| 模式 | 对局文件 | 最终比分 (T:CT) | 最大回合 | 审计事件总数 |
|---|---|---:|---:|---:|
| rule | `rule_g1_dust2_s1` | - | R21 | 814 |
| rule | `rule_g2_mirage_s2` | - | R21 | 1073 |
| llm | `llm_g1_dust2_s1` | - | R17 | 1174 |
| llm | `llm_g2_mirage_s2` | - | R19 | 1384 |

## 2. 全部 37 个决策/拦截节点触发频次对比

| 节点 (`node`) | 代码位置 | 含义 | 2局纯规则 | 2局LLM | 合计 | 状态 |
|---|---|---|---:|---:|---:|---|
| `begin_round_rule` | `CS2DGameCoach.cpp:CoachBeginRound` | 回合开始规则落地 | 84 | 72 | 156 | 已触发 |
| `think_rule_plan` | `CS2DGameCoach.cpp:CoachThink` | 事件驱动规则重算 | 453 | 401 | 854 | 已触发 |
| `rule_c4_drop_override` | `CS2DGameCoach.cpp:CoachThink` | C4掉落规则层覆盖 | 70 | 13 | 83 | 已触发 |
| `rotate_apply` | `CS2DGameCoach.cpp:CoachTryRotate` | 规则转点/补防生效 | 16 | 15 | 31 | 已触发 |
| `rotate_abort` | `CS2DGameCoach.cpp:CoachUpdate` | 转点中止撤回 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `branch_trigger` | `CS2DGameCoach.cpp:CoachUpdate` | 条件分支(hasBranch)触发 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `plan_renew` | `CS2DGameCoach.cpp:CoachUpdate` | 计划到期续期 | 168 | 275 | 443 | 已触发 |
| `silent_replan` | `CS2DGameCoach.cpp:CoachUpdate` | 沉默期重评估 | 18 | 1 | 19 | 已触发 |
| `heartbeat_enqueue` | `CS2DGameCoach.cpp:CoachUpdate` | 心跳事件入队 | 373 | 428 | 801 | 已触发 |
| `cap_calls_8` | `CS2DGameCoach.cpp:CoachUpdate` | 单回合8次上限拦截(原静默) | 124 | 101 | 225 | 已触发 |
| `block_tactical_order` | `CS2DGameCoach.cpp:CoachThink` | 战术锁定(tacticalOrderUntil)拦截(原静默) | 46 | 24 | 70 | 已触发 |
| `keep_soft_event` | `CS2DGameCoach.cpp:CoachThink` | 软事件保持计划 | 369 | 402 | 771 | 已触发 |
| `keep_sticky_llm` | `CS2DGameCoach.cpp:CoachThink` | LLM粘性保护拦截规则 | 0 | 149 | 149 | 已触发 |
| `lock_t_18s` | `CS2DGameCoach.cpp:CoachThink` | T方18秒主攻锁定 | 27 | 5 | 32 | 已触发 |
| `block_budget` | `CS2DGameCoach.cpp:CoachThink` | 变更预算/冷却拦截 | 125 | 18 | 143 | 已触发 |
| `sanitize_reshape` | `CS2DGameCoach.cpp:SanitizeCoachPlan` | 消毒器强改Default分兵 | 14 | 59 | 73 | 已触发 |
| `sanitize_ct_gamble_allow` | `CS2DGameCoach.cpp:SanitizeCoachPlan` | CT多风格策略赌点放行 | 0 | 14 | 14 | 已触发 |
| `llm_skip_pending` | `CS2DGameCoachAI.cpp:CoachTryLlm` | LLM在途跳过(原静默) | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_skip_event` | `CS2DGameCoachAI.cpp:CoachTryLlm` | LLM事件过滤跳过(原静默) | 0 | 233 | 233 | 已触发 |
| `llm_skip_round_start_only` | `CS2DGameCoachAI.cpp:CoachTryLlm` | 仅开局模式跳过 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_skip_plant_rule` | `CS2DGameCoachAI.cpp:CoachTryLlm` | 下包后交规则跳过LLM | 0 | 60 | 60 | 已触发 |
| `llm_request_sent` | `CS2DGameCoachAI.cpp:CoachTryLlm` | 发送LLM战术请求 | 0 | 108 | 108 | 已触发 |
| `llm_debrief_skip_compact` | `CS2DGameCoachAI.cpp:CoachTryDebrief` | 精简模式跳过复盘 | 0 | 72 | 72 | 已触发 |
| `llm_debrief_sent` | `CS2DGameCoachAI.cpp:CoachTryDebrief` | 发送复盘请求 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_debrief_recv` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | 收到复盘笔记 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_stale_gen` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM回包过期(gen)丢弃(原漏记CSV) | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_stale_state` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM回包状态已变丢弃 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_late` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM迟到且减员丢弃 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_empty` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM空回复丢弃 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_parse_invalid` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM解析/闭集拒绝 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_missing_plant_tpl` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM缺下包模板拒绝 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_noop_target` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM仅改target(no-op)丢弃 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_drop_inconsistent` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM槽位不自洽丢弃 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_halluc_cleaned` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | 开局无情报幻觉净化 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_advisory_only` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | 顾问模式记录不执行 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |
| `llm_applied` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM计划落地接管 | 0 | 108 | 108 | 已触发 |
| `llm_timeout` | `CS2DGameCoachAI.cpp:CoachDrainLlm` | LLM超时沿用规则 | 0 | 0 | 0 | ⚠️ **0次(未触发)** |

## 3. `RuleCoachCore` 内部 25 个分支触发频次（死代码实证）

| 规则分支 | 代码位置与含义 | 2局纯规则 | 2局LLM | 合计 | 状态 |
|---|---|---:|---:|---:|---|
| `post_plant_t_disadv` | L711 下包后T人数劣势守包 | 37 | 10 | 47 | 已触发 |
| `post_plant_t_even` | L716 下包后T均势/优势守包 | 67 | 116 | 183 | 已触发 |
| `post_plant_ct_rush` | L736 下包后CT强拆 | 3 | 5 | 8 | 已触发 |
| `post_plant_ct_normal` | L736 下包后CT常规回防 | 97 | 121 | 218 | 已触发 |
| `ev_bomb_planted_dead` | L760 BombPlanted分支(被L700拦截!) | 0 | 0 | 0 | ⚠️ **0次** |
| `ev_defuse_started_dead` | L785 DefuseStarted分支(被L700拦截!) | 0 | 0 | 0 | ⚠️ **0次** |
| `ev_manpower_up` | L827 减员后我方人数优势前压 | 84 | 14 | 98 | 已触发 |
| `ev_manpower_down` | L853 减员后我方人数劣势收缩 | 76 | 15 | 91 | 已触发 |
| `ev_manpower_even` | L873 减员后人数持平 | 28 | 6 | 34 | 已触发 |
| `ev_economy_low_save` | L882 EconomyLow保枪 | 0 | 0 | 0 | ⚠️ **0次** |
| `ev_time_low_t` | L892 TimeLow/残局20s T速推 | 19 | 19 | 38 | 已触发 |
| `ev_time_low_ct` | L892 TimeLow/残局20s CT收位 | 25 | 18 | 43 | 已触发 |
| `ev_match_point_t` | L943 MatchPoint T强攻 | 2 | 2 | 4 | 已触发 |
| `ev_match_point_ct` | L943 MatchPoint CT收位 | 2 | 2 | 4 | 已触发 |
| `ev_human_died` | L969 HumanDied(无人类玩家时死分支) | 13 | 5 | 18 | 已触发 |
| `round_start_broke_save` | L1026 开局经济崩溃保枪 | 2 | 6 | 8 | 已触发 |
| `t_score_default_mid` | L1185 T打分选中Default@MID | 18 | 26 | 44 | 已触发 |
| `t_score_rush` | L1216 T打分选中RushA/B | 8 | 4 | 12 | 已触发 |
| `t_score_split` | L1223 T打分选中SplitA/B | 16 | 38 | 54 | 已触发 |
| `t_score_fake` | L1233 T打分选中FakeThenOther | 0 | 0 | 0 | ⚠️ **0次** |
| `t_score_default_split` | L1249 T打分选中Default分兵 | 0 | 0 | 0 | ⚠️ **0次** |
| `ct_stack_a` | L1301 CT重防A | 11 | 8 | 19 | 已触发 |
| `ct_stack_b` | L1311 CT重防B | 5 | 18 | 23 | 已触发 |
| `ct_default_sniper_slow` | L1327 CT防多狙慢打 | 0 | 0 | 0 | ⚠️ **0次** |
| `ct_default` | L1321 CT常规分守 | 24 | 40 | 64 | 已触发 |

## 4. 规则教练 vs LLM 冲突实锤汇总

| 冲突类型 | 2局LLM 出现次数 |
|---|---:|
| `think_rule_plan(bomb_planted)` | 35 |
| `sanitize_clobber_llm(ct_repeat_gamble)` | 21 |
| `think_rule_plan(time_low)` | 20 |
| `rotate_apply(none)` | 13 |
| `sanitize_clobber_llm(t_repeat_side:A)` | 10 |
| `sanitize_clobber_llm(t_repeat_side:B)` | 8 |
| `think_rule_plan(match_point)` | 6 |
| `think_rule_plan(ally_down)` | 5 |
| `think_rule_plan(enemy_down)` | 5 |
| `think_rule_plan(human_died)` | 4 |
| `rule_c4_drop_override(time_low)` | 1 |
| `rule_c4_drop_override(ally_down)` | 1 |

### 消毒器 (`sanitize_reshape`) 改写来源明细

| 来源与原因 | 2局纯规则 | 2局LLM |
|---|---:|---:|
| `llm:ct_repeat_gamble` | 0 | 21 |
| `llm:t_repeat_side:A` | 0 | 10 |
| `llm:t_repeat_side:B` | 0 | 8 |
| `rule:ct_no_intel_stack` | 14 | 13 |
| `rule:ct_repeat_gamble` | 0 | 4 |
| `rule:t_default_oneside` | 0 | 1 |
| `rule:t_repeat_side:A` | 0 | 2 |

### LLM 跳过事件 (`llm_skip_event`) 明细

| 事件:原因 | 2局LLM 次数 |
|---|---:|
| `enemy_down:tactical_rule` | 75 |
| `ally_down:tactical_rule` | 59 |
| `defuse_started:defuse_rule` | 48 |
| `heartbeat:heartbeat_rule` | 36 |
| `human_died:tactical_rule` | 10 |
| `enemy_spotted:tactical_rule` | 5 |

### 典型冲突时间线样例（前 20 条）

| 对局 | 回合 | 时间 | 阵营 | 覆盖节点 | 事件 | 原计划 | 新计划 | 详情 |
|---|---:|---:|---|---|---|---|---|---|
| `llm_g1_dust2_s1` | R2 | 22.9s | CT | `think_rule_plan` | `human_died` | `llm:save->-(sticky=1)` | `rule:default->-` | `branch=ev_human_died` |
| `llm_g1_dust2_s1` | R2 | 36.7s | T | `think_rule_plan` | `bomb_planted` | `llm:rush_b->B(sticky=1)` | `rule:stack_a->A` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R3 | 24.0s | CT | `think_rule_plan` | `human_died` | `llm:default->-(sticky=1)` | `rule:default->-` | `branch=ev_human_died` |
| `llm_g1_dust2_s1` | R3 | 30.1s | T | `think_rule_plan` | `bomb_planted` | `llm:fake->B(sticky=1)` | `rule:stack_b->B` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R4 | 38.7s | T | `rotate_apply` | `none` | `llm:default->-(sticky=1)` | `rule:rotate_b->B` | `t_rotate;moved=2` |
| `llm_g1_dust2_s1` | R4 | 59.6s | CT | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:retake_a->A` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R5 | 32.7s | T | `think_rule_plan` | `bomb_planted` | `llm:fake->B(sticky=1)` | `rule:stack_b->B` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R5 | 32.7s | CT | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:retake_b->B` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R6 | 29.8s | T | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:stack_a->A` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R6 | 29.8s | CT | `think_rule_plan` | `bomb_planted` | `llm:stack_b->B(sticky=1)` | `rule:retake_a->A` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R7 | 25.6s | T | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:stack_b->B` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R7 | 25.6s | CT | `think_rule_plan` | `bomb_planted` | `llm:stack_a->A(sticky=1)` | `rule:retake_b->B` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R8 | 29.8s | T | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:stack_a->A` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R8 | 29.8s | CT | `think_rule_plan` | `bomb_planted` | `llm:stack_b->B(sticky=1)` | `rule:retake_a->A` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R9 | 25.1s | T | `think_rule_plan` | `bomb_planted` | `llm:default->-(sticky=1)` | `rule:stack_b->B` | `branch=post_plant_t_even` |
| `llm_g1_dust2_s1` | R9 | 25.1s | CT | `think_rule_plan` | `bomb_planted` | `llm:stack_a->A(sticky=1)` | `rule:retake_b->B` | `branch=post_plant_ct_normal` |
| `llm_g1_dust2_s1` | R10 | 22.6s | CT | `think_rule_plan` | `human_died` | `llm:default->-(sticky=1)` | `rule:default->-` | `branch=ev_human_died` |
| `llm_g1_dust2_s1` | R10 | 60.4s | T | `rule_c4_drop_override` | `time_low` | `llm:default->-(sticky=1)` | `rule:default->Ramp` | `t_recover` |
| `llm_g1_dust2_s1` | R10 | 60.4s | T | `think_rule_plan` | `time_low` | `llm:default->-(sticky=1)` | `rule:default->Ramp` | `branch=ev_time_low_t` |
| `llm_g1_dust2_s1` | R10 | 79.2s | T | `rule_c4_drop_override` | `ally_down` | `llm:default->-(sticky=1)` | `rule:default->Ramp` | `t_recover` |

## 5. 两轮修复与死代码清理收口记录

### 第一轮：3 处核心冲突 Bug 修复（已由 4 局实测验证）
1. `CS2DGameCombat.cpp`：`HumanDied` 仅发给 `victim.team`，不再错发给敌对阵营（`HumanDied` 覆盖 LLM 从 10 次降至 4 次，跨阵营误杀清零）。
2. `CS2DGameCoach.cpp`：`SanitizeCoachPlan` 中 `allowLlmGamble` 补齐 `PE_COACH_COMPACT_PROMPT` 环境变量判定（`sanitize_ct_gamble_allow` 从 0 → 14，`llm:ct_no_intel_stack` 从 44 → 0，CT `stack_a/b` 真实落地从 4 → 17）。
3. `CS2DGameCoach.cpp`：`silent_replan` 尊重 `st.stickyLlm`，沉默期到期仅续期保持执行（`silent_replan` 拍死 LLM 从 45 → 0）。

### 第二轮：死代码清理与状态一致性加固（净删约 180 行）
1. 删除 `CS2DGameCoach.cpp` `RuleCoachCore` 中 100% 不可达的 `BombPlanted` 与 `DefuseStarted` 分支（已被上方 `if (bombPlanted_)` 无条件提前返回吞掉）。
2. 删除 `CS2DGameCoachAI.cpp` / `CS2DGameCoach.cpp` / `CS2DSimulation.hpp` 中 0.5B 精简模式下永不触发的 `CoachTryDebrief` 及 `r.debrief` 消费路径。
3. 删除 `CS2DGameCoachAI.cpp` / `CS2DGameCoach.cpp` / `CS2DSimulation.hpp` 中历史遗留的 `PE_COACH_HYBRID` 顾问模式分支与 `TraceCoachAdvisory`。
4. 加固 `CS2DGameCoach.cpp` `branch_trigger` 分支触发时同步清零 `st.stickyLlm = false`，避免 `source="rule"` 与 `stickyLlm=true` 状态分裂。
