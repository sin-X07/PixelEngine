# 一键运行 2 局完整 LLM 教练审计对局（dust_2 seed=1 & mirage seed=2）
# 用法: powershell -ExecutionPolicy Bypass -File tools\coach_train\run_coach_audit_llm2.ps1
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Runner = Join-Path $Root "build-dev\dev_replay_runner.exe"
$Server = Join-Path $Root "llm_bot\llama.cpp\llama-server.exe"
$Model  = Join-Path $Root "llm_bot\models\pixel-coach-0.5b-v2-q4_k_m.gguf"
$OutDir = Join-Path $Root "build-evidence\coach-audit\llm"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (!(Test-Path $Runner)) { throw "Missing runner: $Runner" }
if (!(Test-Path $Server)) { throw "Missing llama-server: $Server" }
if (!(Test-Path $Model))  { throw "Missing model: $Model" }

$Port = 9931
$HealthUrl = "http://127.0.0.1:$Port/health"

# 若 9931 尚未启动，则拉起 llama-server
$StartedHere = $false
$ServerProc = $null
& curl.exe --noproxy "*" -s -m 1 $HealthUrl | Out-Null
if ($LASTEXITCODE -ne 0) {
    Write-Host "[AuditLLM] Starting llama-server on port $Port ..."
    $ServerLog = Join-Path $OutDir "llama_server.log"
    $ServerProc = Start-Process -FilePath $Server `
        -WorkingDirectory $Root `
        -ArgumentList "-m `"$Model`" --port $Port --host 127.0.0.1 -c 2048 -np 2 -t 4 -ngl 0" `
        -RedirectStandardOutput $ServerLog -RedirectStandardError ($ServerLog + ".err") `
        -NoNewWindow -PassThru
    $StartedHere = $true

    $Ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 500
        if ($ServerProc.HasExited) {
            Write-Host (Get-Content ($ServerLog + ".err") -Raw)
            throw "llama-server exited early with code $($ServerProc.ExitCode)"
        }
        $resp = & curl.exe --noproxy "*" -s -m 1 $HealthUrl
        if ($LASTEXITCODE -eq 0 -and $resp -match "ok") {
            $Ready = $true
            break
        }
    }
    if (!$Ready) {
        if ($ServerProc -and !$ServerProc.HasExited) { Stop-Process -Id $ServerProc.Id -Force }
        throw "llama-server failed to become healthy within 30s"
    }
    Write-Host "[AuditLLM] llama-server is ready."
} else {
    Write-Host "[AuditLLM] Reusing existing llama-server on port $Port."
}

$Games = @(
    @{ Name = "llm_g1_dust2_s1";  Map = "dust_2"; Seed = 1 },
    @{ Name = "llm_g2_mirage_s2"; Map = "mirage"; Seed = 2 }
)

try {
    foreach ($g in $Games) {
        $Prefix = Join-Path $OutDir $g.Name
        $AuditLog = "$Prefix.audit.jsonl"
        $PlanCsv  = "$Prefix.plans.csv"
        $DecCsv   = "$Prefix.decisions.csv"
        $StdLog   = "$Prefix.stdout.log"

        Write-Host "[AuditLLM] Running $($g.Name) (map=$($g.Map), seed=$($g.Seed), ticks=150000) ..."
        $env:PE_COACH_AUDIT_LOG = $AuditLog
        $env:PE_COACH_COMPACT_PROMPT = "1"
        $env:PE_COACH_URL = "http://127.0.0.1:$Port"

        & $Runner `
            "--map=$($g.Map)" `
            "--seed=$($g.Seed)" `
            "--ticks=150000" `
            "--no-hash" `
            "--coach=llm" `
            "--coach-no-launch" `
            "--coach-url=http://127.0.0.1:$Port" `
            "--plans=$PlanCsv" `
            "--decisions=$DecCsv" `
            > $StdLog 2>&1

        Write-Host "[AuditLLM] Finished $($g.Name) (exit=$LASTEXITCODE)"
    }
} finally {
    Remove-Item Env:\PE_COACH_AUDIT_LOG -ErrorAction SilentlyContinue
    if ($StartedHere -and $ServerProc -and !$ServerProc.HasExited) {
        Write-Host "[AuditLLM] Stopping llama-server (PID=$($ServerProc.Id)) ..."
        Stop-Process -Id $ServerProc.Id -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "[AuditLLM] Done! All 2 LLM audit games saved under: $OutDir"
