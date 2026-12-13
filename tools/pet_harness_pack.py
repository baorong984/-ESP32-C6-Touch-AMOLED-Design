#!/usr/bin/env python3
"""把 AI-WORKFOLOW-HARNESS 桌宠皮肤（spritesheet.webp）转成板端 pet 分区镜像。

Host 端素材是单张 1536x2288 精灵表（8 列 x 11 行，单元格 192x208，RGBA），
前 9 行按固定行序存放 9 个动作，第 9/10 行是 host 专用 look 帧，直接跳过。
本脚本切帧后生成 pet_pack.py 清单并复用其打包/直刷逻辑。

用法（需 IDF venv python，内有 PIL + esptool）:
  python3 tools/pet_harness_pack.py <harness>/apps/electron/pet/assets/qingli \
      -o /tmp/pet_atlas.bin
  python3 tools/pet_harness_pack.py <harness>/apps/electron/pet/assets/qingli \
      --flash --port /dev/ttyACM0
"""

import argparse
import json
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
import pet_pack  # noqa: E402

CELL_W, CELL_H = 192, 208
ATLAS_COLS = 8
# 行序与 PetAssetBuilder.cs rowNames 一致，fps 沿用 build-pet-assets.ps1
ACTIONS = [
    ("idle", 6, 5),
    ("running-right", 8, 10),
    ("running-left", 8, 10),
    ("waving", 4, 6),
    ("jumping", 5, 8),
    ("failed", 8, 6),
    ("review", 6, 5),
    ("waiting", 6, 5),
    ("running", 6, 5),
]


def convert(skin_dir: Path, out_dir: Path):
    pj = json.loads((skin_dir / "pet.json").read_text(encoding="utf-8"))
    s2 = pj.get("sprite2d") or {}
    # v2 用 sprite2d.frames，v1（whale）用顶层 frames，行序一致
    frames = s2.get("frames") or pj.get("frames")
    if frames != [a[1] for a in ACTIONS]:
        sys.exit(f"{skin_dir.name}: frames {frames} 与预期行序不符")

    sheet = Image.open(skin_dir / "spritesheet.webp")
    need_rows = sum(1 for _, c, _ in ACTIONS if c > 0)  # 9 行动作
    if sheet.size[0] != CELL_W * ATLAS_COLS or sheet.size[1] < CELL_H * need_rows:
        sys.exit(f"{skin_dir.name}: 精灵表尺寸 {sheet.size} 不满足 8 列 x ≥9 行")

    frames_spec = []
    for r, (name, count, fps) in enumerate(ACTIONS):
        paths = []
        for col in range(count):
            cell = sheet.crop((col * CELL_W, r * CELL_H,
                               (col + 1) * CELL_W, (r + 1) * CELL_H))
            flat = Image.new("RGB", cell.size, (0, 0, 0))
            flat.paste(cell, (0, 0), cell)
            p = out_dir / f"{name}_{col}.png"
            flat.save(p)
            paths.append(str(p))
        frames_spec.append({"name": name, "fps": fps, "frames": paths})

    # 皮肤 id 统一用目录名（与固件菜单列表一致，v1 的 id 字段格式不一）
    manifest = {"pet": skin_dir.name, "actions": frames_spec}
    return manifest


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("skin", help="harness 皮肤目录，如 .../pet/assets/qingli")
    ap.add_argument("-o", "--output", help="输出镜像路径")
    ap.add_argument("--flash", action="store_true", help="直接 esptool 写入设备")
    ap.add_argument("--port", help="串口号，配合 --flash")
    args = ap.parse_args()

    skin_dir = Path(args.skin).resolve()
    if not (skin_dir / "pet.json").exists():
        sys.exit(f"目录里没有 pet.json: {skin_dir}")

    with tempfile.TemporaryDirectory(prefix="pet_frames_") as td:
        manifest = convert(skin_dir, Path(td))
        mpath = Path(td) / "manifest.json"
        mpath.write_text(json.dumps(manifest), encoding="utf-8")
        image, frames_total, crc = pet_pack.build(mpath)

    total = sum(a[1] for a in ACTIONS)
    print(f"转换完成: {skin_dir.name} / {frames_total} 帧(含切片 {total}) / "
          f"镜像 {len(image)} 字节 / crc={crc}")

    if args.output:
        Path(args.output).write_bytes(image)
        print(f"写入 {args.output}")

    if args.flash:
        if not args.port:
            sys.exit("--flash 需要 --port")
        pet_pack.flash(image, args.port)
        print("已刷入 pet 分区，设备将自动复位加载")


if __name__ == "__main__":
    main()
