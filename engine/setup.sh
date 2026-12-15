#!/bin/bash
# StemForge one-click engine setup script (macOS / Apple Silicon)
set -e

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
  cat > "$TMP" <<EOF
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

# Prefer uv for fast, standalone Python 3.10 + dependency install
UV_BIN="$(command -v uv || true)"
PY310="$(command -v python3.10 || true)"

if [ -z "$PY310" ] && [ -z "$UV_BIN" ]; then
  write_status "running" 15 "スタンドアロンPythonインストーラー(uv)を取得しています…"
  curl -LsSf https://astral.sh/uv/install.sh | env UV_INSTALL_DIR="$ENGINE_DIR/bin" sh
  UV_BIN="$ENGINE_DIR/bin/uv"
fi

if [ -n "$UV_BIN" ]; then
  write_status "running" 30 "Python 3.10 仮想環境を作成しています…"
  "$UV_BIN" venv --python 3.10 "$VENV_DIR" --allow-existing
  write_status "running" 50 "AI分離ライブラリ（audio-separator / PyTorch）をインストールしています…（初回は数分かかります）"
  "$UV_BIN" pip install --python "$VENV_DIR/bin/python" -r "$REQ_FILE"
else
  write_status "running" 30 "Python 3.10 仮想環境を作成しています…"
  "$PY310" -m venv "$VENV_DIR"
  write_status "running" 50 "AI分離ライブラリ（audio-separator / PyTorch）をインストールしています…（初回は数分かかります）"
  "$VENV_DIR/bin/pip" install -r "$REQ_FILE"
fi

write_status "running" 90 "エンジンの動作を確認しています…"
"$VENV_DIR/bin/python" -c "import torch; from audio_separator.separator import Separator; print('OK', torch.__version__, torch.backends.mps.is_available())"

if ! command -v ffmpeg >/dev/null 2>&1; then
  write_status "done" 100 "エンジン構築完了（※ffmpegが見つかりません。brew install ffmpeg で導入してください）"
else
  write_status "done" 100 "エンジンのセットアップが完了しました！モデル管理からモデルを取得するか、そのまま分離を始められます。"
fi
