# -*- coding: utf-8 -*-
r"""
04_export_gguf.py —— 把合并好的 0.5B 模型转为 FP16 GGUF，并量化为 Q4_K_M

产物默认落盘到：
  <项目根目录>/llm_bot/models/pixel-coach-0.5b-q4_k_m.gguf

用法：
  .\.venv\Scripts\python.exe 04_export_gguf.py
"""

import argparse
import subprocess
import sys
import urllib.request
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
QUANTIZE_EXE = PROJECT_ROOT / "llm_bot" / "llama.cpp" / "llama-quantize.exe"

CONVERTER_URLS = [
    "https://raw.githubusercontent.com/ggml-org/llama.cpp/master/convert_hf_to_gguf.py",
    "https://ghfast.top/https://raw.githubusercontent.com/ggml-org/llama.cpp/master/convert_hf_to_gguf.py",
]


def ensure_converter_script(work_dir: Path) -> Path:
    script = work_dir / "llama.cpp-convert" / "convert_hf_to_gguf.py"
    if script.is_file():
        return script
    raise RuntimeError(
        f"找不到 {script}，请在 tools/coach_train 目录执行：\n"
        "git clone --depth=1 --filter=blob:none --sparse https://github.com/ggml-org/llama.cpp.git llama.cpp-convert\n"
        "git -C llama.cpp-convert sparse-checkout set conversion gguf-py"
    )


def ensure_gguf_pkg() -> None:
    try:
        import gguf  # noqa: F401
        return
    except ImportError:
        pass
    print("[1/3] 安装 gguf 转换依赖...")
    subprocess.run(
        ["uv", "pip", "install", "gguf", "-i", "https://pypi.tuna.tsinghua.edu.cn/simple"],
        check=True,
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="导出并量化 PIX-49 0.5B GGUF 模型")
    ap.add_argument("--merged-dir", default="output/merged_0.5b")
    ap.add_argument("--f16-out", default="output/pixel-coach-0.5b-f16.gguf")
    ap.add_argument(
        "--q4-out",
        default=str(PROJECT_ROOT / "llm_bot" / "models" / "pixel-coach-0.5b-q4_k_m.gguf"),
    )
    ap.add_argument("--quant", default="Q4_K_M", help="量化档位：Q4_K_M (~398MB) 或 Q8_0 (~530MB)")
    args = ap.parse_args()

    merged_dir = Path(args.merged_dir)
    if not (merged_dir / "config.json").is_file():
        print(f"[错误] 找不到合并模型目录 {merged_dir}，请先运行 03_train_lora.py", file=sys.stderr)
        return 1
    if not QUANTIZE_EXE.is_file():
        print(f"[错误] 找不到量化工具 {QUANTIZE_EXE}", file=sys.stderr)
        return 1

    work_dir = Path(__file__).resolve().parent
    ensure_gguf_pkg()
    converter = ensure_converter_script(work_dir)

    f16_path = Path(args.f16_out)
    f16_path.parent.mkdir(parents=True, exist_ok=True)
    print(f"[2/3] 转换 HuggingFace -> FP16 GGUF: {f16_path}")
    subprocess.run(
        [sys.executable, str(converter), str(merged_dir), "--outfile", str(f16_path), "--outtype", "f16"],
        check=True,
    )

    q4_path = Path(args.q4_out)
    q4_path.parent.mkdir(parents=True, exist_ok=True)
    print(f"[3/3] 量化 FP16 -> {args.quant}: {q4_path}")
    subprocess.run([str(QUANTIZE_EXE), str(f16_path), str(q4_path), args.quant], check=True)

    size_mb = q4_path.stat().st_size / (1024 * 1024)
    print(f"\n🎉 导出成功！最终模型: {q4_path} ({size_mb:.1f} MB)")
    print("你可以立即用纯 CPU 2 核模式启动测试：")
    print(
        f'  .\\llm_bot\\llama.cpp\\llama-server.exe -m "{q4_path}" -ngl 0 -t 2 -c 4096 --parallel 2 --port 9931'
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
