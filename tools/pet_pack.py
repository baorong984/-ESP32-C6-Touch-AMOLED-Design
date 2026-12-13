#!/usr/bin/env python3
"""把 PNG 帧序列打包成 pet 分区直刷镜像，绕过串口上传。

设备端加载只校验 manifest 结构（pet_atlas_init 不重算帧 CRC），
因此可离线打包后用 esptool 直接写入 0x410000。

清单 JSON 格式：
{
  "pet": "bamboo",
  "actions": [
    {"name": "idle",    "fps": 8, "frames": ["idle/0.png", "idle/1.png"]},
    {"name": "running", "fps": 8, "frames": ["run/0.png"]}
  ]
}

用法：
  python3 tools/pet_pack.py manifest.json -o pet_atlas.bin
  python3 tools/pet_pack.py manifest.json --flash --port /dev/ttyACM0
"""

import argparse
import json
import struct
import subprocess
import sys
import zlib
from pathlib import Path

from PIL import Image

MAGIC = 0x50455431  # "PET1"
VERSION = 1
MANIFEST_SIZE = 4096
MAX_ACTIONS = 16
NAME_MAX = 24
ACTION_NAME_MAX = 16
ACTION_FRAMES_MAX = 65535
PARTITION_OFFSET = 0x410000
PARTITION_SIZE = 0x600000
FRAME_BYTES_MAX = 24  # 16+2*4，与 pet_atlas_action_t 一致


def pack_manifest(pet, w, h, actions, frames_total, crc):
    if len(pet.encode("utf-8")) > NAME_MAX - 1:
        sys.exit(f"pet 名超过 {NAME_MAX - 1} 字节: {pet}")
    if len(actions) > MAX_ACTIONS:
        sys.exit(f"动作数超过上限 {MAX_ACTIONS}")

    body = struct.pack(
        "<I HHHHH 2x I",
        MAGIC, VERSION, w, h, frames_total, len(actions), crc,
    )
    pet_field = pet.encode("utf-8")[: NAME_MAX - 1].ljust(NAME_MAX, b"\0")
    body += pet_field

    for a in actions:
        name = a["name"].encode("utf-8")[: ACTION_NAME_MAX - 1]
        name = name.ljust(ACTION_NAME_MAX, b"\0")
        body += struct.pack("<16s HHHH", name, a["first"], a["count"],
                            a["fps"], 0)

    if len(body) > MANIFEST_SIZE:
        sys.exit("manifest 超出 4096 字节，不应发生")
    return body.ljust(MANIFEST_SIZE, b"\0")


def frame_to_rgb565_be(path, w, h):
    img = Image.open(path).convert("RGB")
    if img.size != (w, h):
        sys.exit(f"帧尺寸 {img.size} 与清单基准 {w}x{h} 不一致: {path}")
    raw = img.tobytes()
    out = bytearray(w * h * 2)
    j = 0
    for i in range(0, len(raw), 3):
        v = ((raw[i] >> 3) << 11) | ((raw[i + 1] >> 2) << 5) | (raw[i + 2] >> 3)
        out[j] = v >> 8
        out[j + 1] = v & 0xFF
        j += 2
    return bytes(out)


def build(spec_path):
    spec = json.loads(Path(spec_path).read_text(encoding="utf-8"))
    pet = spec["pet"]
    actions_in = spec["actions"]
    if not actions_in:
        sys.exit("清单里没有动作")

    base = None
    actions = []
    blob = bytearray()
    first = 0
    for a in actions_in:
        paths = a["frames"]
        if not paths:
            sys.exit(f"动作 {a['name']} 没有帧")
        for p in paths:
            img = Image.open(p)
            if base is None:
                base = img.size
            elif img.size != base:
                sys.exit(f"帧尺寸不一致: {p} 是 {img.size}，基准是 {base}")
        if first + len(paths) > ACTION_FRAMES_MAX:
            sys.exit(f"总帧数超过 {ACTION_FRAMES_MAX}")
        for p in paths:
            blob += frame_to_rgb565_be(p, base[0], base[1])
        actions.append({"name": a["name"], "first": first,
                        "count": len(paths), "fps": a.get("fps", 8)})
        first += len(paths)

    frames_total = first
    crc = zlib.crc32(bytes(blob)) & 0xFFFFFFFF
    image = pack_manifest(pet, base[0], base[1], actions, frames_total, crc) + bytes(blob)

    if len(image) > PARTITION_SIZE:
        sys.exit(f"镜像 {len(image)} 字节超过分区容量 {PARTITION_SIZE}")
    return image, frames_total, crc


def flash(image, port):
    out = Path("/tmp/pet_atlas_direct.bin")
    out.write_bytes(image)
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32c6", "-p", port,
           "-b", "460800", "--before", "default_reset",
           "--after", "hard_reset", "write_flash",
           hex(PARTITION_OFFSET), str(out)]
    print("执行:", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("manifest", help="清单 JSON 路径")
    ap.add_argument("-o", "--output", help="输出镜像路径（不指定则需 --flash）")
    ap.add_argument("--flash", action="store_true", help="直接 esptool 写入设备")
    ap.add_argument("--port", help="串口号，配合 --flash")
    args = ap.parse_args()

    image, frames_total, crc = build(args.manifest)
    print(f"打包完成: {frames_total} 帧 / 镜像 {len(image)} 字节 / crc={crc}")

    if args.output:
        Path(args.output).write_bytes(image)
        print(f"写入 {args.output}")
        print(f"手动刷入: esptool --chip esp32c6 -p <口> write_flash "
              f"{hex(PARTITION_OFFSET)} {args.output}")

    if args.flash:
        if not args.port:
            sys.exit("--flash 需要 --port")
        flash(image, args.port)
        print("已刷入 pet 分区，设备将自动复位加载")


if __name__ == "__main__":
    main()
