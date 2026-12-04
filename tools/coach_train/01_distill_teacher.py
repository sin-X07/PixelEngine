# -*- coding: utf-8 -*-
"""
01_distill_teacher.py —— 用云端大模型（DeepSeek / Qwen-Max / OpenAI 兼容 API）批量蒸馏战术数据

特点：
- 支持任意 OpenAI 兼容接口（DeepSeek、阿里云百炼 DashScope、OpenRouter、本地 vLLM 等）
- 支持断点续传（中断后重跑自动跳过已完成样本，绝不浪费 API 费用）
- 支持多线程并发（默认 8 线程，4000 条约 5~10 分钟跑完）
- 实时按硬规则校验老师输出，不合格自动重试 1 次，仍不合格则记录原因

用法示例（PowerShell）：
  # DeepSeek 示例：
  $env:TEACHER_API_KEY="sk-你的key"
  $env:TEACHER_BASE_URL="https://api.deepseek.com/v1"
  $env:TEACHER_MODEL="deepseek-chat"
  .\.venv\Scripts\python.exe 01_distill_teacher.py --max-samples 3500 --workers 8

  # 阿里云百炼 Qwen-Max 示例：
  $env:TEACHER_API_KEY="sk-你的key"
  $env:TEACHER_BASE_URL="https://dashscope.aliyuncs.com/compatible-mode/v1"
  $env:TEACHER_MODEL="qwen-max"
  .\.venv\Scripts\python.exe 01_distill_teacher.py --max-samples 3500 --workers 8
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

from prompt_spec import build_teacher_system_prompt, validate_and_normalize_plan


def sample_uid(sample: Dict[str, Any]) -> str:
    key = f"{sample.get('map','')}|{sample.get('team','')}|{sample.get('event','')}|{sample.get('digest','')}"
    return hashlib.sha1(key.encode("utf-8")).hexdigest()[:16]


def extract_json_object(text: str) -> Optional[Dict[str, Any]]:
    text = text.strip()
    # 去掉可能的 ```json ... ``` 包裹
    m = re.search(r"\{.*\}", text, re.DOTALL)
    if not m:
        return None
    try:
        return json.loads(m.group(0))
    except json.JSONDecodeError:
        return None


def call_openai_compatible(
    base_url: str,
    api_key: str,
    model: str,
    system_prompt: str,
    user_prompt: str,
    temperature: float = 0.25,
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
        headers={
            "Content-Type": "application/json",
            "Authorization": f"Bearer {api_key}",
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            body = json.loads(resp.read().decode("utf-8"))
            content = body["choices"][0]["message"]["content"]
            return content, None
    except urllib.error.HTTPError as e:
        err_text = e.read().decode("utf-8", errors="replace")[:300]
        return None, f"HTTP {e.code}: {err_text}"
    except Exception as e:
        return None, str(e)


def load_raw_samples(path: Path, skip_post_plant: bool) -> List[Dict[str, Any]]:
    seen: Set[str] = set()
    rows: List[Dict[str, Any]] = []
    with path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except json.JSONDecodeError:
                continue
            if skip_post_plant and obj.get("post_plant"):
                continue
            uid = sample_uid(obj)
            if uid in seen:
                continue
            seen.add(uid)
            obj["_uid"] = uid
            rows.append(obj)
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description="云端教师模型蒸馏脚本")
    ap.add_argument("--input", default="data/raw_prompts.jsonl", help="原始局面文件")
    ap.add_argument("--output", default="data/distilled_raw.jsonl", help="蒸馏输出文件")
    ap.add_argument("--base-url", default=os.environ.get("TEACHER_BASE_URL", "https://api.deepseek.com/v1"))
    ap.add_argument("--api-key", default=os.environ.get("TEACHER_API_KEY", ""))
    ap.add_argument("--model", default=os.environ.get("TEACHER_MODEL", "deepseek-chat"))
    ap.add_argument("--max-samples", type=int, default=3500, help="最多蒸馏多少条（按地图/阵营均衡抽样）")
    ap.add_argument("--workers", type=int, default=8, help="并发线程数")
    ap.add_argument("--include-post-plant", action="store_true", help="默认跳过下包后局面（按V4结论交给规则）；加此项则一并蒸馏")
    ap.add_argument("--seed", type=int, default=42)
    args = ap.parse_args()

    if not args.api_key:
        print("[错误] 请先设置环境变量 TEACHER_API_KEY 或传 --api-key！", file=sys.stderr)
        print('示例: $env:TEACHER_API_KEY="sk-xxx"', file=sys.stderr)
        return 1

    in_path = Path(args.input)
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if not in_path.is_file():
        print(f"[错误] 找不到输入文件: {in_path}", file=sys.stderr)
        return 1

    # 1. 加载原始局面并去重
    all_samples = load_raw_samples(in_path, skip_post_plant=not args.include_post_plant)
    print(f"[1/3] 加载去重后原始局面: {len(all_samples)} 条")

    # 按 (map, team) 尽量均衡抽样到 max_samples
    rng = random.Random(args.seed)
    rng.shuffle(all_samples)
    if len(all_samples) > args.max_samples:
        by_bucket: Dict[Tuple[str, str], List[Dict[str, Any]]] = {}
        for s in all_samples:
            by_bucket.setdefault((s.get("map", ""), s.get("team", "")), []).append(s)
        selected: List[Dict[str, Any]] = []
        per_bucket = max(1, args.max_samples // max(1, len(by_bucket)))
        leftovers: List[Dict[str, Any]] = []
        for b_rows in by_bucket.values():
            selected.extend(b_rows[:per_bucket])
            leftovers.extend(b_rows[per_bucket:])
        if len(selected) < args.max_samples:
            rng.shuffle(leftovers)
            selected.extend(leftovers[: args.max_samples - len(selected)])
        all_samples = selected[: args.max_samples]
        print(f"[1/3] 按地图×阵营均衡抽样至: {len(all_samples)} 条")

    # 2. 断点续传：跳过已经蒸馏过的 uid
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
    todo = [s for s in all_samples if s["_uid"] not in done_uids]
    print(f"[2/3] 已完成 {len(done_uids)} 条，本次待蒸馏 {len(todo)} 条（模型: {args.model}, 并发: {args.workers}）")
    if not todo:
        print("全部已完成！")
        return 0

    # 缓存各图的 teacher system prompt，减少重复读盘
    sys_cache: Dict[Tuple[str, str, bool], str] = {}
    for s in todo:
        k = (s.get("map", ""), s.get("playbook", ""), bool(s.get("post_plant", False)))
        if k not in sys_cache:
            sys_cache[k] = build_teacher_system_prompt(k[0], k[1], k[2])

    write_lock = threading.Lock()
    stats = {"ok": 0, "invalid": 0, "api_err": 0, "done": 0}
    t0 = time.time()

    def process_one(s: Dict[str, Any]) -> None:
        k = (s.get("map", ""), s.get("playbook", ""), bool(s.get("post_plant", False)))
        sys_prompt = sys_cache[k]
        user_prompt = s["digest"]

        best_norm = None
        last_err = ""
        raw_reply = ""
        for attempt in range(2):
            raw, err = call_openai_compatible(
                args.base_url,
                args.api_key,
                args.model,
                sys_prompt,
                user_prompt,
                temperature=0.2 if attempt == 0 else 0.05,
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

        record = {
            "uid": s["_uid"],
            "map": s.get("map", ""),
            "team": s.get("team", ""),
            "round": s.get("round", 0),
            "event": s.get("event", ""),
            "post_plant": bool(s.get("post_plant", False)),
            "save_required": bool(s.get("save_required", False)),
            "allow_intents": s.get("allow_intents", []),
            "allow_targets": s.get("allow_targets", []),
            "digest": user_prompt,
            "rule_plan": s.get("rule_plan", {}),
            "teacher_model": args.model,
            "teacher_plan": best_norm,
            "teacher_raw": raw_reply if best_norm is None else "",
            "status": "ok" if best_norm is not None else last_err,
        }

        with write_lock:
            with out_path.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps(record, ensure_ascii=False) + "\n")
            stats["done"] += 1
            if best_norm is not None:
                stats["ok"] += 1
            elif last_err.startswith("HTTP") or "timed out" in last_err:
                stats["api_err"] += 1
            else:
                stats["invalid"] += 1

            if stats["done"] % 25 == 0 or stats["done"] == len(todo):
                elapsed = time.time() - t0
                rate = stats["done"] / max(0.1, elapsed)
                eta = (len(todo) - stats["done"]) / max(0.01, rate)
                print(
                    f"  进度 {stats['done']}/{len(todo)} "
                    f"| 合格 {stats['ok']} | 拒收 {stats['invalid']} | API错 {stats['api_err']} "
                    f"| 速度 {rate:.1f}/s | 预计剩余 {eta/60:.1f} 分钟",
                    flush=True,
                )

    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as pool:
        futs = [pool.submit(process_one, s) for s in todo]
        for f in concurrent.futures.as_completed(futs):
            f.result()

    print(f"[3/3] 蒸馏完成！输出: {out_path}（合格 {stats['ok']} / 拒收 {stats['invalid']} / API错 {stats['api_err']}）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
