# StemForge one-click engine setup script (Windows x64)
param(
    [string]$EngineDir = $PSScriptRoot
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if (-not $EngineDir) {
    $EngineDir = Split-Path -Parent $MyInvocation.MyCommand.Path
}

$StatusFile = Join-Path $EngineDir "setup_status.json"
$LogFile = Join-Path $EngineDir "setup.log"
$ModelsDir = Join-Path $EngineDir "models"
$BinDir = Join-Path $EngineDir "bin"
$VenvDir = Join-Path $EngineDir ".venv"
$ReqFile = Join-Path $EngineDir "requirements.txt"

New-Item -ItemType Directory -Force -Path $ModelsDir | Out-Null
New-Item -ItemType Directory -Force -Path $BinDir | Out-Null

$env:PATH = "$BinDir;$env:USERPROFILE\.local\bin;$env:PATH"

function Write-Status([string]$State, [int]$Percent, [string]$Message) {
    $obj = @{
        state = $State
        percent = $Percent
        message = $Message
        pid = $PID
        heartbeat = [double]([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()) / 1000.0
    }
    $json = $obj | ConvertTo-Json -Compress
    $tmp = "$StatusFile.tmp"
    [System.IO.File]::WriteAllText($tmp, $json, (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -Force $tmp $StatusFile
}

try {
    "" | Set-Content -Path $LogFile -Encoding UTF8
    Write-Status "running" 5 "Windows環境とGPUを確認しています…"

    # 1. Ensure uv (standalone Python installer & fast package manager)
    $UvExe = Join-Path $BinDir "uv.exe"
    if (-not (Test-Path $UvExe)) {
        $foundUv = Get-Command uv -ErrorAction SilentlyContinue
        if ($foundUv) {
            $UvExe = $foundUv.Source
        } else {
            Write-Status "running" 12 "スタンドアロンPythonインストーラー(uv)をダウンロードしています…"
            $uvZip = Join-Path $BinDir "uv.zip"
            Invoke-WebRequest -Uri "https://github.com/astral-sh/uv/releases/latest/download/uv-x86_64-pc-windows-msvc.zip" -OutFile $uvZip -UseBasicParsing
            $uvExtract = Join-Path $BinDir "uv_tmp"
            if (Test-Path $uvExtract) { Remove-Item -Recurse -Force $uvExtract }
            Expand-Archive -Path $uvZip -DestinationPath $uvExtract -Force
            Get-ChildItem -Path $uvExtract -Recurse -Filter "uv.exe" | Select-Object -First 1 | Copy-Item -Destination $UvExe -Force
            Remove-Item -Recurse -Force $uvExtract, $uvZip -ErrorAction SilentlyContinue
        }
    }

    # 2. Create Python 3.10 virtual environment
    Write-Status "running" 22 "Python 3.10 仮想環境を作成しています…"
    & $UvExe venv --python 3.10 $VenvDir --allow-existing *>> $LogFile
    if ($LASTEXITCODE -ne 0) { throw "uv venv failed ($LASTEXITCODE)" }

    $PyExe = Join-Path $VenvDir "Scripts\python.exe"

    # 3. Detect NVIDIA GPU for CUDA acceleration
    $HasNvidia = $false
    $nvidiaSmi = Get-Command nvidia-smi -ErrorAction SilentlyContinue
    if ($nvidiaSmi) {
        & $nvidiaSmi.Source -L *>> $LogFile
        if ($LASTEXITCODE -eq 0) { $HasNvidia = $true }
    }

    if ($HasNvidia) {
        Write-Status "running" 32 "NVIDIA GPUを検出：CUDA高速化対応AIライブラリをインストールしています…"
        $pipArgs = @("pip", "install", "--python", $PyExe, "torch", "torchvision", "torchaudio", "--index-url", "https://download.pytorch.org/whl/cu124")
        & $UvExe @pipArgs *>> $LogFile
        if ($LASTEXITCODE -ne 0) {
            # Fallback to default PyPI torch if cu124 fails
            Write-Status "running" 42 "標準AIライブラリへフォールバックしてインストールしています…"
        } else {
            Write-Status "running" 55 "audio-separator (GPU対応) をインストールしています…"
        }
        $sepPkg = if ($LASTEXITCODE -eq 0) { "audio-separator[gpu]>=0.47.1" } else { "audio-separator[cpu]>=0.47.1" }
    } else {
        Write-Status "running" 32 "AI分離ライブラリ（audio-separator / PyTorch）をインストールしています…"
        $sepPkg = "audio-separator[cpu]>=0.47.1"
    }

    # Stream uv pip install output to update progress percentage smoothly
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $UvExe
    $psi.Arguments = "pip install --python `"$PyExe`" `"$sepPkg`""
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true

    $proc = [System.Diagnostics.Process]::Start($psi)
    $pct = 55
    $seen = 0
    while (-not $proc.HasExited) {
        $line = $proc.StandardError.ReadLine()
        if ($null -ne $line) {
            Add-Content -Path $LogFile -Value $line -Encoding UTF8
            $seen++
            if ($line -match "Downloading|Downloaded") {
                $pct = [Math]::Min(78, 55 + [int]($seen * 0.5))
                Write-Status "running" $pct "AIパッケージをダウンロードしています…"
            } elseif ($line -match "Installed|Installing") {
                $pct = 82
                Write-Status "running" $pct "パッケージを展開・インストールしています…"
            }
        }
    }
    $restOut = $proc.StandardOutput.ReadToEnd()
    $restErr = $proc.StandardError.ReadToEnd()
    if ($restOut) { Add-Content -Path $LogFile -Value $restOut -Encoding UTF8 }
    if ($restErr) { Add-Content -Path $LogFile -Value $restErr -Encoding UTF8 }
    if ($proc.ExitCode -ne 0) { throw "uv pip install failed ($($proc.ExitCode))" }

    # 4. Ensure ffmpeg.exe (auto-download portable build if not on system)
    $FfmpegCmd = Get-Command ffmpeg -ErrorAction SilentlyContinue
    $LocalFfmpeg = Join-Path $BinDir "ffmpeg.exe"
    if (-not $FfmpegCmd -and -not (Test-Path $LocalFfmpeg)) {
        Write-Status "running" 86 "音声デコーダー(ffmpeg)を自動取得しています…"
        $ffZip = Join-Path $BinDir "ffmpeg.zip"
        Invoke-WebRequest -Uri "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip" -OutFile $ffZip -UseBasicParsing
        $ffTmp = Join-Path $BinDir "ff_tmp"
        if (Test-Path $ffTmp) { Remove-Item -Recurse -Force $ffTmp }
        Expand-Archive -Path $ffZip -DestinationPath $ffTmp -Force
        Get-ChildItem -Path $ffTmp -Recurse -Filter "ffmpeg.exe" | Select-Object -First 1 | Copy-Item -Destination $LocalFfmpeg -Force
        Remove-Item -Recurse -Force $ffTmp, $ffZip -ErrorAction SilentlyContinue
    }

    # 5. Verify engine
    Write-Status "running" 94 "エンジンの動作を確認しています…"
    & $PyExe -c "import torch; from audio_separator.separator import Separator; print('OK', torch.__version__, 'CUDA:', torch.cuda.is_available())" *>> $LogFile
    if ($LASTEXITCODE -ne 0) { throw "Python verification failed" }

    Write-Status "done" 100 "エンジンのセットアップが完了しました！モデル管理からモデルを取得するか、そのまま分離を始められます。"
} catch {
    $_ | Out-String | Add-Content -Path $LogFile -Encoding UTF8
    Write-Status "error" 0 "セットアップに失敗しました。ログを開くから setup.log を確認してください。"
    exit 1
}
