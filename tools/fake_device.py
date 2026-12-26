#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""设备侧协议模拟器：按 PROTOCOL.md 实现，用来在 PC 上联调主机脚本。

它不是固件，只是一份"照文档写的对端"，用来验证主机脚本的时序、重试与字段是否和协议
一致；真机行为仍以 firmware/components/pet_link/pet_link.c 为准。

用法（配合 tools/selftest.py）：
    from fake_device import FakeDevice
    dev = FakeDevice()
    dev.boot()            # 开机：ready + 按固定文案扫一次字形
    dev.feed(host_bytes)  # 喂主机字节，返回设备要回给主机的字节
    dev.advance(3.0)      # 推进时钟，触发块超时
"""

import json
import zlib

PROTO = 1
CHUNK_MAX = 4096
ATLAS_W, ATLAS_H = 192, 208
PARTITION_SIZE = 0x600000
MANIFEST_SIZE = 4096
GLYPH_MAX = 32
GLYPH_SIZE_MAX = 24
GLYPH_H_MAX = 32
GLYPH_BLOB_MAX = GLYPH_MAX * GLYPH_SIZE_MAX * GLYPH_H_MAX
LABEL_MAX = 39  # PET_UI_LABEL_MAX - 1
LINE_MAX = 4096  # 与固件 PET_LINE_MAX 一致
CHUNK_TIMEOUT_S = 2.0

FIXED_TEXTS = ["异常", "进行中", "待操作", "未连接"]
ACTIONS = ("idle", "running", "waiting", "failed")
SVC_MAX = 9  # 设备 3×3 九宫格


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def _num(obj, key):
    v = obj.get(key)
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        return None
    return v


def _u16(obj, key):
    v = _num(obj, key)
    if v is None or v < 0:
        return 0
    return 0xFFFF if v > 0xFFFF else int(v)


def _u32(obj, key):
    v = _num(obj, key)
    if v is None or v < 0:
        return 0
    return 0xFFFFFFFF if v > 0xFFFFFFFF else int(v)


def _i32(obj, key):
    v = _num(obj, key)
    return 0 if v is None else int(v)


def fixed_codepoints():
    out = []
    for text in FIXED_TEXTS:
        for ch in text:
            if ord(ch) >= 0x80 and ord(ch) not in out:
                out.append(ord(ch))
    return out


class FakeDevice:
    def __init__(self):
        self.line = bytearray()
        self.line_overflow = False
        self.chunk = None
        self.chunk_started = 0.0
        self.expect_nl = False

        self.atlas_meta = None
        self.atlas_blob = None
        self.atlas_uploading = False
        self.atlas_crc = 0

        self.glyph_bytes = 0
        self.glyph_blob = bytearray()
        self.glyph_staged = None
        self.glyphs = {}
        self.glyph_saturated = False

        self.last_label = ""
        self.last_state = None
        self.last_sys = None
        self.last_svc = None
        self.panel = 0
        self.last_skin_fail = None
        self.last_notify = None
        self.last_typing_cps = 0
        self.events = []
        self.out = bytearray()
        self.clock = 0.0

    # ---------- 对外接口 ----------

    def boot(self):
        self._send_ready()
        self._scan_glyphs()
        # 固件在 pet_link_init 之后上报开机面板，主机据此决定推哪一组数据
        self._emit({"v": PROTO, "type": "panel", "idx": self.panel})
        return self._drain()

    def feed(self, data):
        i, n = 0, len(data)
        while i < n:
            if self.chunk is not None:
                need = self.chunk["len"] - self.chunk["pos"]
                take = data[i:i + need]
                self.chunk["buf"] += take
                self.chunk["pos"] += len(take)
                i += len(take)
                if self.chunk["pos"] == self.chunk["len"]:
                    self._finish_chunk()
                    self.expect_nl = True
                continue

            b = data[i]
            i += 1
            if self.expect_nl:
                self.expect_nl = False
                if b == 0x0A:
                    continue
            if b == 0x0A:
                self._handle_line()
                self.line = bytearray()
                self.line_overflow = False
            elif b == 0x0D:
                continue
            elif len(self.line) + 1 >= LINE_MAX:
                self.line_overflow = True
            else:
                self.line.append(b)
        return self._drain()

    def advance(self, seconds):
        self.clock += seconds
        if (self.chunk is not None and
                self.clock - self.chunk_started > CHUNK_TIMEOUT_S):
            c = self.chunk
            self.chunk = None
            self.expect_nl = False
            self._emit({"v": PROTO, "type": "nack", "seq": c["seq"],
                        "reason": "timeout", "expected": c["len"],
                        "got": c["pos"]})
        return self._drain()

    # ---------- 发送 ----------

    def _emit(self, obj):
        line = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
        self.out += line.encode("utf-8") + b"\n"
        self.events.append(obj)

    def _drain(self):
        data = bytes(self.out)
        self.out = bytearray()
        return data

    def _err(self, reason):
        self._emit({"v": PROTO, "type": "err", "reason": reason})

    def _ack(self, seq):
        self._emit({"v": PROTO, "type": "ack", "seq": seq})

    def _send_ready(self):
        self._emit({
            "v": PROTO, "type": "ready", "fw": "0.1.0", "proto": PROTO,
            "pet": self.atlas_meta["pet"] if self.atlas_meta else "",
            "atlas_crc": self.atlas_crc if self.atlas_meta else 0,
            "font": {"size": GLYPH_SIZE_MAX, "line_height": 30, "base_line": 7,
                     "glyph_h_max": GLYPH_H_MAX},
        })

    # ---------- 行处理 ----------

    def _handle_line(self):
        if self.line_overflow:
            self._err("toobig")
            return
        if not self.line:
            return
        try:
            root = json.loads(self.line.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            self._err("badjson")
            return
        if not isinstance(root, dict):
            self._err("badjson")
            return

        v = root.get("v")
        if isinstance(v, bool) or not isinstance(v, (int, float)) or v != PROTO:
            self._err("badversion")
            return

        kind = root.get("type")
        handler = {
            "hello": self._handle_hello,
            "ping": lambda r: self._emit({"v": PROTO, "type": "pong"}),
            "state": self._handle_state,
            "sys": self._handle_sys,
            "svc": self._handle_svc,
            "daily": lambda r: self.events.append({"type": "daily", "raw": r}),
            "atlas.begin": self._handle_atlas_begin,
            "atlas.chunk": self._handle_atlas_chunk,
            "atlas.commit": self._handle_atlas_commit,
            "glyph.begin": self._handle_glyph_begin,
            "glyph.chunk": self._handle_glyph_chunk,
            "glyph.commit": self._handle_glyph_commit,
            "skin.fail": self._handle_skin_fail,
            "notify": self._handle_notify,
            "typing": self._handle_typing,
        }.get(kind)
        if handler:
            handler(root)

    # ---------- sys / svc ----------

    def _handle_hello(self, _root):
        self._send_ready()
        # 主机侧重连时靠 hello 应答带回当前面板
        self._emit({"v": PROTO, "type": "panel", "idx": self.panel})

    def _handle_skin_fail(self, root):
        pet = root.get("pet")
        self.last_skin_fail = pet if isinstance(pet, str) else ""

    def _handle_notify(self, root):
        title = root.get("title")
        body = root.get("body")
        self.last_notify = {
            "level": root.get("level", "info"),
            "title": title if isinstance(title, str) else "",
            "body": body if isinstance(body, str) else "",
            "ttl": _u16(root, "ttl") if "ttl" in root else 8,
            "sound": root.get("sound") is not False,
        }

    def _handle_typing(self, root):
        cps = _u16(root, "cps")
        self.last_typing_cps = 30 if cps > 30 else cps

    @staticmethod
    def _pct(obj, key):
        v = _u16(obj, key)
        return 100 if v > 100 else v

    def _handle_sys(self, root):
        cpu = root.get("cpu")
        cpu = cpu if isinstance(cpu, dict) else {}
        mem = root.get("mem")
        mem = mem if isinstance(mem, dict) else {}
        gpu = root.get("gpu")
        gpu = gpu if isinstance(gpu, dict) else {}

        self.last_sys = {
            "cpu_pct": self._pct(cpu, "pct"), "cores": _u16(cpu, "cores"),
            "mem_pct": self._pct(mem, "pct"),
            "mem_used_mb": _u32(mem, "used_mb"), "mem_total_mb": _u32(mem, "total_mb"),
            "gpu_ok": gpu.get("ok") is True,
            "gpu_pct": self._pct(gpu, "pct"),
            "vram_used_mb": _u32(gpu, "vram_used_mb"),
            "vram_total_mb": _u32(gpu, "vram_total_mb"),
            "temp": _i32(gpu, "temp"), "power": _u16(gpu, "power"),
        }

    def _handle_svc(self, root):
        items = root.get("items")
        items = items if isinstance(items, list) else []
        parsed = []
        for it in items[:SVC_MAX]:
            if not isinstance(it, dict):
                continue
            tag = it.get("tag")
            tag = tag if isinstance(tag, str) else ""
            parsed.append({
                "tag": tag[:3],  # 设备最多留 3 个字符
                "state": _u16(it, "state"),
                "ms": _u16(it, "ms"),
            })
        self.last_svc = {"up": _u16(root, "up"), "total": _u16(root, "total"),
                         "items": parsed}

    # ---------- state ----------

    def _handle_state(self, root):
        label = root.get("label")
        label = label if isinstance(label, str) else "-"
        label = label.encode("utf-8")[:LABEL_MAX].decode("utf-8", "ignore")

        counts = root.get("counts")
        counts = counts if isinstance(counts, dict) else {}
        c = [_u16(counts, "error"), _u16(counts, "running"),
             _u16(counts, "waiting"), _u16(counts, "done")]

        action = root.get("action")
        if not (isinstance(action, str) and action in ACTIONS):
            action = ("failed" if c[0] > 0 else "running" if c[1] > 0 else
                      "waiting" if c[2] > 0 else "idle")

        # state.services 已废弃：设备不再解析，主机仍可发送
        self.last_state = {
            "label": label, "counts": c, "action": action,
            "epoch": _u32(root, "epoch"), "tz": _i32(root, "tz"),
        }

        if label != self.last_label:
            self.last_label = label
            self.glyph_saturated = False
        self._scan_glyphs()

    def _needed_codepoints(self):
        """固定文案优先，再加标签里的汉字；去重，截断到 GLYPH_MAX"""
        raw = []
        overflow = False

        for cp in fixed_codepoints():
            if len(raw) < GLYPH_MAX:
                raw.append(cp)
        for ch in self.last_label:
            if ord(ch) < 0x80:
                continue
            if len(raw) >= GLYPH_MAX:
                overflow = True
                break
            raw.append(ord(ch))

        uniq = []
        for cp in raw:
            if cp not in uniq:
                uniq.append(cp)
        return uniq, overflow

    def _scan_glyphs(self):
        needed, overflow = self._needed_codepoints()
        if not [cp for cp in needed if cp not in self.glyphs]:
            return
        if self.glyph_saturated:
            return
        self._emit({"v": PROTO, "type": "glyph.req", "chars": needed})
        self.glyph_saturated = overflow

    # ---------- 图集 ----------

    def _handle_atlas_begin(self, root):
        w, h = _u16(root, "w"), _u16(root, "h")
        frames = _u16(root, "frames")
        if w != ATLAS_W or h != ATLAS_H:
            self._err("badfield")
            return

        total = _u32(root, "bytes")
        if total != frames * w * h * 2:
            self._err("badfield")
            return
        if total > PARTITION_SIZE - MANIFEST_SIZE:
            self._err("badfield")
            return

        actions = root.get("actions")
        if not isinstance(actions, list):
            self._err("badfield")
            return

        table = []
        for item in actions[:16]:
            if not isinstance(item, dict):
                continue
            name = item.get("name")
            if not isinstance(name, str):
                continue
            table.append({"name": name[:15], "first": _u16(item, "first"),
                          "count": _u16(item, "count"),
                          "fps": _u16(item, "fps")})

        pet = root.get("pet")
        self.atlas_meta = {"pet": pet[:23] if isinstance(pet, str) else "",
                           "w": w, "h": h, "frames": frames, "bytes": total,
                           "actions": table}
        self.atlas_blob = bytearray(total)
        self.atlas_uploading = True
        self.atlas_crc = 0
        self._ack(0)

    def _handle_atlas_chunk(self, root):
        if not self.atlas_uploading:
            self._err("noatlas")
            return
        self._start_chunk(root, "atlas", self.atlas_meta["bytes"])

    def _handle_atlas_commit(self, root):
        if not self.atlas_uploading:
            self._err("flash")
            return
        got = crc32(self.atlas_blob)
        self.atlas_uploading = False
        if got != _u32(root, "crc"):
            self._err("crc")
            return
        self.atlas_crc = got
        self._send_ready()

    # ---------- 字形 ----------

    def _handle_glyph_begin(self, root):
        size, count = _u16(root, "size"), _u16(root, "count")
        total = _u32(root, "bytes")
        entries = root.get("glyphs")

        if (not isinstance(entries, list) or size == 0 or size > GLYPH_SIZE_MAX
                or count == 0 or count > GLYPH_MAX or total == 0
                or total > GLYPH_BLOB_MAX):
            self._err("badfield")
            return

        staged = {}
        for item in entries:
            if not isinstance(item, dict):
                self._err("badfield")
                return
            cp, adv = _u32(item, "cp"), _u16(item, "adv")
            w, h = _u16(item, "w"), _u16(item, "h")
            ofs_x, ofs_y = _i32(item, "ofs_x"), _i32(item, "ofs_y")
            offset = _u32(item, "offset")
            if (w == 0 or h == 0 or w > size or h > GLYPH_H_MAX
                    or offset + w * h > total):
                self._err("badfield")
                return
            staged[cp] = (adv, w, h, ofs_x, ofs_y, offset)

        self.glyph_bytes = total
        self.glyph_blob = bytearray(total)
        self.glyph_staged = staged
        self._ack(0)

    def _handle_glyph_chunk(self, root):
        if self.glyph_bytes == 0:
            self._err("noatlas")
            return
        self._start_chunk(root, "glyph", self.glyph_bytes)

    def _handle_glyph_commit(self, root):
        if self.glyph_staged is None:
            self._err("crc")
            return
        if crc32(self.glyph_blob) != _u32(root, "crc"):
            self._err("crc")
            return
        self.glyphs = self.glyph_staged
        self.glyph_staged = None
        self._send_ready()
        self._scan_glyphs()

    # ---------- 分块 ----------

    def _start_chunk(self, root, target, total):
        length, offset = _u32(root, "len"), _u32(root, "offset")
        if length == 0 or length > CHUNK_MAX:
            self._err("toobig")
            return
        aligned = offset % CHUNK_MAX == 0
        covers = length == CHUNK_MAX or offset + length == total
        if not aligned or not covers or offset + length > total:
            self._err("badfield")
            return

        self.chunk = {"target": target, "len": length, "pos": 0,
                      "offset": offset, "seq": _u32(root, "seq"),
                      "crc": _u32(root, "crc"), "buf": bytearray()}
        self.chunk_started = self.clock

    def _finish_chunk(self):
        c = self.chunk
        self.chunk = None

        got = crc32(c["buf"])
        if got != c["crc"]:
            self._emit({"v": PROTO, "type": "nack", "seq": c["seq"],
                        "reason": "crc", "expected": c["crc"], "got": got})
            return

        if c["target"] == "atlas":
            self.atlas_blob[c["offset"]:c["offset"] + c["len"]] = c["buf"]
        else:
            self.glyph_blob[c["offset"]:c["offset"] + c["len"]] = c["buf"]
        self._ack(c["seq"])
