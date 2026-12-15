"""Atomic, resumable downloads: interrupted weights never appear complete."""
import os
import time
from pathlib import Path

def safe_download(self, url, output_path, *args, **kwargs):
    import requests
    from filelock import FileLock
    progress_cb = getattr(self, "_stemforge_progress_cb", None)
    path = Path(output_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with FileLock(str(path) + '.lock'):
        if path.is_file():
            return
        part = Path(str(path) + '.part')
        offset = part.stat().st_size if part.exists() else 0
        headers = {'Accept-Encoding': 'identity'}
        if offset:
            headers['Range'] = f'bytes={offset}-'
        try:
            with requests.get(url, headers=headers, stream=True, timeout=(30, 90)) as response:
                if response.status_code not in (200, 206):
                    raise RuntimeError(f'Download HTTP {response.status_code}: {path.name}')
                resume = offset > 0 and response.status_code == 206
                if resume and not response.headers.get('Content-Range', '').startswith(f'bytes {offset}-'):
                    raise RuntimeError('Invalid download range')
                if not resume:
                    offset = 0
                encoded = response.headers.get('content-encoding', '').lower() not in ('', 'identity')
                expected = 0 if encoded else int(response.headers.get('content-length', 0))
                total = (offset + expected) if expected else 0
                count = 0
                last_log = 0.0
                last_cb = 0.0
                if progress_cb:
                    progress_cb(path.name, offset, total)
                with open(part, 'ab' if resume else 'wb') as stream:
                    for chunk in response.iter_content(512 * 1024):
                        if not chunk:
                            continue
                        stream.write(chunk)
                        count += len(chunk)
                        now = time.monotonic()
                        if progress_cb and now - last_cb >= 0.4:
                            progress_cb(path.name, offset + count, total)
                            last_cb = now
                        if now - last_log > 5:
                            print(f'モデルをダウンロード中 {path.name}： {(offset+count)/1e6:.1f} / {total/1e6:.1f} MB', flush=True)
                            last_log = now
                if expected and count != expected:
                    raise RuntimeError('Incomplete download; retry to resume')
                os.replace(part, path)
                if progress_cb:
                    progress_cb(path.name, offset + count, total or (offset + count))
        except requests.RequestException as exc:
            raise RuntimeError(f'Download failed for {path.name}: {exc}') from exc
