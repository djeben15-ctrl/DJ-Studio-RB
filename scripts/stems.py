#!/usr/bin/env python3
"""
DJ Studio RB - offline STEM separation helper.
Run this helper before loading the generated stems into the DJ application.
Requires Python 3.8 and the pinned packages in requirements-stems.txt.
"""
import argparse
import json
import os
import shutil
import subprocess
import fcntl
import wave
import tempfile
import sys
from pathlib import Path

# Finder does not inherit the interactive shell PATH.
support = Path.home() / "Library" / "Application Support" / "DJStudioRB"
paths = [str(support / "bin"), "/usr/local/bin", "/opt/local/bin", "/opt/homebrew/bin", "/usr/bin", "/bin"]
os.environ["PATH"] = os.pathsep.join(paths + [os.environ.get("PATH", "")])
os.environ.setdefault("MODEL_PATH", str(support / "pretrained_models"))
try:
    for tool in ("ffmpeg", "ffprobe"):
        executable = shutil.which(tool)
        if not executable:
            raise RuntimeError("{} no encontrado en PATH".format(tool))
        subprocess.run([executable, "-version"], stdout=subprocess.DEVNULL,
                       stderr=subprocess.PIPE, check=True, timeout=15)
    from spleeter.separator import Separator
except Exception as exc:
    print("STEMS_ENGINE_ERROR: No se pudo cargar Spleeter: {}".format(exc), file=sys.stderr)
    sys.exit(2)


def valid_stems(folder, names):
    """Reject truncated, mismatched or silent-all WAV sets."""
    formats = []
    audible = False
    try:
        for name in names:
            with wave.open(str(folder / name), "rb") as wav:
                frames = wav.getnframes()
                channels = wav.getnchannels()
                width = wav.getsampwidth()
                rate = wav.getframerate()
                if frames < 2 or channels not in (1, 2) or width != 2 or rate <= 0:
                    return False
                formats.append((frames, channels, width, rate))
                remaining = frames
                while remaining:
                    count = min(remaining, 65536)
                    block = wav.readframes(count)
                    if len(block) != count * channels * width:
                        return False
                    audible = audible or any(block)
                    remaining -= count
        return audible and len(set(formats)) == 1
    except (OSError, EOFError, wave.Error):
        return False


def main():
    parser = argparse.ArgumentParser(description="Separate a track into vocals and accompaniment.")
    parser.add_argument("audio_file", help="Input audio file (MP3/WAV/AIFF supported by installed ffmpeg)")
    parser.add_argument("--output", help="Output directory; defaults to DJ Studio RB STEMS cache")
    parser.add_argument("--cache-root", help="Cache root; defaults to ~/Library/Application Support/DJStudioRB/STEMS")
    args = parser.parse_args()

    source = Path(os.path.abspath(os.path.expanduser(args.audio_file)))
    if not source.is_file():
        print("STEMS_ENGINE_ERROR: No existe el archivo: {}".format(source), file=sys.stderr)
        return 3

    cache_root = Path(args.cache_root).expanduser() if args.cache_root else (
        Path.home() / "Library" / "Application Support" / "DJStudioRB" / "STEMS2"
    )
    output_root = Path(args.output).expanduser() if args.output else cache_root
    output_root.mkdir(parents=True, exist_ok=True)

    stat = source.stat()
    cache_key = "{}_{}_{}".format(source.stem, stat.st_size, int(stat.st_mtime))
    target = output_root / cache_key
    # Serialize jobs for the same cache entry, including both decks.
    lock = (output_root / (cache_key + ".lock")).open("a")
    fcntl.flock(lock, fcntl.LOCK_EX)
    manifest = target / "manifest.json"
    expected = ["vocals.wav", "accompaniment.wav"]

    if manifest.is_file():
        try:
            cached = json.loads(manifest.read_text(encoding="utf-8"))
            if (cached.get("source") == str(source)
                    and cached.get("status") == "complete"
                    and cached.get("model") == "spleeter:2stems"
                    and valid_stems(target, expected)):
                print("STEMS_CACHE_HIT: {}".format(target))
                return 0
        except (OSError, ValueError):
            pass

    target.mkdir(parents=True, exist_ok=True)
    manifest.unlink(missing_ok=True)
    # Use a private staging directory so concurrent decks never read partial WAVs.
    staging = tempfile.TemporaryDirectory(prefix="stems-", dir=str(output_root))
    print("STEMS_ANALYSIS_STARTED: {}".format(source), flush=True)
    try:
        separator = Separator("spleeter:2stems", multiprocess=False)
        separator.separate_to_file(str(source), staging.name, codec="wav")
    except Exception as exc:
        print("STEMS_ENGINE_ERROR: {}".format(exc), file=sys.stderr)
        return 4

    # Spleeter writes <target>/<source-stem>/{vocals,accompaniment}.wav.
    generated = Path(staging.name) / source.stem
    mapping = {
        "vocals": generated / "vocals.wav",
        "accompaniment": generated / "accompaniment.wav",
    }
    missing = [key for key, path in mapping.items() if not path.is_file()]
    if missing:
        print("STEMS_ENGINE_ERROR: Faltan pistas: {}".format(", ".join(missing)), file=sys.stderr)
        return 5

    if not valid_stems(generated, expected):
        print("STEMS_ENGINE_ERROR: WAV incompletos o incompatibles", file=sys.stderr)
        return 6

    for key, path in mapping.items():
        final_path = target / (key + ".wav")
        path.replace(final_path)

    try:
        generated.rmdir()
    except OSError:
        pass

    data = {
        "source": str(source),
        "source_size": stat.st_size,
        "source_mtime": int(stat.st_mtime),
        "model": "spleeter:2stems",
        "sample_stems": {key: str(target / (key + ".wav")) for key in mapping},
        "status": "complete",
    }
    temp_manifest = Path(staging.name) / "manifest.json"
    temp_manifest.write_text(json.dumps(data, indent=2), encoding="utf-8")
    temp_manifest.replace(manifest)
    staging.cleanup()
    print("STEMS_READY: {}".format(target), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
