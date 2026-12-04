# PIX-49 0.5B 战术教练蒸馏与 LoRA 微调流水线

本目录包含将 PixelEngine 战术手册（11KB）蒸馏进 `Qwen2.5-0.5B-Instruct` 并量化为纯 CPU 可实时运行的 GGUF 模型的全套脚本。

## 文件说明

| 文件 | 作用 |
| :--- | :--- |
| `prompt_spec.py` | 老师 Prompt（带 11KB 完整战术手册）、0.5B 精简 Prompt（~150 字）、硬规则校验器 |
| `01_distill_teacher.py` | 调用云端大模型 API（DeepSeek / 通义千问等 OpenAI 兼容接口）批量生成专家 JSON 与队内播报 |
| `02_clean_and_split.py` | 按 C++ `ParseCoachPlan` 硬规则二次清洗，剥离长手册，切分 90% 训练集 / 10% 验证集 |
| `03_train_lora.py` | 在本机 RTX 5060 上用 BF16 + LoRA 微调 `Qwen2.5-0.5B-Instruct`，自动合并权重并现场抽检 5 条 |
| `04_export_gguf.py` | 转换为 FP16 GGUF 并调用 `llm_bot/llama.cpp/llama-quantize.exe` 量化为 `Q4_K_M`（~398MB） |

## 一键运行命令（在 `tools/coach_train` 目录下执行）

### 1. 用云端老师模型蒸馏数据（支持断点续传）

以 **DeepSeek** 为例：
```powershell
$env:TEACHER_API_KEY="sk-你的Key"
$env:TEACHER_BASE_URL="https://api.deepseek.com/v1"
$env:TEACHER_MODEL="deepseek-chat"
.\.venv\Scripts\python.exe 01_distill_teacher.py --max-samples 3500 --workers 8
```

以 **阿里云百炼（通义千问 Qwen-Max / Qwen-Plus）** 为例：
```powershell
$env:TEACHER_API_KEY="sk-你的Key"
$env:TEACHER_BASE_URL="https://dashscope.aliyuncs.com/compatible-mode/v1"
$env:TEACHER_MODEL="qwen-plus"
.\.venv\Scripts\python.exe 01_distill_teacher.py --max-samples 3500 --workers 8
```

### 2. 清洗并切分训练集 / 验证集

```powershell
.\.venv\Scripts\python.exe 02_clean_and_split.py
```

### 3. 启动 RTX 5060 本地 LoRA 微调（约 10 分钟）

```powershell
.\.venv\Scripts\python.exe 03_train_lora.py
```

### 4. 导出并量化为 Q4_K_M GGUF

```powershell
.\.venv\Scripts\python.exe 04_export_gguf.py
```

最终产物将直接生成在：`llm_bot/models/pixel-coach-0.5b-q4_k_m.gguf`。
