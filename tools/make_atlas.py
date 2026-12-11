#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把主机侧的桌宠精灵图转成设备可直接下发的 RGB565 图集。

设备不能解码 GIF/WebP，也只存当前一只桌宠，所以换桌宠必须由主机转码后下发。
本脚本只读输入目录，不写主机仓库；产物落在本仓库的 tools/out/（已 gitignore）。

输入：主机某个桌宠目录（含 pet.json、spritesheet.webp、previews/*.gif）
输出：<out>.bin   原始帧数据，RGB565 高位字节在前、行优先，帧序即图集帧序
      <out>.json 图集清单，字段与协议里的 atlas.begin 一一对应

行序不写死：精灵图各行到底对应哪个动作，随桌宠而异（同一仓库里就存在两种尾行顺序），
所以这里用 previews/<动作>.gif 的内容去匹配精灵图的每一行，再做一次全局指派。

用法：
    python tools/make_atlas.py --pet-dir <主机仓库>/apps/electron/pet/assets/bamboo
    python tools/pet_smoke.py --port COM5 --atlas-file tools/out/bamboo
"""

import argparse
import itertools
import json
import os
import zlib

import numpy as np
from PIL import Image

CELL_W, CELL_H = 192, 208
COLS = 8

# 精灵图行序的兜底假设（与主机资产编译脚本一致），仅在无法匹配预览时使用
DEFAULT_ROW_ORDER = [
    "idle", "running-right", "running-left", "waving",
    "jumping", "failed", "review", "waiting", "running",
]

# 主机资产编译脚本里各动作的 GIF 帧率
DEFAULT_FPS = {
    "idle": 5, "running-right": 10, "running-left": 10, "waving": 6,
    "jumping": 8, "failed": 6, "review": 5, "waiting": 5, "running": 5,
}

# 设备侧清单字段上限（见 firmware/components/pet_atlas/include/pet_atlas.h）
PET_NAME_MAX = 24
ACTION_NAME_MAX = 16

# 帧是带透明通道的，设备帧格式没有 alpha：合成到桌宠底板色上，边缘才不会出现黑边
DEFAULT_BG = (0x10, 0x10, 0x10)

PARTITION_SIZE = 0x600000
MANIFEST_SIZE = 4096

# 行与预览 GIF 的平均像素差超过该值就认为对不上（实测匹配项在 1~6，不匹配项 >10）
MATCH_LIMIT = 9.0


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def to_rgb565_be(img):
    arr = np.asarray(img.convert("RGB"), dtype=np.uint16)
    v = ((arr[:, :, 0] & 0xF8) << 8) | ((arr[:, :, 1] & 0xFC) << 3) | (
        arr[:, :, 2] >> 3)
    flat = v.ravel()
    out = np.empty(flat.size * 2, dtype=np.uint8)
    out[0::2] = (flat >> 8).astype(np.uint8)
    out[1::2] = (flat & 0xFF).astype(np.uint8)
    return out.tobytes()


def flatten(img, bg):
    plate = Image.new("RGBA", img.size, bg + (255,))
    return np.asarray(Image.alpha_composite(plate, img.convert("RGBA"))
                      .convert("RGB"), dtype=np.int16)


def load_manifest(pet_dir):
    path = os.path.join(pet_dir, "pet.json")
    with open(path, encoding="utf-8") as f:
        manifest = json.load(f)

    sprite = manifest.get("sprite2d")
    if sprite:
        return (manifest, sprite["frames"],
                sprite.get("spritesheetPath", "spritesheet.webp"),
                sprite.get("atlasRows", len(sprite["frames"])))
    return (manifest, manifest["frames"], "spritesheet.webp",
            len(manifest["frames"]))


def load_gif_seq(path, bg):
    if not os.path.exists(path):
        return None
    img = Image.open(path)
    frames = []
    try:
        while True:
            frames.append(flatten(img, bg))
            img.seek(img.tell() + 1)
    except EOFError:
        pass
    return frames


def match_rows(sheet, frames, pet_dir, bg):
    """返回 (行序, 每行与所选 GIF 的距离)；预览缺失或对不上时返回 (None, None)"""
    names = list(DEFAULT_ROW_ORDER)
    gifs = {n: load_gif_seq(os.path.join(pet_dir, "previews", n + ".gif"), bg)
            for n in names}
    if any(g is None for g in gifs.values()):
        return None, None

    dist = np.full((len(names), len(names)), 1e9, dtype=np.float64)
    for r, count in enumerate(frames):
        row = [flatten(sheet.crop((c * CELL_W, r * CELL_H, (c + 1) * CELL_W,
                                   (r + 1) * CELL_H)), bg)
               for c in range(count)]
        for j, name in enumerate(names):
            gif = gifs[name]
            k = min(len(row), len(gif))
            if k == 0:
                continue
            dist[r, j] = float(np.mean([np.abs(a - b).mean()
                                        for a, b in zip(row[:k], gif[:k])]))

    best, best_cost = None, None
    for perm in itertools.permutations(range(len(names))):
        cost = sum(dist[r, j] for r, j in enumerate(perm))
        if best_cost is None or cost < best_cost:
            best, best_cost = perm, cost
    order = [names[j] for j in best]
    picked = [float(dist[r, j]) for r, j in enumerate(best)]
    return order, picked


def parse_fps_map(text):
    out = {}
    for item in (text or "").split(","):
        item = item.strip()
        if not item:
            continue
        name, _, value = item.partition("=")
        out[name.strip()] = int(value)
    return out


def build(pet_dir, fps_default, fps_map, bg, row_order, use_match):
    manifest, frames, sheet_name, rows = load_manifest(pet_dir)
    pet_id = manifest.get("id") or os.path.basename(os.path.normpath(pet_dir))

    if len(frames) != len(DEFAULT_ROW_ORDER):
        raise SystemExit("frames 段数 %d 与动作数 %d 不一致"
                         % (len(frames), len(DEFAULT_ROW_ORDER)))
    if len(pet_id) >= PET_NAME_MAX:
        raise SystemExit("pet id '%s' 超过设备上限 %d 字节"
                         % (pet_id, PET_NAME_MAX - 1))

    sheet_path = os.path.join(pet_dir, sheet_name)
    sheet = Image.open(sheet_path).convert("RGBA")
    want_w, want_h = CELL_W * COLS, CELL_H * rows
    if sheet.size != (want_w, want_h):
        raise SystemExit("精灵图尺寸 %dx%d 与预期 %dx%d 不符"
                         % (sheet.size[0], sheet.size[1], want_w, want_h))

    if row_order:
        if len(row_order) != len(frames):
            raise SystemExit("--row-order 需要 %d 个动作名" % len(frames))
        order, picked = row_order, None
    elif use_match:
        order, picked = match_rows(sheet, frames, pet_dir, bg)
        if order is None:
            print("未找到完整 previews/*.gif，回退到默认行序")
            order, picked = list(DEFAULT_ROW_ORDER), None
        elif max(picked) > MATCH_LIMIT:
            print("行与预览差异过大（最大 %.1f），回退到默认行序" % max(picked))
            order, picked = list(DEFAULT_ROW_ORDER), None
    else:
        order, picked = list(DEFAULT_ROW_ORDER), None

    plate = Image.new("RGBA", (CELL_W, CELL_H), bg + (255,))
    blob = bytearray()
    actions = []
    first = 0

    for row, (name, count) in enumerate(zip(order, frames)):
        if count <= 0 or count > COLS:
            raise SystemExit("动作 %s 的帧数 %d 非法" % (name, count))
        if len(name) >= ACTION_NAME_MAX:
            raise SystemExit("动作名 %s 超过设备上限" % name)
        for col in range(count):
            box = (col * CELL_W, row * CELL_H,
                   (col + 1) * CELL_W, (row + 1) * CELL_H)
            blob += to_rgb565_be(Image.alpha_composite(plate, sheet.crop(box)))
        actions.append({"name": name, "first": first, "count": count,
                        "fps": fps_map.get(name, DEFAULT_FPS.get(name,
                                                                 fps_default))})
        first += count

    blob = bytes(blob)
    if len(blob) > PARTITION_SIZE - MANIFEST_SIZE:
        raise SystemExit("图集 %d 字节超出设备 pet 分区可用空间 %d"
                         % (len(blob), PARTITION_SIZE - MANIFEST_SIZE))

    meta = {"pet": pet_id, "w": CELL_W, "h": CELL_H, "frames": first,
            "bytes": len(blob), "crc": crc32(blob), "actions": actions}
    return meta, blob, picked


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pet-dir", required=True,
                    help="主机桌宠目录（含 pet.json 与 spritesheet.webp）")
    ap.add_argument("--out", help="输出前缀，默认 tools/out/<pet id>")
    ap.add_argument("--fps", type=int, default=8, help="未知名词的默认帧率")
    ap.add_argument("--fps-map", default="",
                    help="按动作覆盖帧率，例如 idle=6,running=10")
    ap.add_argument("--bg", default="%02X%02X%02X" % DEFAULT_BG,
                    help="透明像素合成到底色（默认桌宠底板 101010）")
    ap.add_argument("--row-order", default="",
                    help="手工指定行序，逗号分隔；默认按 previews 自动匹配")
    ap.add_argument("--no-match", action="store_true",
                    help="不匹配预览，直接用默认行序")
    args = ap.parse_args()

    if len(args.bg) != 6:
        raise SystemExit("--bg 需要 6 位十六进制，例如 101010")
    bg = tuple(int(args.bg[i:i + 2], 16) for i in (0, 2, 4))
    row_order = [s.strip() for s in args.row_order.split(",") if s.strip()]

    meta, blob, picked = build(args.pet_dir, args.fps,
                               parse_fps_map(args.fps_map), bg, row_order,
                               not args.no_match)

    out = args.out or os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                   "out", meta["pet"])
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out + ".bin", "wb") as f:
        f.write(blob)
    with open(out + ".json", "w", encoding="utf-8") as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)
        f.write("\n")

    print("pet=%s frames=%d bytes=%d crc=%u" % (meta["pet"], meta["frames"],
                                               meta["bytes"], meta["crc"]))
    for i, a in enumerate(meta["actions"]):
        note = "" if picked is None else "  (与预览差 %.1f)" % picked[i]
        print("  %-14s first=%-3d count=%-2d fps=%-2d%s"
              % (a["name"], a["first"], a["count"], a["fps"], note))
    print("wrote %s.bin / %s.json" % (out, out))


if __name__ == "__main__":
    main()
