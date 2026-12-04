# ============================================================================
# 05_run_pix49_eval.ps1 —— PIX-49 一键 2 核纯 CPU 压测 + 30 局消融对比脚本
#
# 用法（在项目根目录或 tools\coach_train 均可执行）：
#   .\tools\coach_train\05_run_pix49_eval.ps1
#
# 参数：
#   -Seeds "1-10"   默认 3 图 × 10 种子 = 30 局完整配对（快速试跑可传 -Seeds "1-3"）
# ============================================================================
param(
    [string]$Seeds = "1-10"
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
Set-Location $Root

$LlamaExe  = Join-Path $Root "llm_bot\llama.cpp\llama-server.exe"
$ModelV1   = Join-Path $Root "llm_bot\models\pixel-coach-0.5b-v1-q4_k_m.gguf"
$ModelV2   = Join-Path $Root "llm_bot\models\pixel-coach-0.5b-v2-q4_k_m.gguf"
$RunnerExe = Join-Path $Root "build-dev\dev_replay_runner.exe"
$PyExe     = Join-Path $Root "tools\coach_train\.venv\Scripts\python.exe"
$OutSummary = Join-Path $Root "build-evidence\pix49-eval-summary.txt"

New-Item -ItemType Directory -Force -Path (Join-Path $Root "build-evidence") | Out-Null
$log = New-Object System.Collections.Generic.List[string]
function Log([string]$msg) {
    Write-Host $msg
    $log.Add($msg)
}

Log "============================================================"
Log "  PIX-49 消融与纯 CPU (2核) 压测报告原始数据"
Log "  时间: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') | Seeds: $Seeds"
Log "============================================================"

# ---- 1. 2 核纯 CPU 内存 + 延迟 + 三风格对比基准 ----
Log "`n[阶段 1/4] 2 核纯 CPU (-ngl 0 -t 2) 内存、延迟与三风格实测"
$v1MB = [math]::Round((Get-Item $ModelV1).Length / 1MB, 1)
$v2MB = [math]::Round((Get-Item $ModelV2).Length / 1MB, 1)
Log "模型体积: V1=$v1MB MB | V2=$v2MB MB"

Get-Process llama-server -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
$proc = Start-Process -FilePath $LlamaExe `
    -ArgumentList "-m `"$ModelV2`" -ngl 0 --device none -b 512 -ub 512 -t 2 -c 2048 --parallel 2 --host 127.0.0.1 --port 9935" `
    -PassThru -WindowStyle Hidden

try {
    $ready = $false
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 300
        $code = & curl.exe -s --noproxy "*" -o NUL -w "%{http_code}" http://127.0.0.1:9935/health
        if ($code -eq "200") { $ready = $true; break }
    }
    if (-not $ready) { throw "llama-server 未能在 12 秒内就绪" }

    $pinfo = Get-Process -Id $proc.Id
    Log ("空闲内存: WorkingSet={0:N1} MB | Private={1:N1} MB" -f ($pinfo.WorkingSet64/1MB), ($pinfo.PrivateMemorySize64/1MB))

    $digest = "优先级:炸弹>经济>减员>笔记`nR6 T 2:3 0:0 我5 敌5`n炸弹:未下 经济富 购买=Full 敌经济中(差1400)`n我方: T_Spawnx5 道具12枚(烟3闪4火3雷2)`n敌枪(已知): 未知`n敌分布: A_Site=0.8 B_Site=0.1`n敌: 未知`n事件:回合开始`n允许:intent=default,rush_a,rush_b,split_a,split_b,fake target=A,B,MID,- area_n=36`n近局: R5 rush_a->A 负; R4 rush_a->A 负"
    $sys = '你是 PixelEngine CS2D 战术教练，地图:dust_2。只做战术决策，不写slots。严格遵循user首行「风格:稳健|激进|诡诈」的指挥性格，在允许列表中果断选择匹配战术（激进爱rush/split/重防，诡诈爱fake/split/反常赌点，稳健重运营）。严格只输出单个JSON对象：{"intent":"从允许列表选","target":"A|B|MID|空","tempo":"slow|normal|fast","ttl_s":3~30整数,"reason":"20字内带性格的中文队内播报"}。不要解释，不要代码块。'

    $latList = @()
    foreach ($style in @("稳健","激进","诡诈","激进","诡诈","稳健")) {
        $bodyObj = @{
            model = "pixel-coach-0.5b-v2"
            messages = @(
                @{ role = "system"; content = $sys },
                @{ role = "user"; content = "风格:$style`n$digest" }
            )
            max_tokens = 96
            temperature = 0.65
            cache_prompt = $true
            id_slot = 0
        }
        $tmpReq = "$env:TEMP\pix49_req.json"
        [System.IO.File]::WriteAllText($tmpReq, ($bodyObj | ConvertTo-Json -Depth 5 -Compress), (New-Object System.Text.UTF8Encoding $false))
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $rawResp = & curl.exe -s --noproxy "*" -X POST http://127.0.0.1:9935/v1/chat/completions -H "Content-Type: application/json" --data-binary "@$tmpReq"
        $sw.Stop()
        $ms = [math]::Round($sw.Elapsed.TotalMilliseconds, 0)
        $latList += $ms
        $resp = $rawResp | ConvertFrom-Json
        $toks = $resp.usage.completion_tokens
        $tps = [math]::Round($toks / [math]::Max(0.01, $sw.Elapsed.TotalSeconds), 1)
        Log ("  [{0}] {1}ms ({2} tok, {3} tok/s) => {4}" -f $style, $ms, $toks, $tps, $resp.choices[0].message.content)
    }

    $pinfo2 = Get-Process -Id $proc.Id
    Log ("推理峰值内存: WorkingSet={0:N1} MB | Private={1:N1} MB" -f ($pinfo2.WorkingSet64/1MB), ($pinfo2.PrivateMemorySize64/1MB))
    $warm = $latList | Select-Object -Skip 1
    $avgWarm = [math]::Round(($warm | Measure-Object -Average).Average, 0)
    Log "预热后 2 核纯 CPU 平均延迟: ${avgWarm} ms"
} finally {
    if ($proc -and !$proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}

# ---- 2. 跑规则基线组 ----
Log "`n[阶段 2/4] 跑 RuleCoach 基线组 (maps=dust_2,mirage,ancient_ruins seeds=$Seeds)..."
$ruleDir = "build-evidence\pix49-rule"
Remove-Item -Recurse -Force $ruleDir -ErrorAction SilentlyContinue
& $RunnerExe --coach=rule --ticks=150000 --maps=dust_2,mirage,ancient_ruins --seeds=$Seeds --jobs=6 --no-hash --out=$ruleDir --tag=pix49-rule > $null

# ---- 3. 跑 V1 0.5B 纯 CPU 组 ----
Log "`n[阶段 3/4] 跑 PixelCoach-0.5B-V1 纯 CPU 2 核组..."
$v1Dir = "build-evidence\pix49-v1"
Remove-Item -Recurse -Force $v1Dir -ErrorAction SilentlyContinue
$env:PE_COACH_V1_NO_STYLE = "1"
$env:PE_COACH_PLANT_RULE = "1"
& $RunnerExe --coach=llm --llm-model=$ModelV1 --llm-parallel=2 --jobs=1 --ticks=150000 --maps=dust_2,mirage,ancient_ruins --seeds=$Seeds --no-hash --out=$v1Dir --tag=pix49-v1 > $null
Remove-Item Env:PE_COACH_V1_NO_STYLE -ErrorAction SilentlyContinue

# ---- 4. 跑 V2 0.5B 多风格纯 CPU 组 ----
Log "`n[阶段 4/4] 跑 PixelCoach-0.5B-V2 多风格纯 CPU 2 核组..."
$v2Dir = "build-evidence\pix49-v2"
Remove-Item -Recurse -Force $v2Dir -ErrorAction SilentlyContinue
$env:PE_COACH_PLANT_RULE = "1"
& $RunnerExe --coach=llm --llm-model=$ModelV2 --llm-parallel=2 --jobs=1 --ticks=150000 --maps=dust_2,mirage,ancient_ruins --seeds=$Seeds --no-hash --out=$v2Dir --tag=pix49-v2 > $null
Remove-Item Env:PE_COACH_PLANT_RULE -ErrorAction SilentlyContinue

# ---- 汇总 eval_llm.py 消融结果 ----
Log "`n================ V1 (0.5B 保守版) vs RuleCoach ================"
(& $PyExe tools\dev_replay\eval_llm.py --rule=$ruleDir --llm=$v1Dir --pix37 2>&1) | ForEach-Object { Log $_ }

Log "`n================ V2 (0.5B 多风格版) vs RuleCoach ================"
(& $PyExe tools\dev_replay\eval_llm.py --rule=$ruleDir --llm=$v2Dir --pix37 2>&1) | ForEach-Object { Log $_ }

[System.IO.File]::WriteAllLines($OutSummary, $log, (New-Object System.Text.UTF8Encoding $false))
Write-Host "`n🎉 全部评测完成！完整报告已保存到: $OutSummary" -ForegroundColor Green
