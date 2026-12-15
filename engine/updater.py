#!/usr/bin/env python3
"""GitHub Releases self-updater for StemForge (stdlib only, no venv required)."""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

REPO = os.environ.get("STEMFORGE_REPO", "KURENAI-beat/StemForge")
API_LATEST = f"https://api.github.com/repos/{REPO}/releases/latest"
ROOT = Path(__file__).resolve().parent
STATUS_FILE = ROOT / "update_status.json"


def parse_ver(v):
    nums = [int(x) for x in re.findall(r"\d+", str(v or ""))]
    return tuple((nums + [0, 0, 0])[:3])


def write_status(payload):
    payload["heartbeat"] = time.time()
    tmp = STATUS_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    os.replace(tmp, STATUS_FILE)


def fetch_latest_release():
    req = urllib.request.Request(
        API_LATEST,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "StemForge-Updater/1.0",
        },
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        return json.loads(resp.read().decode("utf-8"))


def find_zip_asset(release):
    for asset in release.get("assets", []):
        name = asset.get("name", "")
        if name.endswith(".zip") and "macOS" in name:
            return asset.get("browser_download_url", ""), name, int(asset.get("size", 0))
    for asset in release.get("assets", []):
        name = asset.get("name", "")
        if name.endswith(".zip"):
            return asset.get("browser_download_url", ""), name, int(asset.get("size", 0))
    return "", "", 0


def cmd_check(current_version):
    state = {
        "state": "checking",
        "current": current_version,
        "latest": current_version,
        "update_available": False,
        "percent": 0,
        "message": "最新バージョンを確認しています…",
        "pid": os.getpid(),
    }
    write_status(state)
    try:
        rel = fetch_latest_release()
        tag = rel.get("tag_name", "").lstrip("vV")
        url, asset_name, size = find_zip_asset(rel)
        avail = parse_ver(tag) > parse_ver(current_version) and bool(url)
        state.update({
            "state": "idle",
            "latest": tag or current_version,
            "update_available": avail,
            "download_url": url,
            "asset_name": asset_name,
            "release_url": rel.get("html_url", ""),
            "message": (
                f"新しいバージョン v{tag} が利用可能です。"
                if avail
                else f"最新バージョン（v{current_version}）を使用中です。"
            ),
        })
        write_status(state)
    except urllib.error.HTTPError as e:
        msg = (
            "リポジトリが非公開のため更新確認できません（Public公開後に利用可能）。"
            if e.code == 404
            else f"更新確認エラー (HTTP {e.code})"
        )
        state.update({"state": "error", "message": msg})
        write_status(state)
        sys.exit(1)
    except Exception as exc:
        state.update({"state": "error", "message": f"更新確認に失敗しました: {type(exc).__name__}"})
        write_status(state)
        sys.exit(1)


def copy_bundle_atomic(src_bundle: Path, dst_bundle: Path):
    dst_bundle.parent.mkdir(parents=True, exist_ok=True)
    staging = dst_bundle.parent / f".{dst_bundle.name}.updating"
    if staging.exists():
        shutil.rmtree(staging, ignore_errors=True)
    shutil.copytree(src_bundle, staging, symlinks=True)
    subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(staging)], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    backup = dst_bundle.parent / f".{dst_bundle.name}.old"
    if backup.exists():
        shutil.rmtree(backup, ignore_errors=True)
    if dst_bundle.exists():
        os.replace(dst_bundle, backup)
    os.replace(staging, dst_bundle)
    if backup.exists():
        shutil.rmtree(backup, ignore_errors=True)


def cmd_apply(current_version):
    state = {
        "state": "updating",
        "current": current_version,
        "latest": current_version,
        "update_available": True,
        "percent": 5,
        "message": "最新リリース情報を取得しています…",
        "pid": os.getpid(),
    }
    write_status(state)
    try:
        rel = fetch_latest_release()
        tag = rel.get("tag_name", "").lstrip("vV")
        url, asset_name, total_hint = find_zip_asset(rel)
        if not url:
            raise RuntimeError("リリースに macOS 用 ZIP が見つかりません。")

        state.update({"latest": tag, "percent": 10, "message": f"v{tag} をダウンロードしています…"})
        write_status(state)

        with tempfile.TemporaryDirectory(prefix="stemforge_update_") as tmpdir:
            tmp = Path(tmpdir)
            zip_path = tmp / (asset_name or "update.zip")

            req = urllib.request.Request(url, headers={"User-Agent": "StemForge-Updater/1.0"})
            with urllib.request.urlopen(req, timeout=60) as resp:
                total = int(resp.headers.get("Content-Length", 0)) or total_hint
                downloaded = 0
                last_write = 0.0
                with open(zip_path, "wb") as fp:
                    while True:
                        chunk = resp.read(256 * 1024)
                        if not chunk:
                            break
                        fp.write(chunk)
                        downloaded += len(chunk)
                        now = time.monotonic()
                        if now - last_write >= 0.3:
                            pct = 10 + int(60 * downloaded / total) if total else 40
                            state.update({
                                "percent": min(70, pct),
                                "message": f"v{tag} をダウンロード中… {downloaded/1e6:.1f} / {total/1e6:.1f} MB",
                            })
                            write_status(state)
                            last_write = now

            state.update({"percent": 75, "message": "展開しています…"})
            write_status(state)
            extract_dir = tmp / "extracted"
            extract_dir.mkdir()
            subprocess.run(["ditto", "-x", "-k", str(zip_path), str(extract_dir)], check=True)

            vst_list = list(extract_dir.rglob("StemForge.vst3"))
            au_list = list(extract_dir.rglob("StemForge.component"))

            state.update({"percent": 85, "message": "プラグインとエンジンを更新しています…"})
            write_status(state)

            updated_items = []
            if vst_list:
                vst_dst = Path.home() / "Library/Audio/Plug-Ins/VST3/StemForge.vst3"
                copy_bundle_atomic(vst_list[0], vst_dst)
                updated_items.append("VST3")
                # Sync bundled engine scripts without touching .venv or models/
                res_engine = vst_list[0] / "Contents/Resources/engine"
                if res_engine.is_dir():
                    for f in ("worker.py", "downloads.py", "models_cli.py", "setup.sh", "updater.py", "requirements.txt"):
                        s = res_engine / f
                        if s.is_file():
                            d = ROOT / f
                            shutil.copy2(s, d)
                            if f.endswith((".py", ".sh")):
                                os.chmod(d, 0o755)

            if au_list:
                au_dst = Path.home() / "Library/Audio/Plug-Ins/Components/StemForge.component"
                copy_bundle_atomic(au_list[0], au_dst)
                updated_items.append("AU")

            subprocess.run(["killall", "-9", "AudioComponentRegistrar"], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

            state.update({
                "state": "updated",
                "current": tag,
                "latest": tag,
                "update_available": False,
                "percent": 100,
                "message": f"v{tag} へ更新しました（{'/'.join(updated_items)}）。DAWを再起動すると反映されます。",
            })
            write_status(state)
    except Exception as exc:
        state.update({
            "state": "error",
            "percent": 0,
            "message": f"更新に失敗しました: {type(exc).__name__}: {exc}",
        })
        write_status(state)
        sys.exit(1)


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("check", "apply"):
        sp = sub.add_parser(name)
        sp.add_argument("--current", required=True)
    args = p.parse_args()
    if args.cmd == "check":
        cmd_check(args.current)
    elif args.cmd == "apply":
        cmd_apply(args.current)


if __name__ == "__main__":
    main()
