#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PACKAGE_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
APP_SUPPORT="$HOME/Library/Application Support/DJStudioRB"
VENV="$HOME/djstems-venv"
PYTHON_PKG="/tmp/python-3.8.10-macosx10.9.pkg"
PYTHON_URL="https://www.python.org/ftp/python/3.8.10/python-3.8.10-macosx10.9.pkg"

echo "DJ Studio RB - Instalador STEMS"
echo "Se requiere Internet solo para esta instalación inicial."

PYTHON_BIN=""
for candidate in /Library/Frameworks/Python.framework/Versions/3.8/bin/python3.8 /usr/local/bin/python3.8 python3.8; do
  if [ -x "$candidate" ] || command -v "$candidate" >/dev/null 2>&1; then
    resolved="$(command -v "$candidate" 2>/dev/null || printf '%s' "$candidate")"
    version="$("$resolved" -c 'import sys; print(".".join(map(str, sys.version_info[:2])))' 2>/dev/null || true)"
    if [ "$version" = "3.8" ]; then PYTHON_BIN="$resolved"; break; fi
  fi
done

if [ -z "$PYTHON_BIN" ]; then
  echo "Descargando Python 3.8.10 compatible con macOS 10.9 o posterior..."
  /usr/bin/curl -fL --retry 2 "$PYTHON_URL" -o "$PYTHON_PKG"
  echo "Se abrirá el instalador oficial de Python. macOS puede solicitar autorización."
  /usr/sbin/installer -pkg "$PYTHON_PKG" -target /
  rm -f "$PYTHON_PKG"
  PYTHON_BIN="/Library/Frameworks/Python.framework/Versions/3.8/bin/python3.8"
fi

export PATH="$APP_SUPPORT/bin:/usr/local/bin:/opt/local/bin:/opt/homebrew/bin:$PATH"
if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
  echo ""
  echo "No se encontró FFmpeg o FFprobe."
  echo "Instala FFmpeg compatible con macOS 10.13 y vuelve a ejecutar este instalador."
  echo "STEMS no se activará hasta completar ese requisito."
  exit 3
fi

if [ -x /usr/local/bin/ffmpeg ]; then export PATH="/usr/local/bin:$PATH"; fi

"$PYTHON_BIN" -m venv "$VENV"
"$VENV/bin/python" -m pip install --upgrade "pip<24.1" "setuptools<70" wheel
# Install NumPy first so legacy Numba setup.py can import it on Python 3.8 / macOS 10.13.
"$VENV/bin/python" -m pip install "numpy==1.19.5"
"$VENV/bin/python" -m pip install --no-build-isolation -r "$PACKAGE_DIR/requirements-stems.txt"

mkdir -p "$APP_SUPPORT/scripts" "$APP_SUPPORT/bin" "$APP_SUPPORT/pretrained_models"
for tool in ffmpeg ffprobe; do
  resolved="$(command -v "$tool")"
  "$resolved" -version >/dev/null
  if [ "$resolved" != "$APP_SUPPORT/bin/$tool" ]; then
    ln -sfn "$resolved" "$APP_SUPPORT/bin/$tool"
  fi
done
export MODEL_PATH="$APP_SUPPORT/pretrained_models"
cp "$SCRIPT_DIR/stems.py" "$APP_SUPPORT/scripts/stems2.py"

echo "Descargando y preparando el modelo Spleeter 2stems..."
"$VENV/bin/python" - <<'PY'
from spleeter.separator import Separator
import numpy as np
separator = Separator("spleeter:2stems", multiprocess=False)
result = separator.separate(np.zeros((44100, 2), dtype=np.float32))
assert set(result) == {"vocals", "accompaniment"}
print("STEMS_ENGINE_READY")
PY

echo ""
echo "Instalación STEMS completada."
echo "DJ Studio RB ya puede preparar separaciones localmente."
echo "Después de esta instalación, la separación y reproducción STEMS no requieren Internet."
read -r -p "Presiona Enter para cerrar..."
