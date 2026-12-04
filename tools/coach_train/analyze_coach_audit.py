#!/usr/bin/env python3
"""汇总 4 局教练审计日志（2 局纯规则 + 2 局 LLM），分析节点频次、冲突与死代码。"""
from __future__ import annotations

import collections
import csv
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
AUDIT_ROOT = ROOT / "build-evidence" / "coach-audit"

ALL_NODES = [
    # 规则教练 / CoachUpdate / CoachThink
    ("begin_round_rule", "CS2DGameCoach.cpp:CoachBeginRound", "回合开始规则落地"),
    ("think_rule_plan", "CS2DGameCoach.cpp:CoachThink", "事件驱动规则重算"),
    ("rule_c4_drop_override", "CS2DGameCoach.cpp:CoachThink", "C4掉落规则层覆盖"),
    ("rotate_apply", "CS2DGameCoach.cpp:CoachTryRotate", "规则转点/补防生效"),
    ("rotate_abort", "CS2DGameCoach.cpp:CoachUpdate", "转点中止撤回"),
    ("branch_trigger", "CS2DGameCoach.cpp:CoachUpdate", "条件分支(hasBranch)触发"),
    ("plan_renew", "CS2DGameCoach.cpp:CoachUpdate", "计划到期续期"),
    ("silent_replan", "CS2DGameCoach.cpp:CoachUpdate", "沉默期重评估"),
    ("heartbeat_enqueue", "CS2DGameCoach.cpp:CoachUpdate", "心跳事件入队"),
    ("cap_calls_8", "CS2DGameCoach.cpp:CoachUpdate", "单回合8次上限拦截(原静默)"),
    ("block_tactical_order", "CS2DGameCoach.cpp:CoachThink", "战术锁定(tacticalOrderUntil)拦截(原静默)"),
    ("keep_soft_event", "CS2DGameCoach.cpp:CoachThink", "软事件保持计划"),
    ("keep_sticky_llm", "CS2DGameCoach.cpp:CoachThink", "LLM粘性保护拦截规则"),
    ("lock_t_18s", "CS2DGameCoach.cpp:CoachThink", "T方18秒主攻锁定"),
    ("block_budget", "CS2DGameCoach.cpp:CoachThink", "变更预算/冷却拦截"),
    ("sanitize_reshape", "CS2DGameCoach.cpp:SanitizeCoachPlan", "消毒器强改Default分兵"),
    ("sanitize_ct_gamble_allow", "CS2DGameCoach.cpp:SanitizeCoachPlan", "CT多风格策略赌点放行"),
    # LLM 请求与回包
    ("llm_skip_pending", "CS2DGameCoachAI.cpp:CoachTryLlm", "LLM在途跳过(原静默)"),
    ("llm_skip_event", "CS2DGameCoachAI.cpp:CoachTryLlm", "LLM事件过滤跳过(原静默)"),
    ("llm_skip_round_start_only", "CS2DGameCoachAI.cpp:CoachTryLlm", "仅开局模式跳过"),
    ("llm_skip_plant_rule", "CS2DGameCoachAI.cpp:CoachTryLlm", "下包后交规则跳过LLM"),
    ("llm_request_sent", "CS2DGameCoachAI.cpp:CoachTryLlm", "发送LLM战术请求"),
    ("llm_debrief_skip_compact", "CS2DGameCoachAI.cpp:CoachTryDebrief", "精简模式跳过复盘"),
    ("llm_debrief_sent", "CS2DGameCoachAI.cpp:CoachTryDebrief", "发送复盘请求"),
    ("llm_debrief_recv", "CS2DGameCoachAI.cpp:CoachDrainLlm", "收到复盘笔记"),
    ("llm_drop_stale_gen", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM回包过期(gen)丢弃(原漏记CSV)"),
    ("llm_drop_stale_state", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM回包状态已变丢弃"),
    ("llm_drop_late", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM迟到且减员丢弃"),
    ("llm_drop_empty", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM空回复丢弃"),
    ("llm_drop_parse_invalid", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM解析/闭集拒绝"),
    ("llm_drop_missing_plant_tpl", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM缺下包模板拒绝"),
    ("llm_drop_noop_target", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM仅改target(no-op)丢弃"),
    ("llm_drop_inconsistent", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM槽位不自洽丢弃"),
    ("llm_halluc_cleaned", "CS2DGameCoachAI.cpp:CoachDrainLlm", "开局无情报幻觉净化"),
    ("llm_advisory_only", "CS2DGameCoachAI.cpp:CoachDrainLlm", "顾问模式记录不执行"),
    ("llm_applied", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM计划落地接管"),
    ("llm_timeout", "CS2DGameCoachAI.cpp:CoachDrainLlm", "LLM超时沿用规则"),
]

ALL_RULE_BRANCHES = [
    ("post_plant_t_disadv", "L711 下包后T人数劣势守包"),
    ("post_plant_t_even", "L716 下包后T均势/优势守包"),
    ("post_plant_ct_rush", "L736 下包后CT强拆"),
    ("post_plant_ct_normal", "L736 下包后CT常规回防"),
    ("ev_bomb_planted_dead", "L760 BombPlanted分支(被L700拦截!)"),
    ("ev_defuse_started_dead", "L785 DefuseStarted分支(被L700拦截!)"),
    ("ev_manpower_up", "L827 减员后我方人数优势前压"),
    ("ev_manpower_down", "L853 减员后我方人数劣势收缩"),
    ("ev_manpower_even", "L873 减员后人数持平"),
    ("ev_economy_low_save", "L882 EconomyLow保枪"),
    ("ev_time_low_t", "L892 TimeLow/残局20s T速推"),
    ("ev_time_low_ct", "L892 TimeLow/残局20s CT收位"),
    ("ev_match_point_t", "L943 MatchPoint T强攻"),
    ("ev_match_point_ct", "L943 MatchPoint CT收位"),
    ("ev_human_died", "L969 HumanDied(无人类玩家时死分支)"),
    ("round_start_broke_save", "L1026 开局经济崩溃保枪"),
    ("t_score_default_mid", "L1185 T打分选中Default@MID"),
    ("t_score_rush", "L1216 T打分选中RushA/B"),
    ("t_score_split", "L1223 T打分选中SplitA/B"),
    ("t_score_fake", "L1233 T打分选中FakeThenOther"),
    ("t_score_default_split", "L1249 T打分选中Default分兵"),
    ("ct_stack_a", "L1301 CT重防A"),
    ("ct_stack_b", "L1311 CT重防B"),
    ("ct_default_sniper_slow", "L1327 CT防多狙慢打"),
    ("ct_default", "L1321 CT常规分守"),
]


def load_jsonl(path: pathlib.Path) -> list[dict]:
    rows = []
    if not path.exists():
        return rows
    with path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError:
                pass
    return rows


def parse_match_summary(stdout_path: pathlib.Path) -> dict:
    info = {"rounds": 0, "score_t": 0, "score_ct": 0, "winner": "?"}
    if not stdout_path.exists():
        return info
    txt = stdout_path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"score\s+T=(\d+)\s+CT=(\d+)\s+winner=(\w+)\s+rounds=(\d+)", txt)
    if m:
        info["score_t"] = int(m.group(1))
        info["score_ct"] = int(m.group(2))
        info["winner"] = m.group(3)
        info["rounds"] = int(m.group(4))
        return info
    m2 = re.search(r"score=(\d+):(\d+)", txt)
    if m2:
        info["score_t"] = int(m2.group(1))
        info["score_ct"] = int(m2.group(2))
        info["rounds"] = info["score_t"] + info["score_ct"]
    return info


def main() -> None:
    groups = {
        "rule": sorted((AUDIT_ROOT / "rule").glob("*.audit.jsonl")),
        "llm": sorted((AUDIT_ROOT / "llm").glob("*.audit.jsonl")),
    }
    print(f"Found rule audit files: {[p.name for p in groups['rule']]}")
    print(f"Found llm  audit files: {[p.name for p in groups['llm']]}")

    node_counts = {"rule": collections.Counter(), "llm": collections.Counter()}
    branch_counts = {"rule": collections.Counter(), "llm": collections.Counter()}
    conflicts = {"rule": collections.Counter(), "llm": collections.Counter()}
    conflict_examples: list[dict] = []
    sanitize_by_src = {"rule": collections.Counter(), "llm": collections.Counter()}
    skip_event_detail = collections.Counter()
    budget_detail = {"rule": collections.Counter(), "llm": collections.Counter()}
    per_game = []

    for mode in ("rule", "llm"):
        for p in groups[mode]:
            rows = load_jsonl(p)
            std_path = p.with_name(p.name.replace(".audit.jsonl", ".stdout.log"))
            summary = parse_match_summary(std_path)
            max_r = max((r.get("round", 0) for r in rows), default=0)
            per_game.append({
                "mode": mode,
                "name": p.name.replace(".audit.jsonl", ""),
                "events": len(rows),
                "max_round": max_r,
                "score_t": summary["score_t"],
                "score_ct": summary["score_ct"],
            })
            for r in rows:
                node = r.get("node", "")
                detail = r.get("detail", "")
                node_counts[mode][node] += 1

                # 提取 RuleCoachCore 分支
                m = re.search(r"branch=([a-zA-Z0-9_]+)", detail)
                if m:
                    branch_counts[mode][m.group(1)] += 1

                if node == "llm_skip_event":
                    skip_event_detail[f"{r.get('event','')}:{detail}"] += 1
                if node == "block_budget":
                    budget_detail[mode][detail] += 1
                if node == "sanitize_reshape":
                    sanitize_by_src[mode][f"{r.get('prev_src','')}:{detail}"] += 1

                # 冲突检测
                prev_src = r.get("prev_src", "")
                prev_sticky = bool(r.get("prev_sticky", False))
                new_src = r.get("new_src", "")
                if prev_src == "llm" and new_src == "rule" and node in (
                    "think_rule_plan", "rotate_apply", "rotate_abort",
                    "branch_trigger", "silent_replan", "rule_c4_drop_override"
                ):
                    key = f"{node}({r.get('event','') or 'timer'})"
                    conflicts[mode][key] += 1
                    if len(conflict_examples) < 25:
                        conflict_examples.append({
                            "game": p.name.replace(".audit.jsonl", ""),
                            "round": r.get("round"),
                            "elapsed_s": round(float(r.get("elapsed_s", 0.0)), 1),
                            "team": r.get("team"),
                            "node": node,
                            "event": r.get("event"),
                            "prev": f"{prev_src}:{r.get('prev_intent')}->{r.get('prev_target') or '-'}(sticky={int(prev_sticky)})",
                            "new": f"{new_src}:{r.get('new_intent')}->{r.get('new_target') or '-'}",
                            "detail": detail,
                        })
                if "llm_inflight_gen_bumped=1" in detail:
                    conflicts[mode][f"inflight_gen_bumped_by_{node}"] += 1
                if node == "llm_drop_stale_gen":
                    conflicts[mode]["llm_drop_stale_gen"] += 1
                if node == "sanitize_reshape" and prev_src == "llm":
                    conflicts[mode][f"sanitize_clobber_llm({detail})"] += 1

    # 输出 Markdown 报告到 stdout 和 docs/coach-audit-4games.md
    lines: list[str] = []
    lines.append("# 教练系统全量决策审计报告（2 局纯规则 vs 2 局 LLM）\n")
    lines.append("## 1. 4 局对局概览\n")
    lines.append("| 模式 | 对局文件 | 最终比分 (T:CT) | 最大回合 | 审计事件总数 |")
    lines.append("|---|---|---:|---:|---:|")
    for g in per_game:
        score = f"{g['score_t']}:{g['score_ct']}" if (g['score_t'] or g['score_ct']) else "-"
        lines.append(f"| {g['mode']} | `{g['name']}` | {score} | R{g['max_round']} | {g['events']} |")

    lines.append("\n## 2. 全部 37 个决策/拦截节点触发频次对比\n")
    lines.append("| 节点 (`node`) | 代码位置 | 含义 | 2局纯规则 | 2局LLM | 合计 | 状态 |")
    lines.append("|---|---|---|---:|---:|---:|---|")
    zero_nodes = []
    for node, loc, desc in ALL_NODES:
        rc = node_counts["rule"][node]
        lc = node_counts["llm"][node]
        tot = rc + lc
        status = "⚠️ **0次(未触发)**" if tot == 0 else "已触发"
        if tot == 0:
            zero_nodes.append((node, loc, desc))
        lines.append(f"| `{node}` | `{loc}` | {desc} | {rc} | {lc} | {tot} | {status} |")

    lines.append("\n## 3. `RuleCoachCore` 内部 25 个分支触发频次（死代码实证）\n")
    lines.append("| 规则分支 | 代码位置与含义 | 2局纯规则 | 2局LLM | 合计 | 状态 |")
    lines.append("|---|---|---:|---:|---:|---|")
    zero_branches = []
    for br, desc in ALL_RULE_BRANCHES:
        rc = branch_counts["rule"][br]
        lc = branch_counts["llm"][br]
        tot = rc + lc
        status = "⚠️ **0次**" if tot == 0 else "已触发"
        if tot == 0:
            zero_branches.append((br, desc))
        lines.append(f"| `{br}` | {desc} | {rc} | {lc} | {tot} | {status} |")

    lines.append("\n## 4. 规则教练 vs LLM 冲突实锤汇总\n")
    lines.append("| 冲突类型 | 2局LLM 出现次数 |")
    lines.append("|---|---:|")
    for k, v in conflicts["llm"].most_common():
        lines.append(f"| `{k}` | {v} |")

    lines.append("\n### 消毒器 (`sanitize_reshape`) 改写来源明细\n")
    lines.append("| 来源与原因 | 2局纯规则 | 2局LLM |")
    lines.append("|---|---:|---:|")
    all_san = sorted(set(sanitize_by_src["rule"].keys()) | set(sanitize_by_src["llm"].keys()))
    for k in all_san:
        lines.append(f"| `{k}` | {sanitize_by_src['rule'][k]} | {sanitize_by_src['llm'][k]} |")

    lines.append("\n### LLM 跳过事件 (`llm_skip_event`) 明细\n")
    lines.append("| 事件:原因 | 2局LLM 次数 |")
    lines.append("|---|---:|")
    for k, v in skip_event_detail.most_common():
        lines.append(f"| `{k}` | {v} |")

    lines.append("\n### 典型冲突时间线样例（前 20 条）\n")
    lines.append("| 对局 | 回合 | 时间 | 阵营 | 覆盖节点 | 事件 | 原计划 | 新计划 | 详情 |")
    lines.append("|---|---:|---:|---|---|---|---|---|---|")
    for ex in conflict_examples[:20]:
        lines.append(
            f"| `{ex['game']}` | R{ex['round']} | {ex['elapsed_s']}s | {ex['team']} | "
            f"`{ex['node']}` | `{ex['event']}` | `{ex['prev']}` | `{ex['new']}` | `{ex['detail']}` |"
        )

    out_md = ROOT / "docs" / "coach-audit-4games.md"
    out_md.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"\nReport written to: {out_md}")
    print(f"Zero-hit nodes ({len(zero_nodes)}): {[x[0] for x in zero_nodes]}")
    print(f"Zero-hit RuleCoachCore branches ({len(zero_branches)}): {[x[0] for x in zero_branches]}")
    print(f"LLM conflict summary: {dict(conflicts['llm'])}")


if __name__ == "__main__":
    main()
