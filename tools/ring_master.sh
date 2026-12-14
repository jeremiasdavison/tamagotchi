#!/bin/bash
# Genera las imágenes del anillo de AI Square con el mismo código que dibuja la placa (firmware/src/ring.h).
#   ./ring_master.sh [carpeta_salida]
# Salida: ai-square-ring-4096.png (sobre negro), ai-square-ring-4096-transparente.png (RGBA) y ai-square-ring-2048.png
# Requiere clang++ y Python con Pillow y numpy.
set -euo pipefail
cd "$(dirname "$0")"
OUT="${1:-../docs/brand}"
TMP="$(mktemp -d)"
mkdir -p "$OUT"
clang++ -std=c++17 -O3 -o "$TMP/ring_master" ring_master.cpp
"$TMP/ring_master" "$TMP/m.ppm" 4096 700000
python3 - "$TMP/m.ppm" "$OUT" <<'EOF'
import sys
import numpy as np
from PIL import Image
src, out = sys.argv[1], sys.argv[2]
im = Image.open(src).convert("RGB")
im.save(f"{out}/ai-square-ring-4096.png", optimize=True, compress_level=9)
a = np.asarray(im).max(axis=2)
rgba = np.zeros(a.shape + (4,), np.uint8)
rgba[..., 0], rgba[..., 1], rgba[..., 2], rgba[..., 3] = 232, 237, 247, a
Image.fromarray(rgba, "RGBA").save(f"{out}/ai-square-ring-4096-transparente.png", optimize=True, compress_level=9)
im.resize((2048, 2048), Image.LANCZOS).save(f"{out}/ai-square-ring-2048.png", optimize=True, compress_level=9)
EOF
rm -rf "$TMP"
ls -lh "$OUT"/ai-square-ring-*.png
