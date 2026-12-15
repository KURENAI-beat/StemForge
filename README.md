# StemForge (Engine Backup)

Studio One / macOS (Apple Silicon) 向けの AI ステム分離プラグイン **StemForge** のバックエンド分離エンジンです。

## 構成
- `engine/worker.py`: ジョブ（`job.json`）を受け取り、Apple Silicon MPS でステム分離・長さ揃え・32-bit float WAV 書き出しを行うワーカー
- `engine/downloads.py`: レジューム対応のアトミックなモデルダウンローダー
- `engine/requirements.txt`: Python 依存パッケージ定義

## 環境再構築手順（macOS / Apple Silicon）

`StemForge.vst3` は以下のパスにエンジンがある前提で起動します：
`/Users/kurenai/Documents/Codex/2026-10-25/f/outputs/StemForge/engine/`

```bash
cd /Users/kurenai/Documents/Codex/2026-10-25/f/outputs/StemForge
/opt/homebrew/bin/python3.10 -m venv engine/.venv
engine/.venv/bin/pip install -r engine/requirements.txt
```

※モデルファイル（`BS-Roformer-SW.ckpt` 等）は初回実行時に `engine/models/` へ自動ダウンロードされます。
