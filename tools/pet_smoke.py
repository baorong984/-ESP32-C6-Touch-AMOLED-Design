#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ESP32-C6 桌宠状态牌 —— 设备端冒烟测试。

不依赖主机仓库的正式桥接，用合成数据直接验证设备端 P1–P4：
  1. 状态帧 → 屏幕文本
  2. 图集下发 → 本地动画
  3. 字形请求 → 中文渲染
  4. 四态切换

图集是程序生成的色块，不含任何真实桌宠素材；字形用系统字体现场渲染。

用法：
    python tools/pet_smoke.py --port COM5 --atlas
    python tools/make_atlas.py --pet-dir <主机桌宠目录>
    python tools/pet_smoke.py --port COM5 --atlas-file tools/out/bamboo
"""

import argparse
import json
import math
import os
import struct
import sys
import time
import zlib

import numpy as np
import serial
from PIL import Image, ImageDraw, ImageFont

PROTO = 1
CHUNK = 4096
PET_W, PET_H = 192, 208
GLYPH_SIZE = 24
FONT_CANDIDATES = [
    r"C:\Windows\Fonts\NotoSansSC-VF.ttf",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
]


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


class SerialTransport:
    """真实串口"""

    def __init__(self, port, baud):
        self.ser = serial.Serial(port, baud, timeout=0.05)

    def write(self, data):
        self.ser.write(data)

    def read(self, n):
        return self.ser.read(n)

    def close(self):
        self.ser.close()


class LoopTransport:
    """内存管道，对端是 fake_device.FakeDevice，用于不接板子的联调"""

    def __init__(self, device):
        self.device = device
        self.pending = bytearray(device.boot())

    def write(self, data):
        self.pending += self.device.feed(data)

    def read(self, n):
        out = bytes(self.pending[:n])
        del self.pending[:n]
        return out

    def advance(self, seconds):
        """推进假设备时钟，用来触发块超时"""
        self.pending += self.device.advance(seconds)

    def close(self):
        pass


class Link:
    def __init__(self, transport):
        self.transport = transport
        self.buf = bytearray()
        self.queue = []

    def send_json(self, obj):
        line = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
        self.transport.write(line.encode("utf-8") + b"\n")

    def send_blob(self, header, payload):
        self.send_json(header)
        self.transport.write(payload)
        self.transport.write(b"\n")

    def _read(self):
        data = self.transport.read(512)
        if data:
            self.buf += data
        while b"\n" in self.buf:
            line, _, rest = self.buf.partition(b"\n")
            self.buf = bytearray(rest)
            line = line.strip()
            if not line:
                continue
            try:
                self.queue.append(json.loads(line.decode("utf-8")))
            except (UnicodeDecodeError, json.JSONDecodeError):
                print("  [设备非 JSON]", line[:120])

    def poll(self):
        self._read()
        return self.queue.pop(0) if self.queue else None

    def wait_for(self, types, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            self._read()
            for i, msg in enumerate(self.queue):
                if msg.get("type") in types:
                    return self.queue.pop(i)
            time.sleep(0.02)
        return None


def to_rgb565_be(img):
    arr = np.asarray(img.convert("RGB"), dtype=np.uint16)
    v = ((arr[:, :, 0] & 0xF8) << 8) | ((arr[:, :, 1] & 0xFC) << 3) | (
        arr[:, :, 2] >> 3)
    flat = v.ravel()
    out = np.empty(flat.size * 2, dtype=np.uint8)
    out[0::2] = (flat >> 8).astype(np.uint8)
    out[1::2] = (flat & 0xFF).astype(np.uint8)
    return out.tobytes()


def make_frames(actions):
    frames = []
    for name, count, color in actions:
        for i in range(count):
            img = Image.new("RGB", (PET_W, PET_H), (0, 0, 0))
            draw = ImageDraw.Draw(img)
            span = max(1, count - 1)
            t = i / span
            if name == "jumping":
                y = 60 - int(34 * math.sin(math.pi * t))
                draw.rectangle([76, y, 116, y + 80], fill=color)
            elif name == "waving":
                x = 76 + int(22 * math.sin(2 * math.pi * t))
                draw.rectangle([x, 60, x + 40, 140], fill=color)
            else:
                x = int((PET_W - 40) * i / span)
                draw.rectangle([x, 60, x + 40, 140], fill=color)
            draw.text((8, 8), "%s %d" % (name, i), fill=(255, 255, 255))
            frames.append(img)
    return frames


def upload(link, begin_obj, chunk_type, commit_type, blob):
    link.send_json(begin_obj)
    resp = link.wait_for({"ack", "err"}, timeout=5)
    if not resp or resp.get("type") != "ack":
        print("  begin 失败:", resp)
        return False

    seq = 0
    total = len(blob)
    for off in range(0, total, CHUNK):
        piece = blob[off:off + CHUNK]
        header = {"v": PROTO, "type": chunk_type, "seq": seq, "offset": off,
                  "len": len(piece), "crc": crc32(piece)}
        for attempt in range(3):
            link.send_blob(header, piece)
            resp = link.wait_for({"ack", "nack", "err"}, timeout=5)
            if resp and resp.get("type") == "ack":
                break
            print("  块 %d 第 %d 次失败: %s" % (seq, attempt + 1, resp))
        else:
            return False
        seq += 1
        if seq % 100 == 0:
            print("  已上传 %d/%d" % (off + len(piece), total))

    link.send_json({"v": PROTO, "type": commit_type, "crc": crc32(blob)})
    resp = link.wait_for({"ready", "err"}, timeout=30)
    print("  commit:", resp)
    return bool(resp and resp.get("type") == "ready")


def upload_atlas_file(link, prefix):
    """下发 tools/make_atlas.py 转码出的真实图集（<prefix>.json + <prefix>.bin）"""
    with open(prefix + ".json", encoding="utf-8") as f:
        meta = json.load(f)
    with open(prefix + ".bin", "rb") as f:
        blob = f.read()
    if len(blob) != meta["bytes"]:
        raise SystemExit("图集文件大小 %d 与清单 %d 不符" % (len(blob), meta["bytes"]))

    begin = {"v": PROTO, "type": "atlas.begin"}
    begin.update({k: meta[k] for k in ("pet", "w", "h", "frames", "bytes",
                                       "crc", "actions")})
    print("下发图集 %s：%d 帧 / %d 字节" % (meta["pet"], meta["frames"],
                                       len(blob)))
    return upload(link, begin, "atlas.chunk", "atlas.commit", blob)


def upload_atlas(link, pet):
    actions = [("idle", 4, (48, 160, 110)), ("running", 4, (60, 130, 240)),
               ("waiting", 4, (240, 170, 40)), ("failed", 4, (230, 70, 70)),
               ("jumping", 4, (250, 90, 160)), ("waving", 4, (150, 80, 230))]
    frames = make_frames(actions)
    blob = b"".join(to_rgb565_be(f) for f in frames)

    table = []
    first = 0
    for name, count, _ in actions:
        table.append({"name": name, "first": first, "count": count, "fps": 8})
        first += count

    begin = {"v": PROTO, "type": "atlas.begin", "pet": pet, "w": PET_W,
             "h": PET_H, "frames": len(frames), "bytes": len(blob),
             "crc": crc32(blob), "actions": table}
    print("下发合成图集：%d 帧 / %d 字节" % (len(frames), len(blob)))
    return upload(link, begin, "atlas.chunk", "atlas.commit", blob)


def parse_skin_bin(path):
    """解析 pet_pack 产出的分区镜像（4096 字节清单 + RGB565 帧数据）。"""
    with open(path, "rb") as f:
        data = f.read()
    magic, _ver, w, h, frames, acount, crc = struct.unpack_from("<IHHHHH2xI",
                                                                data, 0)
    if magic != 0x50455431:
        raise ValueError("bad magic: %s" % path)
    pet = data[20:44].split(b"\0")[0].decode("utf-8")
    actions = []
    off = 44
    for _ in range(acount):
        name = data[off:off + 16].split(b"\0")[0].decode("utf-8")
        first, count, fps, _res = struct.unpack_from("<HHHH", data, off + 16)
        actions.append({"name": name, "first": first, "count": count, "fps": fps})
        off += 24
    blob = data[4096:4096 + frames * w * h * 2]
    return pet, w, h, frames, crc, actions, blob


def push_skin(link, skins_dir, pet):
    path = os.path.join(skins_dir, pet + ".bin")
    if not os.path.exists(path):
        print("  找不到皮肤镜像:", path)
        return False
    name, w, h, frames, crc, actions, blob = parse_skin_bin(path)
    begin = {"v": PROTO, "type": "atlas.begin", "pet": name, "w": w, "h": h,
             "frames": frames, "bytes": len(blob), "crc": crc, "actions": actions}
    t0 = time.time()
    print("推送皮肤 %s：%d 帧 / %d 字节" % (name, frames, len(blob)))
    ok = upload(link, begin, "atlas.chunk", "atlas.commit", blob)
    print("  皮肤 %s 推送%s，用时 %.1fs" % (name, "成功" if ok else "失败",
                                           time.time() - t0))
    return ok


class GlyphServer:
    def __init__(self, path=None, weight="Medium", h_max=32):
        path = path or next((p for p in FONT_CANDIDATES if os.path.exists(p)),
                            None)
        if not path or not os.path.exists(path):
            raise SystemExit("找不到中文字体，请用 --font 指定 ttf/ttc 路径")
        self.font = ImageFont.truetype(path, GLYPH_SIZE)
        try:
            self.font.set_variation_by_name(weight)
        except (OSError, ValueError):
            pass  # 不是可变字体，按默认字重渲染
        self.h_max = h_max

    def render_batch(self, chars, base_line):
        """整批渲染：画布高度按最高墨迹算，汉字顶部才不会被裁"""
        ink_top = max(-self.font.getbbox(chr(cp), anchor="ls")[1]
                      for cp in chars)
        height = max(GLYPH_SIZE, base_line + ink_top)
        if height > self.h_max:
            print("  警告：需要 %d 行画布，超过设备上限 %d，顶部会被裁"
                  % (height, self.h_max))
            height = self.h_max

        entries = []
        blob = bytearray()
        for cp in chars:
            ch = chr(cp)
            img = Image.new("L", (GLYPH_SIZE, height), 0)
            ImageDraw.Draw(img).text((0, height - base_line), ch,
                                     font=self.font, fill=255, anchor="ls")
            adv = max(1, int(round(self.font.getlength(ch))))
            entries.append({"cp": cp, "adv": adv, "w": GLYPH_SIZE,
                            "h": height, "ofs_x": 0, "ofs_y": -base_line,
                            "offset": len(blob)})
            blob += img.tobytes()
        return entries, bytes(blob)


def handle_glyph_req(link, glyphs, chars, base_line):
    entries, blob = glyphs.render_batch(chars, base_line)

    begin = {"v": PROTO, "type": "glyph.begin", "size": GLYPH_SIZE,
             "count": len(entries), "bytes": len(blob), "crc": crc32(blob),
             "glyphs": entries}
    print("下发字形：%d 个 / %d 字节" % (len(entries), len(blob)))
    return upload(link, begin, "glyph.chunk", "glyph.commit", blob)


STATES = [
    {"v": PROTO, "type": "state", "action": "running", "label": "Qoder · 进行中",
     "counts": {"error": 0, "running": 2, "waiting": 1, "done": 5},
     "services": {"up": 3, "total": 3, "ok": True}, "epoch": 1700000000, "tz": 480},
    {"v": PROTO, "type": "state", "action": "waiting", "label": "Qoder · 待操作",
     "counts": {"error": 0, "running": 0, "waiting": 3, "done": 5},
     "services": {"up": 3, "total": 3, "ok": True}, "epoch": 1700000003, "tz": 480},
    {"v": PROTO, "type": "state", "action": "failed", "label": "Qoder · 异常",
     "counts": {"error": 1, "running": 0, "waiting": 0, "done": 6},
     "services": {"up": 2, "total": 3, "ok": False}, "epoch": 1700000006, "tz": 480},
    {"v": PROTO, "type": "state", "action": "idle", "label": "Qoder · 已结束",
     "counts": {"error": 0, "running": 0, "waiting": 0, "done": 7},
     "services": {"up": 3, "total": 3, "ok": True}, "epoch": 1700000009, "tz": 480},
]

SYS = {"v": PROTO, "type": "sys",
       "cpu": {"pct": 37, "cores": 16},
       "mem": {"pct": 62, "used_mb": 12288, "total_mb": 16384},
       "gpu": {"ok": True, "pct": 81, "vram_used_mb": 6144,
               "vram_total_mb": 8192, "temp": 72, "power": 215}}

SVC = {"v": PROTO, "type": "svc", "up": 2, "total": 3,
       "items": [{"tag": "AP", "state": 1, "ms": 42},
                 {"tag": "DB", "state": 0, "ms": 0},
                 {"tag": "WB", "state": 2, "ms": 0}]}

SYS_INTERVAL = 3.0
SVC_INTERVAL = 10.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", help="设备 COM 口，例如 COM5")
    ap.add_argument("--fake", action="store_true",
                    help="不接板子，用 tools/fake_device.py 联调")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--atlas", action="store_true", help="下发合成图集")
    ap.add_argument("--atlas-file", help="下发真实图集，填 make_atlas.py 的输出前缀")
    ap.add_argument("--pet", default="smoke")
    ap.add_argument("--interval", type=float, default=3.0)
    ap.add_argument("--rounds", type=int, default=0, help="发送多少轮状态后退出，0 为持续")
    ap.add_argument("--font", help="中文字形用的字体文件，默认按候选列表挑第一个存在的")
    ap.add_argument("--weight", default="Medium", help="可变字体字重名")
    ap.add_argument("--skins", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "skins"),
        help="pet_pack 产出的皮肤镜像目录，响应设备 skin.select")
    ap.add_argument("--skin", help="启动后立即推送指定皮肤，例如 qingli")
    ap.add_argument("--notify", help="启动后发一条一次性事件提醒气泡，例如 'Need approval'")
    ap.add_argument("--typing", type=int, default=0,
                    help="启动后发一条打字手速测试（cps 1..30），例如 --typing 8")
    args = ap.parse_args()

    if args.fake:
        from fake_device import FakeDevice
        transport = LoopTransport(FakeDevice())
        print("假设备联调（不接板子）")
    else:
        if not args.port:
            raise SystemExit("需要 --port，或用 --fake 走假设备")
        transport = SerialTransport(args.port, args.baud)
        print("已打开 %s @ %d" % (args.port, args.baud))

    link = Link(transport)

    link.send_json({"v": PROTO, "type": "hello"})
    ready = link.wait_for({"ready"}, timeout=10)
    if not ready:
        raise SystemExit("未收到 ready，请确认固件已烧录且端口正确")
    print("设备 ready:", ready)

    base_line = ready.get("font", {}).get("base_line", 4)
    glyphs = GlyphServer(args.font, args.weight,
                         ready.get("font", {}).get("glyph_h_max", 32))

    if args.atlas_file:
        if not upload_atlas_file(link, args.atlas_file):
            raise SystemExit("图集下发失败")
    elif args.atlas:
        if not upload_atlas(link, args.pet):
            raise SystemExit("图集下发失败")

    if args.skin:
        if not push_skin(link, args.skins, args.skin):
            raise SystemExit("皮肤推送失败: " + args.skin)

    if args.notify:
        link.send_json({"v": PROTO, "type": "notify", "level": "warn",
                        "title": "Agent", "body": args.notify,
                        "ttl": 10, "sound": True})
        print("已发送 notify:", args.notify)

    if args.typing > 0:
        link.send_json({"v": PROTO, "type": "typing", "cps": args.typing})
        print("已发送 typing: cps=%d" % args.typing)

    index = 0
    last = 0.0
    last_sys = 0.0
    last_svc = 0.0
    panel = 0
    sent = 0
    while True:
        msg = link.poll()
        if msg:
            kind = msg.get("type")
            if kind == "glyph.req":
                handle_glyph_req(link, glyphs, msg.get("chars", []), base_line)
            elif kind == "skin.select":
                pet = msg.get("pet", "")
                print("收到切肤请求:", pet)
                if not push_skin(link, args.skins, pet):
                    # 推不了必须明确回绝，否则设备会一直停在"推送中"
                    link.send_json({"v": PROTO, "type": "skin.fail", "pet": pet,
                                    "reason": "missing"})
            elif kind == "hello":
                # 设备按"同步"磁贴：立刻推一帧当前状态，不等 3 秒周期
                link.send_json(STATES[index % len(STATES)])
                print("收到 hello，立即回送状态帧")
            elif kind == "panel":
                panel = int(msg.get("idx", 0) or 0)
                print("设备切到面板 %d" % panel)
                # 切面板后立即补一帧，不让设备空着等下一个周期
                if panel == 1:
                    link.send_json(SYS)
                    last_sys = time.time()
                elif panel == 2:
                    link.send_json(SVC)
                    last_svc = time.time()
            elif kind == "log":
                print("  [设备日志]", msg.get("msg"))

        now = time.time()
        if now - last >= args.interval:
            last = now
            state = STATES[index % len(STATES)]
            link.send_json(state)
            print("发送状态:", state["action"], state["label"])
            index += 1
            sent += 1
            if args.rounds and sent >= args.rounds:
                time.sleep(1.0)
                break

        # 只推当前面板需要的数据；state 始终推，它是设备断连判定的唯一依据
        if panel == 1 and now - last_sys >= SYS_INTERVAL:
            last_sys = now
            link.send_json(SYS)
        elif panel == 2 and now - last_svc >= SVC_INTERVAL:
            last_svc = now
            link.send_json(SVC)


if __name__ == "__main__":
    main()
