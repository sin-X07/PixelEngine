# -*- coding: utf-8 -*-
"""
02_clean_and_split.py —— 清洗蒸馏数据并生成 0.5B 专用 ChatML 训练集 / 验证集

做的事情：
1. 读取 data/distilled_raw.jsonl，二次校验每条老师答案（100% 符合 C++ ParseCoachPlan 硬规则）
2. 剥离 11KB 长手册，统一替换为极短的 STUDENT_SYSTEM_PROMPT（~150 字）
3. 输出标准 ChatML 格式的 data/train.jsonl (90%) 和 data/val.jsonl (10%)
4. 打印数据体检报告（总数、按地图/阵营/意图分布）
"""

import argparse
import json
import random
import sys
from collections import Counter
from pathlib import Path

from prompt_spec import build_student_system_prompt, validate_and_normalize_plan


def main() -> int:
    ap = argparse.ArgumentParser(description="清洗并切分 0.5B 训练/验证集")
    ap.add_argument("--input", default="data/distilled_raw.jsonl")
    ap.add_argument("--train-out", default="data/train.jsonl")
    ap.add_argument("--val-out", default="data/val.jsonl")
    ap.add_argument("--val-ratio", type=float, default=0.10)
    ap.add_argument("--seed", type=int, default=42)
    args = ap.parse_args()

    in_path = Path(args.input)
    if not in_path.is_file():
        print(f"[错误] 找不到 {in_path}，请先跑 01_distill_teacher.py", file=sys.stderr)
        return 1

    clean_rows = []
    drop_reasons = Counter()
    by_map = Counter()
    by_team = Counter()
    by_intent = Counter()

    with in_path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                drop_reasons["json_corrupt"] += 1
                continue
            if rec.get("status") != "ok" or not isinstance(rec.get("teacher_plan"), dict):
                drop_reasons[str(rec.get("status", "unknown"))] += 1
                continue

            ok, norm, err = validate_and_normalize_plan(rec["teacher_plan"], rec)
            if not ok or norm is None:
                drop_reasons[err] += 1
                continue

            # 战术纪律兜底：T 处于购买=Eco 且未下包时，过滤违规 rush/split/fake
            if (
                not rec.get("post_plant")
                and rec.get("team") == "T"
                and "购买=Eco" in rec.get("digest", "")
                and norm.get("intent") in ("rush_a", "rush_b", "split_a", "split_b", "fake")
            ):
                drop_reasons["eco_attack_violation"] += 1
                continue

            sys_prompt = build_student_system_prompt(
                rec.get("map", "dust_2"),
                post_plant=bool(rec.get("post_plant", False)),
            )
            assistant_json = json.dumps(norm, ensure_ascii=False, separators=(",", ":"))
            clean_rows.append(
                {
                    "messages": [
                        {"role": "system", "content": sys_prompt},
                        {"role": "user", "content": rec["digest"]},
                        {"role": "assistant", "content": assistant_json},
                    ],
                    "meta": {
                        "map": rec.get("map", ""),
                        "team": rec.get("team", ""),
                        "post_plant": bool(rec.get("post_plant", False)),
                    },
                }
            )
            by_map[rec.get("map", "")] += 1
            by_team[rec.get("team", "")] += 1
            by_intent[norm.get("intent", "post_plant")] += 1

    if not clean_rows:
        print("[错误] 没有通过校验的有效样本！", file=sys.stderr)
        print("过滤统计:", dict(drop_reasons))
        return 1

    rng = random.Random(args.seed)
    rng.shuffle(clean_rows)
    n_val = max(1, int(len(clean_rows) * args.val_ratio))
    val_rows = clean_rows[:n_val]
    train_rows = clean_rows[n_val:]

    for path_str, rows in ((args.train_out, train_rows), (args.val_out, val_rows)):
        p = Path(path_str)
        p.parent.mkdir(parents=True, exist_ok=True)
        with p.open("w", encoding="utf-8") as fh:
            for r in rows:
                fh.write(json.dumps(r, ensure_ascii=False) + "\n")

    print("=== 数据体检报告 ===")
    print(f"有效样本总数: {len(clean_rows)}  (训练集 {len(train_rows)} / 验证集 {len(val_rows)})")
    if drop_reasons:
        print(f"过滤丢弃统计: {dict(drop_reasons)}")
    print(f"按地图分布:   {dict(by_map)}")
    print(f"按阵营分布:   {dict(by_team)}")
    print(f"按意图分布:   {dict(by_intent.most_common())}")
    print(f"已写入: {args.train_out} 与 {args.val_out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
