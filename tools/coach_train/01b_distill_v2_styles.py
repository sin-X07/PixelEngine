# -*- coding: utf-8 -*-
r"""
01b_distill_v2_styles.py —— V2 多风格 + 非常规战术定向补蒸馏脚本

为什么做 V2：
- V1 蒸馏中老师过于保守（default 占 70%，split/fake 合计 <1%），导致对局缺乏非常规博弈感。
- V2 保留 V1 的精华作为「风格:稳健」，本脚本专门定向蒸馏「风格:激进」与「风格:诡诈」两类高博弈人格，
  解除“开局必须 default”的保守封印，让 0.5B 学会：
  * 风格:激进 -> 高频 rush_a/b、split_a/b 提速抓 timing，CT 敢重防 stack_a/b 打反清
  * 风格:诡诈 -> 高频 fake 假打骗回防、split 双向拉扯、反习惯偷点/赌点、带骚气中文播报

用法（PowerShell）：
  $env:TEACHER_API_KEY="sk-你的key"
  $env:TEACHER_BASE_URL="https://api.deepseek.com/v1"
  $env:TEACHER_MODEL="deepseek-chat"
  .\.venv\Scripts\python.exe 01b_distill_v2_styles.py --per-style 900 --workers 8
"""

import argparse
import concurrent.futures
import hashlib
import json
import os
import random
import re
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any, Dict, List, Optional, Set, Tuple

from prompt_spec import load_full_playbook, validate_and_normalize_plan


STYLE_INSTRUCTIONS = {
    "激进": (
        "你的指挥风格是【激进（CIS/巴西莽夫快攻风格）】。\n"
        "核心理念：以快打慢、敢打敢拼、用提速与人数优势直接撕开防线，绝不拖泥带水！\n"
        "- T 侧（除非强制 save 或购买=Eco）：**尽量不要选 default**！优先在 rush_a / rush_b / split_a / split_b 中做果断选择：\n"
        "  * 满起/道具足/敌分布偏向某侧时，优先 split_a 或 split_b 多路夹击薄弱侧；\n"
        "  * 强起/手枪局/人数占优/敌穷时，果断 rush_a 或 rush_b 一波提速冲点；\n"
        "  * 若允许 rotate_a/rotate_b 且当前侧重防，果断高速转点。\n"
        "- CT 侧（除非强制 save）：**敢赌点、敢抓对面习惯**！近局对面主攻哪侧或敌分布偏高，果断 stack_a 或 stack_b 集结重防反清，只有完全无任何情报且需稳守时才用 default。\n"
        "- reason 播报要有血性、简短果断（8~20 字），例如：「满起有烟闪，中路夹B直接撕开」「对面爱打A，全员重防A抓反清」。"
    ),
    "诡诈": (
        "你的指挥风格是【诡诈（老谋深算心理博弈大师）】。\n"
        "核心理念：出其不意、声东击西、专打非常规心理战，让对手完全猜不透！\n"
        "- T 侧（除非强制 save 或购买=Eco）：**尽量不要选平庸的 default**！优先打出高欺骗性战术：\n"
        "  * 只要允许列表含 fake，在半起/满起/对手刚防住一侧/连胜想变阵时，**大胆选用 fake**（假打骗回防再转另一侧）！\n"
        "  * 道具足或敌方单侧热力高时，优先用 split_a / split_b 双向拉扯夹击；\n"
        "  * 偶尔在对手以为你会慢打时突然 rush_a / rush_b 偷袭冷门包点。\n"
        "- CT 侧（除非强制 save）：擅长读对手心理，预判对手换点或连败反打，大胆用 stack_a / stack_b 设伏赌点，或用慢节奏 default 放点打回防。\n"
        "- reason 播报要有老谋深算的心理博弈味（8~20 字），例如：「假打A骗出回防，主力直接转B」「连赢两把B，反手夹A打他措手不及」。"
    ),
}


def build_v2_teacher_prompt(map_id: str, playbook_id: str, style: str) -> str:
    playbook = load_full_playbook(playbook_id or map_id)
    style_guide = STYLE_INSTRUCTIONS[style]
    return (
        f"你是 CS2D 爆破模式冠军战队主教练，当前地图：{map_id}。\n"
        f"{style_guide}\n\n"
        "硬性规则（必须 100% 遵守）：\n"
        "1) intent 必须严格从 user 的「允许:intent=...」中选取。\n"
        "2) target 必须与 intent 自洽（*_a 配 \"A\"，*_b 配 \"B\"，save 配 \"\"，fake 可配目标侧 \"A\"/\"B\" 或 \"\"，default 配 A/B/MID/\"\"）。\n"
        "3) 购买=Eco 且未强制 save 时，T 禁止 rush/split/fake，改用 default 偷枪保经济。\n"
        "4) 忽略战术手册中「开局前20秒偏default」的保守建议，优先体现你的【指挥风格】制造博弈不确定性！\n"
        "5) 省略 slots 字段，严格只输出单个 JSON 对象，不要代码块或解释：\n"
        '{"intent":"...","target":"...","tempo":"slow|normal|fast","ttl_s":14,"reason":"20字内中文播报"}\n\n'
        f"【地图与规则参考】\n{playbook}"
    )


def sample_uid(sample: Dict[str, Any], style: str) -> str:
    key = f"{style}|{sample.get('map','')}|{sample.get('team','')}|{sample.get('event','')}|{sample.get('digest','')}"
    return hashlib.sha1(key.encode("utf-8")).hexdigest()[:16]


def extract_json_object(text: str) -> Optional[Dict[str, Any]]:
    m = re.search(r"\{.*\}", text.strip(), re.DOTALL)
    if not m:
        return None
    try:
        return json.loads(m.group(0))
    except json.JSONDecodeError:
        return None


def call_api(
    base_url: str,
    api_key: str,
    model: str,
    system_prompt: str,
    user_prompt: str,
    temperature: float = 0.65,
    timeout: int = 60,
) -> Tuple[Optional[str], Optional[str]]:
    url = base_url.rstrip("/") + "/chat/completions"
    payload = {
        "model": model,
        "messages": [
            {"role": "system", "content": system_prompt},
            {"role": "user", "content": user_prompt},
        ],
        "temperature": temperature,
        "max_tokens": 180,
        "response_format": {"type": "json_object"},
    }
    data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        headers={"Content-Type": "application/json", "Authorization": f"Bearer {api_key}"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            body = json.loads(resp.read().decode("utf-8"))
            return body["choices"][0]["message"]["content"], None
    except urllib.error.HTTPError as e:
        return None, f"HTTP {e.code}: {e.read().decode('utf-8', errors='replace')[:200]}"
    except Exception as e:
        return None, str(e)


def main() -> int:
    ap = argparse.ArgumentParser(description="V2 多风格非常规战术定向蒸馏")
    ap.add_argument("--input", default="data/raw_prompts.jsonl")
    ap.add_argument("--output", default="data/distilled_v2_styles.jsonl")
    ap.add_argument("--base-url", default=os.environ.get("TEACHER_BASE_URL", "https://api.deepseek.com/v1"))
    ap.add_argument("--api-key", default=os.environ.get("TEACHER_API_KEY", ""))
    ap.add_argument("--model", default=os.environ.get("TEACHER_MODEL", "deepseek-chat"))
    ap.add_argument("--per-style", type=int, default=900, help="每种新风格(激进/诡诈)蒸馏多少条，总计 2*per_style")
    ap.add_argument("--workers", type=int, default=8)
    ap.add_argument("--seed", type=int, default=2026)
    args = ap.parse_args()

    if not args.api_key:
        print("[错误] 请先设置环境变量 TEACHER_API_KEY！", file=sys.stderr)
        return 1

    in_path = Path(args.input)
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    # 加载所有下包前、非强制 save、非 Eco 局（最有战术博弈空间的局面）
    pool: List[Dict[str, Any]] = []
    seen_digests: Set[str] = set()
    with in_path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line.strip():
                continue
            try:
                s = json.loads(line)
            except json.JSONDecodeError:
                continue
            if s.get("post_plant") or s.get("save_required"):
                continue
            if "购买=Eco" in s.get("digest", ""):
                continue
            dkey = f"{s.get('map')}|{s.get('team')}|{s.get('digest')}"
            if dkey in seen_digests:
                continue
            seen_digests.add(dkey)
            pool.append(s)

    rng = random.Random(args.seed)
    rng.shuffle(pool)

    # 构造 (style, sample) 任务列表：每种风格按地图×阵营均衡抽样
    tasks: List[Tuple[str, Dict[str, Any], str]] = []
    for style in ("激进", "诡诈"):
        rng.shuffle(pool)
        by_bucket: Dict[Tuple[str, str], List[Dict[str, Any]]] = {}
        for s in pool:
            by_bucket.setdefault((s.get("map", ""), s.get("team", "")), []).append(s)
        chosen: List[Dict[str, Any]] = []
        per_b = max(1, args.per_style // max(1, len(by_bucket)))
        left: List[Dict[str, Any]] = []
        for rows in by_bucket.values():
            chosen.extend(rows[:per_b])
            left.extend(rows[per_b:])
        if len(chosen) < args.per_style:
            rng.shuffle(left)
            chosen.extend(left[: args.per_style - len(chosen)])
        for s in chosen[: args.per_style]:
            tasks.append((style, s, sample_uid(s, style)))

    done_uids: Set[str] = set()
    if out_path.is_file():
        with out_path.open("r", encoding="utf-8", errors="replace") as f:
            for line in f:
                try:
                    rec = json.loads(line)
                    if rec.get("uid"):
                        done_uids.add(rec["uid"])
                except json.JSONDecodeError:
                    pass

    todo = [t for t in tasks if t[2] not in done_uids]
    print(f"[V2蒸馏] 总计划 {len(tasks)} 条（激进/诡诈各 {args.per_style}），已完成 {len(done_uids)}，待跑 {len(todo)} 条")
    if not todo:
        print("全部已完成！")
        return 0

    sys_cache: Dict[Tuple[str, str, str], str] = {}
    for style, s, _ in todo:
        k = (s.get("map", ""), s.get("playbook", ""), style)
        if k not in sys_cache:
            sys_cache[k] = build_v2_teacher_prompt(k[0], k[1], style)

    lock = threading.Lock()
    stats = {"ok": 0, "invalid": 0, "api_err": 0, "done": 0}
    t0 = time.time()

    def run_one(item: Tuple[str, Dict[str, Any], str]) -> None:
        style, s, uid = item
        sys_p = sys_cache[(s.get("map", ""), s.get("playbook", ""), style)]
        styled_digest = f"风格:{style}\n{s['digest']}"

        best_norm = None
        last_err = ""
        raw_reply = ""
        for attempt in range(2):
            raw, err = call_api(
                args.base_url,
                args.api_key,
                args.model,
                sys_p,
                styled_digest,
                temperature=0.65 if attempt == 0 else 0.2,
            )
            if err:
                last_err = err
                time.sleep(1.5 * (attempt + 1))
                continue
            raw_reply = raw or ""
            parsed = extract_json_object(raw_reply)
            if parsed is None:
                last_err = "json_parse_failed"
                continue
            ok, norm, reason = validate_and_normalize_plan(parsed, s)
            if ok and norm is not None:
                best_norm = norm
                last_err = "ok"
                break
            last_err = reason

        rec = {
            "uid": uid,
            "style": style,
            "map": s.get("map", ""),
            "team": s.get("team", ""),
            "round": s.get("round", 0),
            "event": s.get("event", ""),
            "post_plant": False,
            "save_required": False,
            "allow_intents": s.get("allow_intents", []),
            "allow_targets": s.get("allow_targets", []),
            "digest": styled_digest,
            "rule_plan": s.get("rule_plan", {}),
            "teacher_model": args.model,
            "teacher_plan": best_norm,
            "teacher_raw": raw_reply if best_norm is None else "",
            "status": "ok" if best_norm is not None else last_err,
        }
        with lock:
            with out_path.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps(rec, ensure_ascii=False) + "\n")
            stats["done"] += 1
            if best_norm is not None:
                stats["ok"] += 1
            elif last_err.startswith("HTTP") or "timed out" in last_err:
                stats["api_err"] += 1
            else:
                stats["invalid"] += 1

            if stats["done"] % 25 == 0 or stats["done"] == len(todo):
                el = time.time() - t0
                rate = stats["done"] / max(0.1, el)
                eta = (len(todo) - stats["done"]) / max(0.01, rate)
                print(
                    f"  进度 {stats['done']}/{len(todo)} | 合格 {stats['ok']} | 拒收 {stats['invalid']} "
                    f"| API错 {stats['api_err']} | {rate:.1f}/s | 预计剩余 {eta/60:.1f} 分钟",
                    flush=True,
                )

    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as pool_exec:
        futs = [pool_exec.submit(run_one, it) for it in todo]
        for f in concurrent.futures.as_completed(futs):
            f.result()

    print(f"[V2蒸馏完成] 输出: {out_path}（合格 {stats['ok']} / 拒收 {stats['invalid']} / API错 {stats['api_err']}）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
