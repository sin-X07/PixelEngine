# -*- coding: utf-8 -*-
r"""
03_train_lora.py —— 在 RTX 5060 (8GB) 上用 BF16 + LoRA 微调 Qwen2.5-0.5B-Instruct

特点：
1. 自动通过 ModelScope（国内免梯子高速）下载 Qwen/Qwen2.5-0.5B-Instruct 到本地 models/ 目录
2. 只计算 assistant 回复部分的 Loss（Loss Masking），让模型 100% 专注学 JSON 决策与中文播报
3. 训练完成后自动合并 LoRA 权重到 output/merged_0.5b/
4. 自动抽 5 条验证集现场推理对比，肉眼验收效果

用法：
  .\.venv\Scripts\python.exe 03_train_lora.py
"""

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Dict, List

# 必须在 import transformers / huggingface_hub 之前把缓存改到 D 盘本地目录，避开 C:\Users\...\.cache 权限问题
_SCRIPT_DIR = Path(__file__).resolve().parent
_HF_CACHE = _SCRIPT_DIR / "models" / ".hf_cache"
_MS_CACHE = _SCRIPT_DIR / "models" / ".ms_cache"
_HF_CACHE.mkdir(parents=True, exist_ok=True)
_MS_CACHE.mkdir(parents=True, exist_ok=True)
os.environ.setdefault("HF_HOME", str(_HF_CACHE))
os.environ.setdefault("HUGGINGFACE_HUB_CACHE", str(_HF_CACHE / "hub"))
os.environ.setdefault("MODELSCOPE_CACHE", str(_MS_CACHE))
os.environ.setdefault("HF_HUB_OFFLINE", "1")

import torch
from peft import LoraConfig, get_peft_model
from torch.utils.data import Dataset
from transformers import (
    AutoModelForCausalLM,
    AutoTokenizer,
    Trainer,
    TrainingArguments,
)


def ensure_base_model(model_dir: Path, model_id: str) -> Path:
    if (model_dir / "config.json").is_file():
        print(f"[模型] 复用已下载的底模: {model_dir}")
        return model_dir
    import os

    cache_dir = model_dir.parent / ".ms_cache"
    cache_dir.mkdir(parents=True, exist_ok=True)
    os.environ["MODELSCOPE_CACHE"] = str(cache_dir.resolve())
    print(f"[模型] 正在从 ModelScope 高速下载 {model_id} 到 {model_dir} ...")
    model_dir.parent.mkdir(parents=True, exist_ok=True)
    from modelscope import snapshot_download

    snapshot_download(model_id, local_dir=str(model_dir))
    print(f"[模型] 下载完成: {model_dir}")
    return model_dir


class CoachSftDataset(Dataset):
    """只对 assistant 回复部分算 Loss 的极简 SFT 数据集。"""

    def __init__(self, jsonl_path: Path, tokenizer, max_len: int = 1024):
        self.samples: List[Dict[str, List[int]]] = []
        skipped = 0
        with jsonl_path.open("r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                row = json.loads(line)
                msgs = row["messages"]
                # 1) prompt 部分（system + user + assistant 开头标记）
                prompt_text = tokenizer.apply_chat_template(
                    msgs[:2], tokenize=False, add_generation_prompt=True
                )
                # 2) 完整对话（含 assistant 回复 + 结束符）
                full_text = tokenizer.apply_chat_template(
                    msgs, tokenize=False, add_generation_prompt=False
                )
                prompt_ids = tokenizer(prompt_text, add_special_tokens=False)["input_ids"]
                full_ids = tokenizer(full_text, add_special_tokens=False)["input_ids"]

                if len(full_ids) > max_len:
                    skipped += 1
                    continue

                # 把 prompt 部分的 label 全部屏蔽为 -100，只训练 assistant 输出
                labels = [-100] * len(prompt_ids) + full_ids[len(prompt_ids) :]
                self.samples.append(
                    {
                        "input_ids": full_ids,
                        "attention_mask": [1] * len(full_ids),
                        "labels": labels,
                    }
                )
        print(f"[数据] 加载 {jsonl_path.name}: {len(self.samples)} 条（跳过超长 {skipped} 条）")

    def __len__(self) -> int:
        return len(self.samples)

    def __getitem__(self, idx: int) -> Dict[str, List[int]]:
        return self.samples[idx]


class DynamicPadCollator:
    def __init__(self, pad_token_id: int):
        self.pad_id = pad_token_id

    def __call__(self, batch: List[Dict[str, List[int]]]) -> Dict[str, torch.Tensor]:
        max_len = max(len(x["input_ids"]) for x in batch)
        input_ids, attn_mask, labels = [], [], []
        for x in batch:
            pad_n = max_len - len(x["input_ids"])
            input_ids.append(x["input_ids"] + [self.pad_id] * pad_n)
            attn_mask.append(x["attention_mask"] + [0] * pad_n)
            labels.append(x["labels"] + [-100] * pad_n)
        return {
            "input_ids": torch.tensor(input_ids, dtype=torch.long),
            "attention_mask": torch.tensor(attn_mask, dtype=torch.long),
            "labels": torch.tensor(labels, dtype=torch.long),
        }


def run_smoke_test(merged_dir: Path, val_path: Path, count: int = 5) -> None:
    print(f"\n=== 合并后 0.5B 模型现场抽检（前 {count} 条验证集） ===")
    tokenizer = AutoTokenizer.from_pretrained(str(merged_dir))
    model = AutoModelForCausalLM.from_pretrained(
        str(merged_dir), dtype=torch.bfloat16, device_map="auto", use_kernels=False
    )
    model.eval()
    rows = []
    with val_path.open("r", encoding="utf-8") as f:
        for line in f:
            if line.strip():
                rows.append(json.loads(line))
            if len(rows) >= count:
                break

    for i, r in enumerate(rows, 1):
        msgs = r["messages"]
        prompt = tokenizer.apply_chat_template(msgs[:2], tokenize=False, add_generation_prompt=True)
        inputs = tokenizer(prompt, return_tensors="pt").to(model.device)
        with torch.no_grad():
            out = model.generate(
                **inputs,
                max_new_tokens=96,
                do_sample=False,
                pad_token_id=tokenizer.eos_token_id,
            )
        gen = tokenizer.decode(out[0][inputs["input_ids"].shape[1] :], skip_special_tokens=True).strip()
        print(f"\n--- 样本 #{i} ({r.get('meta', {})}) ---")
        print(f"老师答案: {msgs[2]['content']}")
        print(f"0.5B输出: {gen}")


def main() -> int:
    ap = argparse.ArgumentParser(description="PIX-49 Qwen2.5-0.5B LoRA 微调脚本")
    ap.add_argument("--model-id", default="Qwen/Qwen2.5-0.5B-Instruct")
    ap.add_argument("--model-dir", default="models/Qwen2.5-0.5B-Instruct")
    ap.add_argument("--train-file", default="data/train.jsonl")
    ap.add_argument("--val-file", default="data/val.jsonl")
    ap.add_argument("--output-dir", default="output/lora_0.5b")
    ap.add_argument("--merged-dir", default="output/merged_0.5b")
    ap.add_argument("--epochs", type=float, default=3.0)
    ap.add_argument("--lr", type=float, default=2e-4)
    ap.add_argument("--batch-size", type=int, default=4)
    ap.add_argument("--grad-accum", type=int, default=4)
    ap.add_argument("--lora-r", type=int, default=16)
    ap.add_argument("--lora-alpha", type=int, default=32)
    ap.add_argument("--max-len", type=int, default=1024)
    args = ap.parse_args()

    if not torch.cuda.is_available():
        print("[错误] 未检测到 CUDA GPU，请先确认 PyTorch cu128 安装正常！", file=sys.stderr)
        return 1

    train_path = Path(args.train_file)
    val_path = Path(args.val_file)
    if not train_path.is_file() or not val_path.is_file():
        print("[错误] 缺少 train.jsonl / val.jsonl，请先运行 02_clean_and_split.py", file=sys.stderr)
        return 1

    model_dir = ensure_base_model(Path(args.model_dir), args.model_id)

    print("[加载] 读取分词器与 Qwen2.5-0.5B-Instruct (BF16) ...")
    tokenizer = AutoTokenizer.from_pretrained(str(model_dir))
    if tokenizer.pad_token is None:
        tokenizer.pad_token = tokenizer.eos_token

    base_model = AutoModelForCausalLM.from_pretrained(
        str(model_dir),
        dtype=torch.bfloat16,
        device_map="auto",
        use_kernels=False,
    )
    base_model.config.use_cache = False

    lora_cfg = LoraConfig(
        r=args.lora_r,
        lora_alpha=args.lora_alpha,
        lora_dropout=0.05,
        bias="none",
        task_type="CAUSAL_LM",
        target_modules="all-linear",
    )
    model = get_peft_model(base_model, lora_cfg)
    model.print_trainable_parameters()

    train_ds = CoachSftDataset(train_path, tokenizer, max_len=args.max_len)
    val_ds = CoachSftDataset(val_path, tokenizer, max_len=args.max_len)

    train_args = TrainingArguments(
        output_dir=args.output_dir,
        num_train_epochs=args.epochs,
        per_device_train_batch_size=args.batch_size,
        per_device_eval_batch_size=args.batch_size,
        gradient_accumulation_steps=args.grad_accum,
        learning_rate=args.lr,
        lr_scheduler_type="cosine",
        warmup_steps=30,
        weight_decay=0.01,
        bf16=True,
        logging_steps=10,
        eval_strategy="epoch",
        save_strategy="epoch",
        save_total_limit=2,
        load_best_model_at_end=True,
        metric_for_best_model="eval_loss",
        greater_is_better=False,
        report_to="none",
        dataloader_num_workers=0,
    )

    trainer = Trainer(
        model=model,
        args=train_args,
        train_dataset=train_ds,
        eval_dataset=val_ds,
        data_collator=DynamicPadCollator(tokenizer.pad_token_id),
    )

    print("\n=== 开始微调 Qwen2.5-0.5B (RTX 5060 BF16 + LoRA) ===")
    trainer.train()

    # 保存最佳 LoRA 适配器
    best_lora = Path(args.output_dir) / "best_adapter"
    model.save_pretrained(str(best_lora))
    tokenizer.save_pretrained(str(best_lora))
    print(f"[保存] 最佳 LoRA 权重已保存: {best_lora}")

    # 合并 LoRA 到完整 0.5B 模型（供后续转 GGUF）
    merged_dir = Path(args.merged_dir)
    merged_dir.mkdir(parents=True, exist_ok=True)
    print(f"[合并] 正在合并 LoRA 到完整模型: {merged_dir} ...")
    merged = model.merge_and_unload()
    merged.save_pretrained(str(merged_dir), safe_serialization=True)
    tokenizer.save_pretrained(str(merged_dir))
    print(f"[完成] 合并模型已就绪: {merged_dir}")

    # 释放显存并做 5 条验证集抽检
    del trainer, model, merged, base_model
    torch.cuda.empty_cache()
    run_smoke_test(merged_dir, val_path, count=5)
    return 0


if __name__ == "__main__":
    sys.exit(main())
