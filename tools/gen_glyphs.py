#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把预览器需要的字形渲染成 glyphs.bin，喂给 sim 的 pet_font 缓存。

在 sim/build 目录下运行（pet_sim.exe 先跑过一次，生成 out/glyph_request.json）：

    python ../../tools/gen_glyphs.py

随后再跑一次 pet_sim.exe，出的图就是真实中文。
字形位图与主机下发给设备的完全一致（同样的 A8 数据、同样的基线处理）。
"""

import json
import os
import struct
import zlib

from PIL import Image, ImageDraw, ImageFont

FONT_CANDIDATES = [r"C:\Windows\Fonts\msyh.ttc", r"C:\Windows\Fonts\simhei.ttf"]
REQUEST = "out/glyph_request.json"
OUTPUT = "glyphs.bin"


def main():
    if not os.path.exists(REQUEST):
        raise SystemExit("找不到 %s，请先在 sim/build 下运行一次 pet_sim.exe" % REQUEST)

    with open(REQUEST, "r", encoding="utf-8") as f:
        req = json.load(f)

    size = int(req["size"])
    base_line = int(req["base_line"])
    chars = req["chars"]

    path = next((p for p in FONT_CANDIDATES if os.path.exists(p)), None)
    if not path:
        raise SystemExit("找不到中文字体，请检查 %s" % FONT_CANDIDATES)
    font = ImageFont.truetype(path, size)

    entries = []
    blob = bytearray()
    for cp in chars:
        ch = chr(cp)
        img = Image.new("L", (size, size), 0)
        draw = ImageDraw.Draw(img)
        draw.text((0, size - base_line), ch, font=font, fill=255, anchor="ls")
        adv = max(1, int(round(font.getlength(ch))))
        entries.append((cp, adv, size, size, 0, -base_line, len(blob)))
        blob += img.tobytes()

    blob = bytes(blob)
    crc = zlib.crc32(blob) & 0xFFFFFFFF

    with open(OUTPUT, "wb") as f:
        f.write(b"PGLY")
        f.write(struct.pack("<HHII", size, len(entries), len(blob), crc))
        for cp, adv, w, h, ofs_x, ofs_y, offset in entries:
            f.write(struct.pack("<IHHHHhI", cp, adv, w, h, ofs_x, ofs_y,
                                offset))
        f.write(blob)

    print("wrote %s: %d glyphs, %d bytes, crc=%08x"
          % (OUTPUT, len(entries), len(blob), crc))


if __name__ == "__main__":
    main()
