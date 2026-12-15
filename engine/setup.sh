#!/bin/bash
# StemForge one-click engine setup script (macOS / Apple Silicon)
set -e
set -o pipefail

ENGINE_DIR="${1:-$(cd "$(dirname "$0")" && pwd)}"
STATUS_FILE="$ENGINE_DIR/setup_status.json"
LOG_FILE="$ENGINE_DIR/setup.log"
mkdir -p "$ENGINE_DIR/models" "$ENGINE_DIR/bin"

export PATH="/opt/homebrew/bin:/usr/local/bin:$ENGINE_DIR/bin:$HOME/.local/bin:$PATH"

write_status() {
  STATE="$1"
  PERCENT="$2"
  MSG="$3"
  TMP="$STATUS_FILE.tmp"
  /usr/bin/python3 - "$TMP" "$STATE" "$PERCENT" "$MSG" "$$" <<'PY' 2>/dev/null || cat > "$TMP" <<EOF
import json, sys, time
tmp, state, pct, msg, pid = sys.argv[1:6]
with open(tmp, "w", encoding="utf-8") as f:
    json.dump({"state": state, "percent": int(pct), "message": msg, "pid": int(pid), "heartbeat": time.time()}, f, ensure_ascii=False, indent=2)
PY
{
  "state": "$STATE",
  "percent": $PERCENT,
  "message": "$MSG",
  "pid": $$
}
EOF
  mv -f "$TMP" "$STATUS_FILE"
}

on_error() {
  write_status "error" 0 "セットアップに失敗しました。詳細ログ（setup.log）を確認してください。"
  exit 1
}
trap on_error ERR

exec > "$LOG_FILE" 2>&1

write_status "running" 5 "Python環境を確認しています…"

VENV_DIR="$ENGINE_DIR/.venv"
REQ_FILE="$ENGINE_DIR/requirements.txt"

UV_BIN="$(command -v uv || true)"
PY310="$(command -v python3.10 || true)"

if [ -z "$PY310" ] && [ -z "$UV_BIN" ]; then
  write_status "running" 12 "スタンドアロンPythonインストーラー(uv)を取得しています…"
  curl -LsSf https://astral.sh/uv/install.sh | env UV_INSTALL_DIR="$ENGINE_DIR/bin" sh
  UV_BIN="$ENGINE_DIR/bin/uv"
fi

write_status "running" 22 "Python 3.10 仮想環境を作成しています…"
if [ -n "$UV_BIN" ]; then
  "$UV_BIN" venv --python 3.10 "$VENV_DIR" --allow-existing
else
  "$PY310" -m venv "$VENV_DIR"
fi

write_status "running" 32 "AI分離ライブラリ（audio-separator / PyTorch）をインストールしています…"

install_with_progress() {
  /usr/bin/python3 -u - "$STATUS_FILE" "$$" "$@" <<'PY'
import json, os, re, subprocess, sys, time

status_file = sys.argv[1]
parent_pid = int(sys.argv[2])
cmd = sys.argv[3:]

def write(pct, msg):
    tmp = status_file + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump({"state": "running", "percent": int(pct), "message": msg, "pid": parent_pid, "heartbeat": time.time()}, f, ensure_ascii=False, indent=2)
    os.replace(tmp, status_file)

proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
pct = 32
seen = 0
last_write = 0.0

for raw in proc.stdout:
    sys.stdout.write(raw)
    sys.stdout.flush()
    line = raw.strip()
    msg = None
    if line.startswith("Collecting "):
        pkg = line.split()[1].split("<")[0].split(">")[0].split("=")[0]
        seen += 1
        pct = min(55, 32 + int(seen * 0.45))
        msg = f"パッケージを収集中: {pkg}"
    elif line.startswith("Downloading ") or "Downloaded " in line:
        m = re.search(r"([A-Za-z0-9_.\-]+?)(?:-\d|\s)", line.replace("Downloading ", "").replace("Downloaded ", ""))
        pkg = m.group(1) if m else "パッケージ"
        seen += 1
        pct = min(78, max(pct + 1, 45 + int(seen * 0.4)))
        msg = f"ダウンロード中: {pkg}"
    elif "Installing collected packages" in line or "Installed " in line:
        pct = 84
        msg = "パッケージを展開・インストールしています…"
    elif "Building wheel" in line:
        pct = min(82, pct + 1)
        msg = "ネイティブ拡張をビルドしています…"

    now = time.monotonic()
    if msg and (now - last_write >= 0.35 or pct >= 84):
        write(pct, msg)
        last_write = now

ret = proc.wait()
if ret != 0:
    sys.exit(ret)
PY
}

if [ -n "$UV_BIN" ]; then
  install_with_progress "$UV_BIN" pip install --python "$VENV_DIR/bin/python" -r "$REQ_FILE"
else
  install_with_progress "$VENV_DIR/bin/pip" install --progress-bar off -r "$REQ_FILE"
fi

write_status "running" 92 "エンジンの動作（PyTorch MPS）を確認しています…"
"$VENV_DIR/bin/python" -c "import torch; from audio_separator.separator import Separator; print('OK', torch.__version__, torch.backends.mps.is_available())"

if ! command -v ffmpeg >/dev/null 2>&1; then
  write_status "done" 100 "エンジン構築完了（※ffmpegが見つかりません。brew install ffmpeg で導入してください）"
else
  write_status "done" 100 "エンジンのセットアップが完了しました！モデル管理からモデルを取得するか、そのまま分離を始められます。"
fi
