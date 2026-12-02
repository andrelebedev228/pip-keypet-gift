#!/usr/bin/env python3
"""Pack photos into private/photos.c for the "Фото" app.

    python3 tools/photos.py            # looks in private/photos/*.jpg|png
    python3 tools/photos.py my/dir     # another folder

Each image is cropped to a square, converted to 466x466 and Floyd-Steinberg dithered to one bit. The
caption is the file name without the extension, underscores become spaces. Keep the pack under ~20 images
(or ~550 KB): the app image has about 1.6 MB free, and the firmware also holds fonts and the AI stack.
"""
import os, sys
from PIL import Image, ImageOps

SIZE = 466
OUT = os.path.join(os.path.dirname(__file__), "..", "private", "photos.c")
RESAMPLE = getattr(Image, "Resampling", Image).LANCZOS

def pack(path):
    im = ImageOps.exif_transpose(Image.open(path)).convert("L")
    w, h = im.size
    s = max(SIZE / w, SIZE / h)
    im = im.resize((max(SIZE, round(w * s)), max(SIZE, round(h * s))), RESAMPLE)
    w, h = im.size
    im = im.crop(((w - SIZE) // 2, (h - SIZE) // 2, (w - SIZE) // 2 + SIZE, (h - SIZE) // 2 + SIZE))
    px = im.load()
    # Floyd-Steinberg, in place, one channel
    for y in range(SIZE):
        for x in range(SIZE):
            old = px[x, y]
            new = 255 if old > 127 else 0
            px[x, y] = new
            err = old - new
            if x + 1 < SIZE: px[x + 1, y] = max(0, min(255, px[x + 1, y] + err * 7 // 16))
            if y + 1 < SIZE:
                if x > 0: px[x - 1, y + 1] = max(0, min(255, px[x - 1, y + 1] + err * 3 // 16))
                px[x, y + 1] = max(0, min(255, px[x, y + 1] + err * 5 // 16))
                if x + 1 < SIZE: px[x + 1, y + 1] = max(0, min(255, px[x + 1, y + 1] + err * 1 // 16))
    stride = (SIZE + 7) // 8
    out = bytearray(stride * SIZE)
    for y in range(SIZE):
        for x in range(SIZE):
            if px[x, y]:
                out[y * stride + (x >> 3)] |= 1 << (7 - (x & 7))
    return bytes(out), stride

def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'

def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "private", "photos")
    files = []
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if name.lower().endswith((".jpg", ".jpeg", ".png", ".webp")):
            files.append(os.path.join(folder, name))
    if not files:
        print(f"нет фото в {folder}")
        return 1
    if len(files) > 24:
        print(f"беру первые 24 из {len(files)}")
        files = files[:24]
    pieces = ['/* made by tools/photos.py — do not edit */', '#include "photos.h"', '']
    entries = []
    total = 0
    for i, path in enumerate(files):
        bits, stride = pack(path)
        total += len(bits)
        cap = os.path.splitext(os.path.basename(path))[0].replace('_', ' ')[:60]
        pieces.append(f"static const uint8_t p{i}[] = {{")
        for at in range(0, len(bits), 24):
            pieces.append("    " + ",".join(str(b) for b in bits[at:at + 24]) + ",")
        pieces.append("};")
        entries.append(f'    {{{SIZE}, {SIZE}, {stride}, p{i}, {cstr(cap)}}},')
    pieces.append("")
    pieces.append("const photo_t photos[] = {")
    pieces.extend(entries)
    pieces.append("};")
    pieces.append(f"const int photo_count = {len(entries)};")
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w") as f:
        f.write("\n".join(pieces) + "\n")
    print(f"{OUT}: {len(entries)} фото, {total // 1024} КБ данных")
    print("дальше: idf.py reconfigure && idf.py build   (или cmake -S sim -B build для симулятора)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
