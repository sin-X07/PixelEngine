# -*- coding: utf-8 -*-
"""
inspect_data.py —— 蒸馏数据集质量验收脚本

用法：
  .\.venv\Scripts\python.exe inspect_data.py
"""

import json
import random
import re
from collections import Counter
from pathlib import Path


def main() -> None:
    p = Path("data/distilled_raw.jsonl")
    if not p.is_file():
        p = Path("tools/coach_train/data/distilled_raw.jsonl")
    rows = [json.loads(l) for l in p.open(encoding="utf-8") if l.strip()]
    ok = [r for r in rows if r.get("status") == "ok" and isinstance(r.get("teacher_plan"), dict)]
    bad = [r for r in rows if r.get("status") != "ok"]

    print("=== 1. 总量与硬规则合格率 ===")
    print(f"总条数: {len(rows)} | 合格: {len(ok)} ({len(ok)/max(1,len(rows)):.1%}) | 拒收/失败: {len(bad)}")
    if bad:
        print("拒收原因分布:", dict(Counter(r.get("status") for r in bad).most_common(10)))

    print("\n=== 2. 分阵营意图分布（防止模式坍缩） ===")
    for team in ("T", "CT"):
        sub = [r for r in ok if r["team"] == team]
        c = Counter(r["teacher_plan"]["intent"] for r in sub)
        print(f"{team} ({len(sub)}条): " + ", ".join(f"{k}={v}({v/max(1,len(sub)):.1%})" for k, v in c.most_common()))

    print("\n=== 3. 老师 vs 规则分歧率 ===")
    diff = sum(
        1
        for r in ok
        if (r["teacher_plan"]["intent"], r["teacher_plan"]["target"])
        != (r["rule_plan"].get("intent"), r["rule_plan"].get("target"))
    )
    print(f"意图或目标与规则不同: {diff}/{len(ok)} ({diff/max(1,len(ok)):.1%})")

    print("\n=== 4. 关键战术纪律抽检 ===")
    save_req = [r for r in ok if r.get("save_required")]
    save_ok = sum(1 for r in save_req if r["teacher_plan"]["intent"] == "save")
    print(f"强制保枪局面遵守率: {save_ok}/{len(save_req)}")

    eco_t = [r for r in ok if r["team"] == "T" and "购买=Eco" in r["digest"]]
    eco_bad = sum(
        1
        for r in eco_t
        if r["teacher_plan"]["intent"] in ("rush_a", "rush_b", "split_a", "split_b", "fake")
    )
    print(f"T 购买=Eco 时违规发进攻(rush/split/fake): {eco_bad}/{len(eco_t)}")

    streak_rows = []
    streak_broken = 0
    for r in ok:
        m = re.search(r"近局: R\d+ (\w+)->([AB]) 负; R\d+ (\w+)->([AB]) 负", r["digest"])
        if m and m.group(1) == m.group(3) and m.group(2) == m.group(4):
            streak_rows.append(r)
            if r["teacher_plan"]["intent"] == m.group(1) and r["teacher_plan"]["target"] == m.group(2):
                streak_broken += 1
    print(f"连输2把同intent+target仍不换点: {streak_broken}/{len(streak_rows)}")

    print("\n=== 5. reason 播报质量 ===")
    reasons = [r["teacher_plan"]["reason"] for r in ok]
    rc = Counter(reasons)
    lens = [len(x) for x in reasons]
    print(
        f"长度: min={min(lens)} avg={sum(lens)/len(lens):.1f} max={max(lens)} "
        f"| 唯一播报句数: {len(rc)}/{len(reasons)} ({len(rc)/len(reasons):.1%})"
    )
    print("最高频 Top5 播报:", rc.most_common(5))

    print("\n=== 6. 随机抽样 6 条人工验收 ===")
    rng = random.Random(2026)
    samples = []
    for cond in [
        lambda r: r["team"] == "T" and r["event"] == "RoundStart",
        lambda r: r["team"] == "CT" and r["event"] == "RoundStart",
        lambda r: r["team"] == "T" and r["event"] == "TimeLow",
        lambda r: r["team"] == "CT" and r["event"] == "MatchPoint",
        lambda r: r["team"] == "T" and "购买=Eco" in r["digest"],
        lambda r: r["team"] == "T" and r["teacher_plan"]["intent"] in ("split_a", "split_b", "fake"),
    ]:
        pool = [r for r in ok if cond(r)]
        if pool:
            samples.append(rng.choice(pool))

    for i, r in enumerate(samples, 1):
        print(f"\n--- 抽样 #{i} [{r['map']} | {r['team']} | {r['event']}] ---")
        print("局面摘要:\n  " + r["digest"].replace("\n", "\n  "))
        print("规则答案:", r["rule_plan"])
        print("老师答案:", r["teacher_plan"])


if __name__ == "__main__":
    main()
