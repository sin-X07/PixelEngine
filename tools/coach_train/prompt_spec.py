# -*- coding: utf-8 -*-
"""
prompt_spec.py —— PIX-49 0.5B 战术教练的统一 Prompt 与校验规范

设计原则：
1. 老师模型（云端 DeepSeek / Qwen-Max 等）读【完整 11KB 战术手册 + 局面 Digest】生成专家答案；
2. 学生模型（0.5B）训练和上线推理时，统一使用极短的 STUDENT_SYSTEM_PROMPT（~150 字），
   不带 11KB 手册，把战术知识全部蒸馏进 0.5B 权重里，实现纯 CPU 0.2~0.5s 实时响应。
3. 0.5B 输出聚焦 5 个核心字段：intent / target / tempo / ttl_s / reason（省略 slots，
   由引擎用 PIX-37 已验证的地图 @ 模板自动补齐槽位）。
"""

from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

PROJECT_ROOT = Path(__file__).resolve().parents[2]
COACH_PLAYBOOK_DIR = PROJECT_ROOT / "assets" / "config" / "coach"

VALID_INTENTS = {
    "default",
    "rush_a",
    "rush_b",
    "split_a",
    "split_b",
    "stack_a",
    "stack_b",
    "retake_a",
    "retake_b",
    "save",
    "rotate_a",
    "rotate_b",
    "fake",
}

VALID_TEMPOS = {"slow", "normal", "fast"}

INTENT_REQUIRED_SIDE = {
    "rush_a": "A",
    "split_a": "A",
    "stack_a": "A",
    "retake_a": "A",
    "rotate_a": "A",
    "rush_b": "B",
    "split_b": "B",
    "stack_b": "B",
    "retake_b": "B",
    "rotate_b": "B",
}


def build_student_system_prompt(map_id: str, post_plant: bool = False, v2_style: bool = False) -> str:
    """0.5B 学生模型在训练与线上纯 CPU 推理时共用的极短 System Prompt。"""
    if post_plant:
        return (
            f"你是 PixelEngine CS2D 战术教练，地图:{map_id}。C4已下包，引擎已锁定包点与站位。"
            "严格只输出单个JSON对象：{\"tempo\":\"slow|normal|fast\",\"ttl_s\":3~30整数,\"reason\":\"20字内中文播报\"}。"
            "不要解释，不要代码块。"
        )
    if v2_style:
        return (
            f"你是 PixelEngine CS2D 战术教练，地图:{map_id}。只做战术决策，不写slots。"
            "严格遵循user首行「风格:稳健|激进|诡诈」的指挥性格，在允许列表中果断选择匹配战术（激进爱rush/split/重防，诡诈爱fake/split/反常赌点，稳健重运营）。"
            "严格只输出单个JSON对象："
            "{\"intent\":\"从允许列表选\",\"target\":\"A|B|MID|空\",\"tempo\":\"slow|normal|fast\","
            "\"ttl_s\":3~30整数,\"reason\":\"20字内带性格的中文队内播报\"}。"
            "不要解释，不要代码块。"
        )
    return (
        f"你是 PixelEngine CS2D 战术教练，地图:{map_id}。只做战术决策，不写slots。"
        "优先级:炸弹>经济>减员>情报>近局。"
        "严格只输出单个JSON对象："
        "{\"intent\":\"从允许列表选\",\"target\":\"A|B|MID|空\",\"tempo\":\"slow|normal|fast\","
        "\"ttl_s\":3~30整数,\"reason\":\"20字内中文队内播报\"}。"
        "不要解释，不要代码块。"
    )


def _clean_playbook(raw: str) -> str:
    lines = []
    in_areas = False
    for line in raw.splitlines():
        t = line.strip()
        if t.startswith("#"):
            continue
        if t in ("[areas]", "[area]"):
            in_areas = True
            continue
        if in_areas:
            if not t:
                continue
            if not t.startswith("[") and not t.startswith("【"):
                continue
            in_areas = False
        lines.append(line)
    return "\n".join(lines)


def load_full_playbook(playbook_id: str) -> str:
    """加载完整战术手册（_common.txt + <map>.txt），只给老师模型读。"""
    parts: List[str] = []
    common_path = COACH_PLAYBOOK_DIR / "_common.txt"
    if common_path.is_file():
        parts.append(_clean_playbook(common_path.read_text(encoding="utf-8", errors="replace")))
    if playbook_id:
        map_path = COACH_PLAYBOOK_DIR / f"{playbook_id}.txt"
        if map_path.is_file():
            parts.append(_clean_playbook(map_path.read_text(encoding="utf-8", errors="replace")))
    return "\n\n".join(p for p in parts if p.strip())


def build_teacher_system_prompt(map_id: str, playbook_id: str, post_plant: bool = False) -> str:
    """云端老师模型的完整 System Prompt（含 11KB 战术手册 + 严格约束）。"""
    if post_plant:
        return (
            f"你是资深 CS2D 爆破模式战队主教练，当前地图：{map_id}。\n"
            "当前 C4 已经安装，引擎已固定包点与站位模板，你只需决定节奏、有效期与一句队内播报。\n"
            "严格只输出一个 JSON 对象，不要 markdown 代码块，不要多余解释：\n"
            '{"tempo":"slow|normal|fast","ttl_s":3~30整数,"reason":"20字以内的中文队内战术播报"}\n'
            "要求：reason 简洁有力、符合当下剩余时间/人数/拆包局面，禁止废话。"
        )
    playbook = load_full_playbook(playbook_id or map_id)
    return (
        f"你是资深 CS2D 爆破模式战队主教练，当前地图：{map_id}。\n"
        "请严格依据下方【战术手册】与 user 给出的当前局势，做出这一回合胜率最高的战术决策。\n"
        "关键要求：\n"
        "1) intent 必须严格从 user 的「允许:intent=...」中选取，绝不能超出范围。\n"
        "2) target 必须与 intent 保持一致（rush_a/split_a/stack_a/rotate_a 必须配 target=\"A\"；"
        "rush_b/split_b/stack_b/rotate_b 必须配 target=\"B\"；save 配 \"\"；default 可配 A/B/MID/\"\"）。\n"
        "3) 若近局连续两回合同一 intent+target 失败，必须换点或改打法（split/fake/default）。\n"
        "4) reason 是要同步显示给同阵营玩家的【队内短战术播报】：控制在 8~20 个汉字内，点出关键依据（经济/人数/情报/连败换点）+ 战术动作，自然干练。\n"
        "5) 省略 slots 字段（引擎会自动套用地图战术模板）。\n"
        "6) 严格只输出单个 JSON 对象，不要 markdown 代码块，不要任何解释：\n"
        '{"intent":"...","target":"...","tempo":"slow|normal|fast","ttl_s":12,"reason":"..."}\n\n'
        f"【战术手册】\n{playbook}"
    )


def validate_and_normalize_plan(
    obj: Dict[str, Any],
    sample: Dict[str, Any],
) -> Tuple[bool, Optional[Dict[str, Any]], str]:
    """
    与 C++ ParseCoachPlan 对齐的硬规则校验器。
    返回 (ok, normalized_obj, error_reason)
    """
    if not isinstance(obj, dict):
        return False, None, "not_dict"

    post_plant = bool(sample.get("post_plant", False))
    allow_intents = [str(x).lower() for x in sample.get("allow_intents", [])]
    allow_targets = [str(x) for x in sample.get("allow_targets", [])]

    tempo = str(obj.get("tempo", "")).strip().lower()
    if tempo not in VALID_TEMPOS:
        return False, None, f"bad_tempo:{tempo}"

    try:
        ttl_s = int(round(float(obj.get("ttl_s", 12))))
    except (TypeError, ValueError):
        return False, None, "bad_ttl"
    ttl_s = max(3, min(30, ttl_s))

    reason = str(obj.get("reason", "")).strip().replace("\n", " ").replace("\r", " ")
    if not reason:
        return False, None, "empty_reason"
    if len(reason) > 20:
        reason = reason[:20]

    if post_plant:
        return True, {"tempo": tempo, "ttl_s": ttl_s, "reason": reason}, "ok"

    intent = str(obj.get("intent", "")).strip().lower()
    if intent not in VALID_INTENTS:
        return False, None, f"unknown_intent:{intent}"
    if allow_intents and intent not in allow_intents:
        return False, None, f"intent_not_allowed:{intent}"

    target = str(obj.get("target", "")).strip().upper()
    if target == "-":
        target = ""

    # 强制 target 与带方向的 intent 自洽
    if intent in INTENT_REQUIRED_SIDE:
        req_side = INTENT_REQUIRED_SIDE[intent]
        if target != req_side:
            return False, None, f"target_mismatch:{intent}->{target}"
    elif intent == "save":
        if target != "":
            target = ""

    if allow_targets and target not in allow_targets:
        return False, None, f"target_not_allowed:{target}"

    return (
        True,
        {
            "intent": intent,
            "target": target,
            "tempo": tempo,
            "ttl_s": ttl_s,
            "reason": reason,
        },
        "ok",
    )
