#!/usr/bin/env python3
"""Model manager CLI for StemForge VST3 plugin."""
import argparse
import json
import os
import shutil
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
MODELS_DIR = ROOT / 'models'
TASK_FILE = ROOT / 'model_task.json'

CATALOG = [
    {
        'id': 'BS-Roformer-SW.ckpt',
        'name': 'BS-RoFormer SW（6ステム・標準）',
        'desc': 'ボーカル・ドラム・ベース・ギター・ピアノ・その他を高精度に分離',
        'size_hint_mb': 699,
        'recommended': True,
    },
    {
        'id': 'model_bs_roformer_ep_317_sdr_12.9755.ckpt',
        'name': 'BS-RoFormer ViperX 1297（2ステム）',
        'desc': 'ボーカルと伴奏のみを高音質に分離',
        'size_hint_mb': 639,
        'recommended': False,
    },
    {
        'id': 'bs_roformer_vocals_resurrection_unwa.ckpt',
        'name': 'BS-RoFormer Resurrection（3段階・1/3）',
        'desc': '3段階分離モードのボーカル除去モデル',
        'size_hint_mb': 639,
        'recommended': False,
    },
    {
        'id': 'model_bs_roformer_ep_937_sdr_10.5309.ckpt',
        'name': 'BS-RoFormer 1053（3段階・2/3）',
        'desc': '3段階分離モードのメロディ／リズム分離モデル',
        'size_hint_mb': 639,
        'recommended': False,
    },
    {
        'id': 'htdemucs_ft.yaml',
        'name': 'Demucs v4 Fine-tuned（4ステム）',
        'desc': 'ボーカル・ドラム・ベース・その他の定番4ステム分離',
        'size_hint_mb': 320,
        'recommended': False,
    },
]


def write_task(payload):
    payload['heartbeat'] = time.time()
    tmp = TASK_FILE.with_suffix('.tmp')
    tmp.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding='utf-8')
    os.replace(tmp, TASK_FILE)


def model_installed_info(model_id):
    p = MODELS_DIR / model_id
    if p.is_file():
        size_mb = round(p.stat().st_size / 1e6, 1)
        return True, size_mb
    return False, 0.0


def cmd_status():
    MODELS_DIR.mkdir(parents=True, exist_ok=True)
    items = []
    for entry in CATALOG:
        installed, size_mb = model_installed_info(entry['id'])
        item = dict(entry)
        item['installed'] = installed
        item['size_mb'] = size_mb
        items.append(item)
    search_paths = [str(ROOT / 'bin')]
    if sys.platform != 'win32':
        search_paths.extend(['/opt/homebrew/bin', '/usr/local/bin'])
    search_paths.append(os.environ.get('PATH', ''))
    ffmpeg_path = shutil.which('ffmpeg', path=os.pathsep.join(search_paths))
    out = {
        'models_dir': str(MODELS_DIR),
        'ffmpeg': ffmpeg_path or '',
        'models': items,
    }
    print(json.dumps(out, ensure_ascii=False))


def cmd_download(model_id):
    valid = {m['id'] for m in CATALOG}
    if model_id not in valid:
        write_task({'state': 'error', 'model': model_id, 'message': f'不明なモデルです: {model_id}', 'pid': os.getpid()})
        sys.exit(1)

    MODELS_DIR.mkdir(parents=True, exist_ok=True)
    state = {
        'state': 'running',
        'model': model_id,
        'downloaded_mb': 0.0,
        'total_mb': 0.0,
        'percent': 0,
        'message': f'{model_id} のダウンロードを準備しています…',
        'pid': os.getpid(),
    }
    write_task(state)

    try:
        sys.path.insert(0, str(ROOT))
        from audio_separator.separator import Separator
        from downloads import safe_download

        def on_progress(filename, downloaded, total):
            dl_mb = round(downloaded / 1e6, 1)
            tot_mb = round(total / 1e6, 1) if total else 0.0
            pct = int(min(99, (downloaded * 100) / total)) if total > 0 else 0
            state['downloaded_mb'] = dl_mb
            state['total_mb'] = tot_mb
            state['percent'] = pct
            if total > 0:
                state['message'] = f'{filename} をダウンロード中… {dl_mb:.1f} / {tot_mb:.1f} MB ({pct}%)'
            else:
                state['message'] = f'{filename} をダウンロード中… {dl_mb:.1f} MB'
            write_task(state)

        class ProgressSeparator(Separator):
            download_file_if_not_exists = safe_download

        sep = ProgressSeparator(model_file_dir=str(MODELS_DIR))
        sep._stemforge_progress_cb = on_progress
        sep.download_model_files(model_id)

        state['state'] = 'done'
        state['percent'] = 100
        state['message'] = f'{model_id} のダウンロードが完了しました。'
        write_task(state)
    except Exception as exc:
        state['state'] = 'error'
        state['message'] = f'ダウンロードに失敗しました: {type(exc).__name__}: {exc}'
        write_task(state)
        sys.exit(1)


def cmd_delete(model_id):
    valid = {m['id'] for m in CATALOG}
    if model_id not in valid:
        sys.exit(1)
    stem = Path(model_id).stem
    for p in MODELS_DIR.glob(f'{stem}*'):
        if p.is_file():
            try:
                p.unlink()
            except Exception:
                pass
    p = MODELS_DIR / model_id
    if p.is_file():
        p.unlink()
    for suffix in ('.part', '.lock'):
        extra = Path(str(p) + suffix)
        if extra.is_file():
            extra.unlink()
    cmd_status()


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest='cmd', required=True)
    sub.add_parser('status')
    dl = sub.add_parser('download')
    dl.add_argument('model')
    rm = sub.add_parser('delete')
    rm.add_argument('model')
    args = parser.parse_args()

    if args.cmd == 'status':
        cmd_status()
    elif args.cmd == 'download':
        cmd_download(args.model)
    elif args.cmd == 'delete':
        cmd_delete(args.model)


if __name__ == '__main__':
    main()
