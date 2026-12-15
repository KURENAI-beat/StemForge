"""Atomic, resumable downloads: interrupted weights never appear complete."""
import os
import time
from pathlib import Path

def safe_download(self, url, output_path, *args, **kwargs):
    import requests
    from filelock import FileLock
    path=Path(output_path)
    path.parent.mkdir(parents=True,exist_ok=True)
    with FileLock(str(path)+'.lock'):
        if path.is_file(): return
        part=Path(str(path)+'.part')
        offset=part.stat().st_size if part.exists() else 0
        headers={'Accept-Encoding':'identity'}
        if offset: headers['Range']=f'bytes={offset}-'
        try:
            with requests.get(url,headers=headers,stream=True,timeout=(30,90)) as response:
                if response.status_code not in (200,206):
                    raise RuntimeError(f'Download HTTP {response.status_code}: {path.name}')
                resume=offset>0 and response.status_code==206
                if resume and not response.headers.get('Content-Range','').startswith(f'bytes {offset}-'):
                    raise RuntimeError('Invalid download range')
                if not resume: offset=0
                encoded=response.headers.get('content-encoding','').lower() not in ('','identity')
                expected=0 if encoded else int(response.headers.get('content-length',0))
                count=0;last=0
                with open(part,'ab' if resume else 'wb') as stream:
                    for chunk in response.iter_content(1024*1024):
                        stream.write(chunk);count+=len(chunk)
                        if time.monotonic()-last>5:
                            print(f'モデルをダウンロード中 {path.name}： {(offset+count)/1e6:.1f} / {(offset+expected)/1e6:.1f} MB',flush=True)
                            last=time.monotonic()
                if expected and count!=expected: raise RuntimeError('Incomplete download; retry to resume')
                os.replace(part,path)
        except requests.RequestException as exc:
            raise RuntimeError(f'Download failed for {path.name}: {exc}') from exc
