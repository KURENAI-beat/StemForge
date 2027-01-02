#!/usr/bin/env python3
"""StemForge offline inference worker; one process per immutable job directory."""
import argparse, gc, hashlib, json, math, os, shutil, signal, subprocess, sys, threading, time, traceback
from pathlib import Path
ROOT = Path(__file__).resolve().parent
_extra_paths = [str(ROOT / 'bin')]
if sys.platform != 'win32':
    _extra_paths.extend(['/opt/homebrew/bin', '/usr/local/bin', '/usr/bin', '/bin'])
os.environ['PATH'] = os.pathsep.join(_extra_paths + [os.environ.get('PATH', '')])
os.environ.setdefault('PYTORCH_ENABLE_MPS_FALLBACK', '1')
os.environ.setdefault('TORCH_HOME', str(ROOT / 'models' / 'torch'))
os.environ.setdefault('NUMBA_CACHE_DIR', str(ROOT / 'cache'))

# Mode 1: BS-Roformer-SW 6-stem + custom mixes (Keys/Piano/Bass/Brass, etc.)
# Mode 2: Three-stage RoFormer Pipeline (Resurrection Vocals -> 1053 Drum-Bass + Melodic Keys/Piano/Brass)
# Mode 3: BS-RoFormer ViperX 1297 (2-stem Vocals + Instrumental)
# Mode 4: Fine-tuned Demucs 4-stem (shifts=1) + custom mixes
MODELS = {
    1: ['BS-Roformer-SW.ckpt'],
    2: ['bs_roformer_vocals_resurrection_unwa.ckpt', 'model_bs_roformer_ep_937_sdr_10.5309.ckpt', 'BS-Roformer-SW.ckpt'],
    3: ['model_bs_roformer_ep_317_sdr_12.9755.ckpt'],
    4: ['htdemucs_ft.yaml'],
}

def atomic_json(path, value):
    tmp = path.with_suffix('.tmp')
    tmp.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')
    os.replace(tmp, path)

def align_audio(audio, source_rate, target_rate, frames):
    import numpy as np
    from scipy.signal import resample_poly
    if source_rate != target_rate:
        gcd = math.gcd(source_rate, target_rate)
        audio = resample_poly(audio, target_rate // gcd, source_rate // gcd, axis=0)
    audio = audio[:frames]
    if len(audio) < frames:
        audio = np.pad(audio, ((0, frames - len(audio)), (0, 0)))
    audio = np.asarray(audio, dtype=np.float32)
    if not np.isfinite(audio).all():
        raise ValueError('Model returned NaN or infinity')
    return audio

def write_stem(folder, filename, audio, rate, outputs):
    import numpy as np
    import soundfile as sf
    target = folder / filename
    tmp = target.with_suffix('.partial.wav')
    sf.write(tmp, audio, rate, subtype='FLOAT')
    os.replace(tmp, target)
    outputs.append({
        'file': target.name,
        'frames': int(len(audio)),
        'sample_rate': int(rate),
        'peak': float(np.max(np.abs(audio))) if len(audio) else 0.0
    })

def extract_stem_label(filename):
    low = filename.lower()
    for tag, canonical in [
        ('(no drum-bass)', 'No_Drum_Bass'),
        ('(drum-bass)', 'Drum_Bass'),
        ('(vocals)', 'Vocals'),
        ('(instrumental)', 'Instrumental'),
        ('(drums)', 'Drums'),
        ('(bass)', 'Bass'),
        ('(guitar)', 'Guitar'),
        ('(piano)', 'Piano'),
        ('(other)', 'Other'),
    ]:
        if tag in low:
            return canonical
    return None

STEM_NAMES = {'Vocals', 'Drums', 'Bass', 'Guitar', 'Piano', 'Other', 'Instrumental'}
SUPPORTED = {1: STEM_NAMES, 2: STEM_NAMES, 3: {'Vocals', 'Instrumental'},
             4: {'Vocals', 'Drums', 'Bass', 'Other', 'Instrumental'}}

def selected_stems_for_job(job, mode):
    selection = job.get('selected_stems')
    if selection is None:
        return None  # Legacy jobs retain their original complete output contract.
    if not isinstance(selection, list) or not selection or any(not isinstance(x, str) for x in selection):
        raise ValueError('取り出す楽器を1つ以上選んでください。')
    if not set(selection) <= SUPPORTED[mode]:
        raise ValueError('この分離方式では選択した楽器に対応していません。分離方式を自動にしてください。')
    return set(selection)


def run(job_path):
    job_path = Path(job_path).resolve()
    folder = job_path.parent
    job = json.loads(job_path.read_text(encoding='utf-8'))
    mode = int(job.get('mode', 1))
    if mode not in MODELS:
        raise ValueError(f'Unknown mode: {mode}')
    source = Path(job['input']).resolve()
    started = time.monotonic()
    state = {'state': 'running', 'message': '分離エンジンを起動しています…', 'pid': os.getpid(), 'models': MODELS[mode]}
    state_lock = threading.Lock()
    finished = threading.Event()
    scratch = folder / 'processing'

    def update(message=None, **fields):
        with state_lock:
            if message and message != state.get('message'):
                state.setdefault('events', []).append({'message': message, 'seconds': round(time.monotonic() - started, 1)})
                state['events'] = state['events'][-20:]
            if message:
                state['message'] = message
            state.update(fields)
            state['elapsed_seconds'] = round(time.monotonic() - started, 1)
            state['heartbeat'] = time.time()
            atomic_json(folder / 'status.json', state)

    update()

    def watch():
        while not finished.wait(1):
            if (folder / 'cancel').exists():
                update('中止しました。途中のファイルは完成した音源ではありません。', state='cancelled')
                os._exit(130)
            update()

    threading.Thread(target=watch, daemon=True).start()
    try:
        selected = selected_stems_for_job(job, mode)
        if not source.is_file():
            raise FileNotFoundError(source)
        import numpy as np
        import soundfile as sf
        import torch
        from audio_separator.separator import Separator
        from filelock import FileLock
        from downloads import safe_download

        class SafeSeparator(Separator):
            download_file_if_not_exists = safe_download

        torch.set_num_threads(4)
        np.random.seed(42)
        torch.manual_seed(42)
        import random
        random.seed(42)
        if torch.cuda.is_available():
            state['device'] = 'cuda'
        elif hasattr(torch.backends, 'mps') and torch.backends.mps.is_available():
            state['device'] = 'mps'
        else:
            state['device'] = 'cpu'
        print('Device:', state['device'], 'torch:', torch.__version__, flush=True)

        update('ほかの分離処理が終わるまで待機しています…')
        with FileLock(str(ROOT / 'engine.lock')):
            scratch.mkdir(exist_ok=True)
            update('音源を読み込んでいます…')
            decoded = scratch / 'original.wav'
            ffmpeg_bin = shutil.which('ffmpeg')
            if not ffmpeg_bin:
                raise RuntimeError('ffmpegが見つかりません。エンジンを再セットアップするか ffmpeg を導入してください。')
            subprocess.run([
                ffmpeg_bin, '-nostdin', '-v', 'error', '-y',
                '-i', str(source), '-vn', '-ac', '2', '-c:a', 'pcm_f32le', str(decoded)
            ], check=True)
            original, rate = sf.read(decoded, dtype='float32', always_2d=True)
            frames = len(original)
            if frames == 0:
                raise ValueError('Empty audio file')
            target_frames = round(frames * 44100 / rate)
            prepared = align_audio(original, rate, 44100, target_frames)
            input_wav = scratch / 'input.wav'
            sf.write(input_wav, prepared, 44100, subtype='FLOAT')
            del original, prepared

            def make_separator(roformer_overlap=4):
                return SafeSeparator(
                    model_file_dir=str(ROOT / 'models'),
                    output_dir=str(scratch),
                    output_format='WAV',
                    use_soundfile=True,
                    normalization_threshold=1.0,
                    sample_rate=44100,
                    use_autocast=False,
                    mdxc_params={
                        'segment_size': 256,
                        'override_model_segment_size': False,
                        'batch_size': 1,
                        'overlap': roformer_overlap,
                        'pitch_shift': 0
                    },
                    demucs_params={
                        'segment_size': 'Default',
                        'shifts': 1,
                        'overlap': 0.25,
                        'segments_enabled': True
                    }
                )

            outputs = []
            stems_aligned = {}
            def emit(filename, audio, rate, outputs):
                if selected is None or Path(filename).stem in selected:
                    write_stem(folder, filename, audio, rate, outputs)


            if mode == 1:
                update('6ステム分離モデルを読み込んでいます…')
                sep = make_separator(roformer_overlap=4)
                sep.load_model(model_filename='BS-Roformer-SW.ckpt')
                update('ボーカル・ドラム・ベース・ギター・ピアノ・その他に分離しています…')
                result = sep.separate(str(input_wav))
                update('6ステムと楽器ミックスをWAVに書き出しています…')
                for index, name in enumerate(result):
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    audio, sr = sf.read(path, dtype='float32', always_2d=True)
                    audio = align_audio(audio, sr, rate, frames)
                    label = extract_stem_label(path.name) or f'Stem_{index+1}'
                    stems_aligned[label] = audio
                    emit(f'{label}.wav', audio, rate, outputs)

                # Build phase-coherent custom mixes directly from the 6 stems
                if selected is None and all(k in stems_aligned for k in ('Piano', 'Bass', 'Other')):
                    # Keys/Synth/Brass (Other) + Piano + Bass
                    mix_kpbb = stems_aligned['Piano'] + stems_aligned['Other'] + stems_aligned['Bass']
                    emit('Mix_Keys_Piano_Bass_Brass.wav', mix_kpbb, rate, outputs)
                if selected is None and all(k in stems_aligned for k in ('Piano', 'Other')):
                    # Keys/Synth/Brass (Other) + Piano (no bass)
                    mix_kpb = stems_aligned['Piano'] + stems_aligned['Other']
                    emit('Mix_Keys_Piano_Brass_NoBass.wav', mix_kpb, rate, outputs)
                if selected is None and all(k in stems_aligned for k in ('Piano', 'Bass', 'Other', 'Guitar')):
                    # Full harmonic backing without drums or vocals
                    mix_nodrum = stems_aligned['Piano'] + stems_aligned['Other'] + stems_aligned['Bass'] + stems_aligned['Guitar']
                    emit('Mix_Backing_NoDrums_NoVocals.wav', mix_nodrum, rate, outputs)

            elif mode == 2:
                # Stage 1: Ultra-clean Vocal removal using BS-Roformer Resurrection
                update('1/3：ボーカルと伴奏を分離しています…')
                sep1 = make_separator(roformer_overlap=4)
                sep1.load_model(model_filename='bs_roformer_vocals_resurrection_unwa.ckpt')
                res1 = sep1.separate(str(input_wav))
                inst_path = None
                for name in res1:
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    label = extract_stem_label(path.name)
                    if label == 'Vocals':
                        audio, sr = sf.read(path, dtype='float32', always_2d=True)
                        stems_aligned['Vocals'] = align_audio(audio, sr, rate, frames)
                        emit('Vocals.wav', stems_aligned['Vocals'], rate, outputs)
                    elif label in ('Instrumental', 'Other'):
                        inst_path = path
                        audio, sr = sf.read(path, dtype='float32', always_2d=True)
                        stems_aligned['Instrumental'] = align_audio(audio, sr, rate, frames)
                        emit('Instrumental.wav', stems_aligned['Instrumental'], rate, outputs)

                if inst_path is None or 'Vocals' not in stems_aligned:
                    raise RuntimeError('Stage 1 did not return both vocals and instrumental')
                del sep1
                gc.collect()
                if torch.cuda.is_available(): torch.cuda.empty_cache()
                if hasattr(torch.backends, 'mps') and torch.backends.mps.is_available(): torch.mps.empty_cache()

                # Stage 2: Separate Instrumental into (Melodic: Keys/Piano/Brass/Guitar) and (Rhythm: Drum-Bass)
                update('2/3：伴奏からドラム・ベースと残りの楽器を分離しています…')
                sep2 = make_separator(roformer_overlap=4)
                sep2.load_model(model_filename='model_bs_roformer_ep_937_sdr_10.5309.ckpt')
                res2 = sep2.separate(str(inst_path))
                for name in res2:
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    label = extract_stem_label(path.name)
                    audio, sr = sf.read(path, dtype='float32', always_2d=True)
                    aligned = align_audio(audio, sr, rate, frames)
                    if label == 'No_Drum_Bass':
                        stems_aligned['No_Drum_Bass'] = aligned
                        emit('Melodic_Keys_Piano_Brass_Guitar.wav', aligned, rate, outputs)
                    elif label == 'Drum_Bass':
                        stems_aligned['Drum_Bass'] = aligned
                        emit('Drum_Bass.wav', aligned, rate, outputs)

                if not all(k in stems_aligned for k in ('No_Drum_Bass', 'Drum_Bass')):
                    raise RuntimeError('Stage 2 did not return both rhythm and melodic stems')
                del sep2
                gc.collect()
                if torch.cuda.is_available(): torch.cuda.empty_cache()
                if hasattr(torch.backends, 'mps') and torch.backends.mps.is_available(): torch.mps.empty_cache()

                # Stage 3: Extract clean Bass, Drums, Piano, Guitar, Other from Instrumental using BS-Roformer-SW
                update('3/3：伴奏をベース・ドラム・ピアノ・ギター・その他に分離しています…')
                sep3 = make_separator(roformer_overlap=4)
                sep3.load_model(model_filename='BS-Roformer-SW.ckpt')
                res3 = sep3.separate(str(inst_path))
                for name in res3:
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    label = extract_stem_label(path.name)
                    if label in ('Bass', 'Drums', 'Piano', 'Guitar', 'Other'):
                        audio, sr = sf.read(path, dtype='float32', always_2d=True)
                        aligned = align_audio(audio, sr, rate, frames)
                        stems_aligned[label] = aligned
                        emit(f'{label}.wav', aligned, rate, outputs)

                if selected is None and 'No_Drum_Bass' in stems_aligned and 'Bass' in stems_aligned:
                    # Ultra-crisp Melodic (No_Drum_Bass) + Bass -> Keys, Piano, Brass, Guitar, Bass!
                    emit('Mix_Melodic_Plus_Bass.wav', stems_aligned['No_Drum_Bass'] + stems_aligned['Bass'], rate, outputs)
                if selected is None and all(k in stems_aligned for k in ('Piano', 'Bass', 'Other')):
                    emit('Mix_Keys_Piano_Bass_Brass.wav', stems_aligned['Piano'] + stems_aligned['Other'] + stems_aligned['Bass'], rate, outputs)

            elif mode == 3:
                update('ボーカル・伴奏の分離モデルを読み込んでいます…')
                sep = make_separator(roformer_overlap=4)
                sep.load_model(model_filename='model_bs_roformer_ep_317_sdr_12.9755.ckpt')
                update('ボーカルと伴奏を分離しています…')
                result = sep.separate(str(input_wav))
                update('長さを揃えて32-bit float WAVを書き出しています…')
                for index, name in enumerate(result):
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    audio, sr = sf.read(path, dtype='float32', always_2d=True)
                    audio = align_audio(audio, sr, rate, frames)
                    label = extract_stem_label(path.name) or ('Vocals' if 'vocals' in path.name.lower() else 'Instrumental')
                    emit(f'{label}.wav', audio, rate, outputs)

            elif mode == 4:
                update('4ステム分離モデルを読み込んでいます…')
                sep = make_separator()
                sep.load_model(model_filename='htdemucs_ft.yaml')
                update('ボーカル・ドラム・ベース・その他に分離しています…')
                result = sep.separate(str(input_wav))
                update('長さを揃えて32-bit float WAVを書き出しています…')
                for index, name in enumerate(result):
                    path = Path(name) if Path(name).is_absolute() else (scratch / name)
                    audio, sr = sf.read(path, dtype='float32', always_2d=True)
                    audio = align_audio(audio, sr, rate, frames)
                    label = extract_stem_label(path.name) or f'Stem_{index+1}'
                    stems_aligned[label] = audio
                    emit(f'{label}.wav', audio, rate, outputs)
                if selected is None and all(k in stems_aligned for k in ('Bass', 'Other')):
                    emit('Mix_Bass_And_Other_Keys_Brass.wav', stems_aligned['Bass'] + stems_aligned['Other'], rate, outputs)

            if selected and 'Instrumental' in selected and not any(x['file'] == 'Instrumental.wav' for x in outputs):
                parts = ['Bass', 'Drums', 'Other'] + (['Guitar', 'Piano'] if mode == 1 else [])
                if not all(part in stems_aligned for part in parts):
                    raise RuntimeError('伴奏の生成に必要なパートが揃いませんでした。')
                emit('Instrumental.wav', sum(stems_aligned[part] for part in parts), rate, outputs)
            required = {
                1: {'Bass.wav', 'Drums.wav', 'Other.wav', 'Vocals.wav', 'Guitar.wav', 'Piano.wav',
                    'Mix_Keys_Piano_Bass_Brass.wav', 'Mix_Keys_Piano_Brass_NoBass.wav', 'Mix_Backing_NoDrums_NoVocals.wav'},
                2: {'Vocals.wav', 'Instrumental.wav', 'Melodic_Keys_Piano_Brass_Guitar.wav', 'Drum_Bass.wav',
                    'Bass.wav', 'Drums.wav', 'Piano.wav', 'Guitar.wav', 'Other.wav', 'Mix_Melodic_Plus_Bass.wav', 'Mix_Keys_Piano_Bass_Brass.wav'},
                3: {'Vocals.wav', 'Instrumental.wav'},
                4: {'Bass.wav', 'Drums.wav', 'Other.wav', 'Vocals.wav', 'Mix_Bass_And_Other_Keys_Brass.wav'}
            }[mode]
            if selected is not None:
                required = {stem + '.wav' for stem in selected}
            actual = [item['file'] for item in outputs]
            if set(actual) != required or len(actual) != len(required):
                raise RuntimeError(f'Incomplete or duplicate stems: expected {sorted(required)}, got {actual}')
            manifest = {
                'source': str(source),
                'mode': mode,
                'selected_stems': sorted(selected) if selected is not None else None,
                'models': MODELS[mode],
                'outputs': outputs,
                'seconds': round(time.monotonic() - started, 2),
                'device': state['device'],
                'precision': 'float32',
                'audio_separator': '0.47.1',
                'source_frames': frames,
                'source_rate': rate,
                'settings': {'roformer_overlap': 4, 'demucs_shifts': 1, 'demucs_overlap': 0.25},
                'note': 'Inference at 44100 Hz, resampled and length-aligned to decoded source. Custom mixes are sums of time-aligned estimates; Other is not an isolated brass or keyboard stem. Library peak protection may attenuate stems above 1.0.'
            }
            atomic_json(folder / 'manifest.json', manifest)
            shutil.rmtree(scratch, ignore_errors=True)
            finished.set()
            update(f'分離完了 — {len(outputs)}ファイル ／ {round(time.monotonic() - started)}秒', state='done', outputs=outputs)
    except BaseException as exc:
        finished.set()
        shutil.rmtree(scratch, ignore_errors=True)
        traceback.print_exc()
        friendly = '分離できませんでした。詳細ログを確認してもう一度お試しください。'
        if isinstance(exc, FileNotFoundError): friendly = '音源が見つかりません。ファイルを選び直してください。'
        elif isinstance(exc, ValueError): friendly = str(exc)
        elif isinstance(exc, subprocess.CalledProcessError): friendly = 'この音源を読み込めませんでした。WAVやMP3などの音声ファイルを選んでください。'
        elif 'memory' in str(exc).lower(): friendly = 'メモリが足りません。ほかのアプリを閉じてもう一度お試しください。'
        update(friendly, state='error', detail=f'{type(exc).__name__}: {exc}')
        return 1
    return 0

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--job', required=True)
    args = parser.parse_args()
    folder = Path(args.job).resolve().parent
    with open(folder / 'engine.log', 'a', buffering=1, encoding='utf-8', errors='replace') as log:
        try:
            os.dup2(log.fileno(), 1)
            os.dup2(log.fileno(), 2)
        except OSError:
            pass
        sys.stdout = log
        sys.stderr = log
        sys.exit(run(args.job))
