#!/usr/bin/env python3
"""GitHub Releases self-updater for StemForge (macOS & Windows, stdlib only)."""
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
import zipfile
from pathlib import Path

IS_WIN = sys.platform == "win32"
REPO = os.environ.get("STEMFORGE_REPO", "KURENAI-beat/StemForge")
API_LATEST = f"https://api.github.com/repos/{REPO}/releases/latest"
ROOT = Path(__file__).resolve().parent
STATUS_FILE = ROOT / "update_status.json"
ENGINE_SCRIPTS = ("worker.py", "downloads.py", "models_cli.py", "setup.sh", "setup.ps1", "updater.py", "requirements.txt")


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
            "User-Agent": "StemForge-Updater/1.2",
        },
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        return json.loads(resp.read().decode("utf-8"))


def find_zip_asset(release):
    platform_tokens = ("windows", "win") if IS_WIN else ("macos", "mac", "darwin")
    for asset in release.get("assets", []):
        name = asset.get("name", "")
        low = name.lower()
        if low.endswith(".zip") and any(tok in low for tok in platform_tokens):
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
        url, asset_name, _ = find_zip_asset(rel)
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
    # Clean up previous .old backups if unlocked
    for old in dst_bundle.parent.glob(f".{dst_bundle.name}.old*"):
        shutil.rmtree(old, ignore_errors=True)

    if IS_WIN and dst_bundle.exists():
        # On Windows, an in-use DLL cannot be deleted, but it CAN be renamed!
        for dll in dst_bundle.rglob("*.vst3"):
            if dll.is_file():
                try:
                    os.replace(dll, dll.with_suffix(f".vst3.old_{int(time.time())}"))
                except OSError:
                    pass
        shutil.copytree(src_bundle, dst_bundle, dirs_exist_ok=True)
        for old_dll in dst_bundle.rglob("*.old_*"):
            try:
                old_dll.unlink()
            except OSError:
                pass
        return

    staging = dst_bundle.parent / f".{dst_bundle.name}.updating"
    if staging.exists():
        shutil.rmtree(staging, ignore_errors=True)
    shutil.copytree(src_bundle, staging, symlinks=True)
    if not IS_WIN:
        subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(staging)], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    backup = dst_bundle.parent / f".{dst_bundle.name}.old_{int(time.time())}"
    if dst_bundle.exists():
        os.replace(dst_bundle, backup)
    os.replace(staging, dst_bundle)
    if backup.exists():
        shutil.rmtree(backup, ignore_errors=True)


def windows_vst3_targets(hint_bundle: str):
    targets = []
    if hint_bundle:
        p = Path(hint_bundle)
        if p.name.lower() == "stemforge.vst3":
            targets.append(p)
    common_pf = Path(os.environ.get("COMMONPROGRAMFILES", r"C:\Program Files\Common Files")) / "VST3/StemForge.vst3"
    local_vst3 = Path(os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local"))) / "Programs/Common/VST3/StemForge.vst3"
    if common_pf.exists() and common_pf not in targets:
        targets.append(common_pf)
    if local_vst3.exists() and local_vst3 not in targets:
        targets.append(local_vst3)
    if not targets:
        targets.append(local_vst3)
    return targets


def cmd_apply(current_version, bundle_hint=""):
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
            os_label = "Windows" if IS_WIN else "macOS"
            raise RuntimeError(f"リリースに {os_label} 用 ZIP が見つかりません。")

        state.update({"latest": tag, "percent": 10, "message": f"v{tag} をダウンロードしています…"})
        write_status(state)

        with tempfile.TemporaryDirectory(prefix="stemforge_update_") as tmpdir:
            tmp = Path(tmpdir)
            zip_path = tmp / (asset_name or "update.zip")

            req = urllib.request.Request(url, headers={"User-Agent": "StemForge-Updater/1.2"})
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
            if IS_WIN:
                with zipfile.ZipFile(zip_path, "r") as zf:
                    zf.extractall(extract_dir)
            else:
                subprocess.run(["ditto", "-x", "-k", str(zip_path), str(extract_dir)], check=True)

            vst_list = [p for p in extract_dir.rglob("StemForge.vst3") if p.is_dir()]
            au_list = [p for p in extract_dir.rglob("StemForge.component") if p.is_dir()]

            state.update({"percent": 85, "message": "プラグインとエンジンを更新しています…"})
            write_status(state)

            updated_items = []
            if vst_list:
                src_vst = vst_list[0]
                if IS_WIN:
                    installed_any = False
                    for dst in windows_vst3_targets(bundle_hint):
                        try:
                            copy_bundle_atomic(src_vst, dst)
                            installed_any = True
                        except PermissionError:
                            continue
                    if not installed_any:
                        fallback = Path(os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local"))) / "Programs/Common/VST3/StemForge.vst3"
                        copy_bundle_atomic(src_vst, fallback)
                else:
                    vst_dst = Path.home() / "Library/Audio/Plug-Ins/VST3/StemForge.vst3"
                    copy_bundle_atomic(src_vst, vst_dst)
                updated_items.append("VST3")

                res_engine = src_vst / "Contents/Resources/engine"
                if res_engine.is_dir():
                    for f in ENGINE_SCRIPTS:
                        s = res_engine / f
                        if s.is_file():
                            d = ROOT / f
                            shutil.copy2(s, d)
                            if not IS_WIN and f.endswith((".py", ".sh")):
                                os.chmod(d, 0o755)

            if not IS_WIN and au_list:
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
                "message": f"v{tag} へ更新しました（{'/'.join(updated_items) or 'Engine'}）。DAWを再起動すると反映されます。",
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
        sp.add_argument("--bundle", default="")
    args = p.parse_args()
    if args.cmd == "check":
        cmd_check(args.current)
    elif args.cmd == "apply":
        cmd_apply(args.current, args.bundle)


if __name__ == "__main__":
    main()
