# -*- coding: utf-8 -*-
r"""
02b_build_v2_dataset.py —— 融合 V1（稳健）+ V2（激进/诡诈）并降采样平衡，产出 V2 训练集/验证集

策略：
1. 从 V1 的 data/distilled_raw.jsonl 中：
   - 保留所有非 default 精华样本（rush/stack/save/split/fake）
   - 对 default 样本适度降采样（控制「风格:稳健」总数约 ~1100 条），并在 digest 首行打上「风格:稳健」
2. 加载 V2 新蒸馏的 data/distilled_v2_styles.jsonl（「风格:激进」+「风格:诡诈」），全量清洗并纳入
3. 统一使用 v2_style=True 的极短 STUDENT_SYSTEM_PROMPT
4. 输出 data/train_v2.jsonl (90%) 和 data/val_v2.jsonl (10%)，打印详细风格×意图分布报告
"""

import argparse
import json
import random
import sys
from collections import Counter
from pathlib import Path
from typing import Any, Dict, List

from prompt_spec import build_student_system_prompt, validate_and_normalize_plan


def make_chat_row(rec: Dict[str, Any], norm: Dict[str, Any], style: str) -> Dict[str, Any]:
    digest = rec["digest"]
    if not digest.startswith("风格:"):
        digest = f"风格:{style}\n{digest}"
    sys_prompt = build_student_system_prompt(rec.get("map", "dust_2"), post_plant=False, v2_style=True)
    assistant_json = json.dumps(norm, ensure_ascii=False, separators=(",", ":"))
    return {
        "messages": [
            {"role": "system", "content": sys_prompt},
            {"role": "user", "content": digest},
            {"role": "assistant", "content": assistant_json},
        ],
        "meta": {
            "style": style,
            "map": rec.get("map", ""),
            "team": rec.get("team", ""),
            "intent": norm.get("intent", ""),
        },
    }


def load_valid(path: Path) -> List[Dict[str, Any]]:
    out = []
    if not path.is_file():
        return out
    with path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line.strip():
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if rec.get("status") != "ok" or not isinstance(rec.get("teacher_plan"), dict):
                continue
            ok, norm, _ = validate_and_normalize_plan(rec["teacher_plan"], rec)
            if not ok or norm is None:
                continue
            # 过滤 Eco 违规进攻
            if (
                not rec.get("post_plant")
                and rec.get("team") == "T"
                and "购买=Eco" in rec.get("digest", "")
                and norm.get("intent") in ("rush_a", "rush_b", "split_a", "split_b", "fake")
            ):
                continue
            rec["_norm"] = norm
            out.append(rec)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="构建 V2 多风格均衡训练/验证集")
    ap.add_argument("--v1-input", default="data/distilled_raw.jsonl")
    ap.add_argument("--v2-input", default="data/distilled_v2_styles.jsonl")
    ap.add_argument("--train-out", default="data/train_v2.jsonl")
    ap.add_argument("--val-out", default="data/val_v2.jsonl")
    ap.add_argument("--steady-default-cap", type=int, default=450, help="稳健风格最多保留多少条 default（降采样防坍缩）")
    ap.add_argument("--val-ratio", type=float, default=0.10)
    ap.add_argument("--seed", type=int, default=2026)
    args = ap.parse_args()

    rng = random.Random(args.seed)
    v1_rows = load_valid(Path(args.v1_input))
    v2_rows = load_valid(Path(args.v2_input))
    if not v2_rows:
        print(f"[错误] 找不到有效的 V2 风格数据 {args.v2_input}，请先运行 01b_distill_v2_styles.py", file=sys.stderr)
        return 1

    # 1) 处理 V1 -> 稳健风格（保留全部非 default + 降采样 default）
    v1_non_def = [r for r in v1_rows if r["_norm"]["intent"] != "default"]
    v1_def = [r for r in v1_rows if r["_norm"]["intent"] == "default"]
    rng.shuffle(v1_def)
    steady_keep = v1_non_def + v1_def[: args.steady_default_cap]

    final_rows: List[Dict[str, Any]] = []
    for r in steady_keep:
        final_rows.append(make_chat_row(r, r["_norm"], "稳健"))
    for r in v2_rows:
        final_rows.append(make_chat_row(r, r["_norm"], r.get("style", "激进")))

    rng.shuffle(final_rows)
    n_val = max(1, int(len(final_rows) * args.val_ratio))
    val_rows = final_rows[:n_val]
    train_rows = final_rows[n_val:]

    for path_str, rows in ((args.train_out, train_rows), (args.val_out, val_rows)):
        p = Path(path_str)
        p.parent.mkdir(parents=True, exist_ok=True)
        with p.open("w", encoding="utf-8") as fh:
            for r in rows:
                fh.write(json.dumps(r, ensure_ascii=False) + "\n")

    print("=== V2 多风格数据集体检报告 ===")
    print(f"总样本: {len(final_rows)} (训练集 {len(train_rows)} / 验证集 {len(val_rows)})")
    print("按风格分布:", dict(Counter(r["meta"]["style"] for r in final_rows)))
    for team in ("T", "CT"):
        sub = [r for r in final_rows if r["meta"]["team"] == team]
        c = Counter(r["meta"]["intent"] for r in sub)
        print(f"{team} ({len(sub)}条): " + ", ".join(f"{k}={v}({v/max(1,len(sub)):.1%})" for k, v in c.most_common()))
    for st in ("稳健", "激进", "诡诈"):
        sub = [r for r in final_rows if r["meta"]["style"] == st]
        c = Counter(r["meta"]["intent"] for r in sub)
        print(f"  [{st}] ({len(sub)}条): " + ", ".join(f"{k}={v}({v/max(1,len(sub)):.1%})" for k, v in c.most_common(6)))
    print(f"已写入: {args.train_out} 与 {args.val_out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
