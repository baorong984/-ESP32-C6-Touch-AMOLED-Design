#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""主机脚本 ↔ 假设备的全流程联调自测（不需要板子）。

跑的是 tools/pet_smoke.py 里真实的主机代码路径（分块上传、CRC、重试、字形应答），
对端是 tools/fake_device.py——一份照 PROTOCOL.md 写的设备协议状态机。

    python tools/selftest.py

全部通过时退出码为 0。它验证的是"主机脚本 ↔ 协议文档"这一层，固件本身仍要真机验证。
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pet_smoke as ps
from fake_device import ATLAS_H, ATLAS_W, FakeDevice, fixed_codepoints

FAILS = []


def check(cond, what):
    print("  %s %s" % ("ok  " if cond else "FAIL", what))
    if not cond:
        FAILS.append(what)


def new_link():
    dev = FakeDevice()
    transport = ps.LoopTransport(dev)
    return dev, transport, ps.Link(transport)


def make_atlas(actions):
    frames = ps.make_frames(actions)
    blob = b"".join(ps.to_rgb565_be(f) for f in frames)
    table = []
    first = 0
    for name, count, _ in actions:
        table.append({"name": name, "first": first, "count": count, "fps": 8})
        first += count
    begin = {"v": ps.PROTO, "type": "atlas.begin", "pet": "selftest",
             "w": ATLAS_W, "h": ATLAS_H, "frames": len(frames),
             "bytes": len(blob), "crc": ps.crc32(blob), "actions": table}
    return begin, blob


def test_handshake():
    print("场景：握手")
    dev, transport, link = new_link()

    ready = link.wait_for({"ready"}, timeout=5)
    check(ready is not None, "开机发 ready")
    if ready:
        font = ready.get("font", {})
        check(font.get("size") == 24 and font.get("glyph_h_max") == 32,
              "ready 带 font.size / glyph_h_max")
        check(font.get("line_height") and font.get("base_line") is not None,
              "ready 带字体行度量")

    link.send_json({"v": ps.PROTO, "type": "hello"})
    check(link.wait_for({"ready"}, timeout=5) is not None, "hello 回 ready")

    link.send_json({"v": ps.PROTO, "type": "ping"})
    check(link.wait_for({"pong"}, timeout=5) is not None, "ping 回 pong")


def test_atlas_upload():
    print("场景：图集下发")
    dev, transport, link = new_link()

    # 3 帧不是 4096 的整数倍，顺带覆盖"末块不足一扇区"
    begin, blob = make_atlas([("idle", 2, (48, 160, 110)),
                              ("running", 1, (60, 130, 240))])
    ok = ps.upload(link, begin, "atlas.chunk", "atlas.commit", blob)
    check(ok, "分块上传 + commit 成功")
    check(bytes(dev.atlas_blob) == blob, "设备收到的图集与主机发出的逐字节一致")
    check(dev.atlas_crc == ps.crc32(blob), "commit 校验的 CRC 正确")
    check(dev.atlas_meta["actions"][1]["name"] == "running", "动作表已解析")


def test_atlas_errors():
    print("场景：图集错误处理")
    dev, transport, link = new_link()
    begin, blob = make_atlas([("idle", 2, (48, 160, 110))])

    link.send_json(begin)
    check(link.wait_for({"ack"}, timeout=5) is not None, "atlas.begin 回 ack")

    piece = blob[0:4096]
    bad = {"v": ps.PROTO, "type": "atlas.chunk", "seq": 0, "offset": 0,
           "len": len(piece), "crc": ps.crc32(piece) ^ 0xFFFF}
    link.send_blob(bad, piece)
    nack = link.wait_for({"nack", "ack", "err"}, timeout=5)
    check(nack and nack.get("type") == "nack" and nack.get("reason") == "crc",
          "坏 CRC 的块被 nack(crc)")
    check(nack and nack.get("expected") == bad["crc"]
          and nack.get("got") == ps.crc32(piece), "nack 带上 expected/got")

    good = dict(bad)
    good["crc"] = ps.crc32(piece)
    link.send_blob(good, piece)
    ack = link.wait_for({"ack", "nack", "err"}, timeout=5)
    check(ack and ack.get("type") == "ack" and ack.get("seq") == 0,
          "重传后 ack")

    link.send_json({"v": ps.PROTO, "type": "atlas.chunk", "seq": 1,
                    "offset": 100, "len": 4096, "crc": 0})
    resp = link.wait_for({"err", "ack", "nack"}, timeout=5)
    check(resp and resp.get("type") == "err"
          and resp.get("reason") == "badfield", "非 4096 对齐的块被拒")

    link.send_json({"v": ps.PROTO, "type": "atlas.chunk", "seq": 1,
                    "offset": 0, "len": 8192, "crc": 0})
    resp = link.wait_for({"err", "ack", "nack"}, timeout=5)
    check(resp and resp.get("type") == "err"
          and resp.get("reason") == "toobig", "超过 4096 的块被拒")

    dev2, transport2, link2 = new_link()
    link2.send_json({"v": ps.PROTO, "type": "atlas.chunk", "seq": 0,
                     "offset": 0, "len": 4096, "crc": 0})
    resp = link2.wait_for({"err", "ack", "nack"}, timeout=5)
    check(resp and resp.get("type") == "err"
          and resp.get("reason") == "noatlas", "没有 begin 就发块被拒")


def test_chunk_timeout():
    print("场景：块超时")
    dev, transport, link = new_link()
    begin, blob = make_atlas([("idle", 1, (48, 160, 110))])

    link.send_json(begin)
    link.wait_for({"ack"}, timeout=5)
    link.send_json({"v": ps.PROTO, "type": "atlas.chunk", "seq": 0,
                    "offset": 0, "len": 4096, "crc": 0})
    transport.advance(3.0)

    nack = link.wait_for({"nack", "ack", "err"}, timeout=5)
    check(nack and nack.get("type") == "nack"
          and nack.get("reason") == "timeout", "块数据超时 → nack(timeout)")


def test_state_and_glyphs():
    print("场景：状态帧与字形")
    dev, transport, link = new_link()

    ready = link.wait_for({"ready"}, timeout=5)
    base_line = ready.get("font", {}).get("base_line", 7) if ready else 7
    glyphs = ps.GlyphServer(h_max=32)

    req = link.wait_for({"glyph.req"}, timeout=5)
    check(req is not None, "开机按固定文案请求字形")
    if req:
        check(sorted(req["chars"]) == sorted(fixed_codepoints()),
              "开机请求的是固定文案的 16 个字形")
        ps.handle_glyph_req(link, glyphs, req["chars"], base_line)
        check(len(dev.glyphs) == len(fixed_codepoints()), "字形已入库")

    link.send_json({"v": ps.PROTO, "type": "state", "label": "Qoder · 正在重构",
                    "counts": {"error": 0, "running": 1, "waiting": 0,
                               "done": 0},
                    "services": {"up": 1, "total": 1, "ok": True}})
    req2 = link.wait_for({"glyph.req"}, timeout=5)
    check(req2 is not None, "新标签触发字形请求")
    if req2:
        chars = set(req2["chars"])
        check(set(fixed_codepoints()) <= chars,
              "请求里带上固定文案（整批语义，不是只请求缺的）")
        check(all(ord(c) in chars for c in "正在重构"), "请求里带上标签新字")
        ps.handle_glyph_req(link, glyphs, req2["chars"], base_line)

    reqs = [e for e in dev.events if e["type"] == "glyph.req"]
    check(len(reqs) == 2, "提交后重新扫描不再重复请求")
    check(all(cp in dev.glyphs for cp in fixed_codepoints()),
          "固定文案字形仍在缓存里")

    link.send_json({"v": ps.PROTO, "type": "state", "label": "x",
                    "counts": {"error": 0, "running": 0, "waiting": 0,
                               "done": 3},
                    "services": {"up": 1, "total": 1, "ok": True}})
    check(dev.last_state["action"] == "idle", "无 action 时按 counts 推导 idle")

    link.send_json({"v": ps.PROTO, "type": "state", "label": "x",
                    "counts": {"error": 1, "running": 2, "waiting": 0,
                               "done": 0},
                    "services": {"up": 1, "total": 1, "ok": True}})
    check(dev.last_state["action"] == "failed", "error 优先于 running")

    link.send_json({"v": ps.PROTO, "type": "state", "action": "waiting",
                    "label": "x",
                    "counts": {"error": 1, "running": 0, "waiting": 0,
                               "done": 0},
                    "services": {"up": 1, "total": 1, "ok": True}})
    check(dev.last_state["action"] == "waiting", "显式 action 覆盖推导")


def test_long_lines():
    print("场景：长行（真实桌宠与满载字形）")
    dev, transport, link = new_link()

    # 真实桌宠有 9 个动作，atlas.begin 实测 551 字节
    names = ["idle", "running-right", "running-left", "waving", "jumping",
             "failed", "review", "waiting", "running"]
    actions = [{"name": n, "first": i * 6, "count": 6, "fps": 8}
               for i, n in enumerate(names)]
    frames = len(names) * 6
    total = frames * ATLAS_W * ATLAS_H * 2
    link.send_json({"v": ps.PROTO, "type": "atlas.begin", "pet": "bamboo",
                    "w": ATLAS_W, "h": ATLAS_H, "frames": frames,
                    "bytes": total, "crc": 0, "actions": actions})
    resp = link.wait_for({"ack", "err"}, timeout=5)
    check(resp and resp.get("type") == "ack",
          "9 个动作的 atlas.begin（551 字节）被接受")

    # 满载 32 个字形的 glyph.begin 实测 2367 字节
    dev2, transport2, link2 = new_link()
    entries = [{"cp": 0x4E00 + i, "adv": 24, "w": 24, "h": 28, "ofs_x": 0,
                "ofs_y": -7, "offset": i * 672} for i in range(32)]
    blob = bytes(32 * 24 * 28)
    begin = {"v": ps.PROTO, "type": "glyph.begin", "size": 24, "count": 32,
             "bytes": len(blob), "crc": ps.crc32(blob), "glyphs": entries}
    check(ps.upload(link2, begin, "glyph.chunk", "glyph.commit", blob),
          "满载 32 个字形的 glyph.begin（2367 字节）走完整流程")
    check(len(dev2.glyphs) == 32, "32 个字形全部入库")


def test_malformed():
    print("场景：非法消息")
    dev, transport, link = new_link()
    link.wait_for({"ready", "glyph.req"}, timeout=5)

    transport.write(b"{oops}\n")
    resp = link.wait_for({"err"}, timeout=5)
    check(resp and resp.get("reason") == "badjson", "非法 JSON → err(badjson)")

    link.send_json({"v": 2, "type": "ping"})
    resp = link.wait_for({"err", "pong"}, timeout=5)
    check(resp and resp.get("type") == "err"
          and resp.get("reason") == "badversion", "版本号不对 → err(badversion)")

    transport.write(b"x" * 5000 + b"\n")
    resp = link.wait_for({"err"}, timeout=5)
    check(resp and resp.get("reason") == "toobig", "超过 4096 字节的行 → err(toobig)")

    link.send_json({"v": ps.PROTO, "type": "unknown.thing"})
    check(link.wait_for({"pong", "err", "ready", "ack", "nack"}, timeout=0.3)
          is None, "未知类型被忽略")


def test_skin_fail():
    print("场景：皮肤不可用")
    dev, transport, link = new_link()
    link.send_json({"v": ps.PROTO, "type": "skin.fail", "pet": "nope",
                    "reason": "missing"})
    check(dev.last_skin_fail == "nope", "skin.fail 被设备接受并记录")
    check(link.wait_for({"err"}, timeout=0.3) is None, "skin.fail 不触发 err")


def test_notify():
    print("场景：事件提醒气泡")
    dev, transport, link = new_link()
    link.send_json({"v": ps.PROTO, "type": "notify", "level": "warn",
                    "title": "Agent", "body": "Need approval",
                    "ttl": 10, "sound": True})
    check(dev.last_notify and dev.last_notify["level"] == "warn"
          and dev.last_notify["body"] == "Need approval",
          "notify 被设备接受并记录")
    check(link.wait_for({"err"}, timeout=0.3) is None, "notify 不触发 err")


def test_typing():
    print("场景：打字状态互动")
    dev, transport, link = new_link()
    link.send_json({"v": ps.PROTO, "type": "typing", "cps": 8})
    check(dev.last_typing_cps == 8, "typing(cps=8) 被设备接受并记录")
    link.send_json({"v": ps.PROTO, "type": "typing", "cps": 99})
    check(dev.last_typing_cps == 30, "typing 超上限被截断到 30")
    check(link.wait_for({"err"}, timeout=0.3) is None, "typing 不触发 err")


def main():
    test_handshake()
    test_atlas_upload()
    test_atlas_errors()
    test_chunk_timeout()
    test_state_and_glyphs()
    test_long_lines()
    test_skin_fail()
    test_notify()
    test_typing()
    test_malformed()

    print("\n失败 %d 项" % len(FAILS))
    for item in FAILS:
        print("  - %s" % item)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
