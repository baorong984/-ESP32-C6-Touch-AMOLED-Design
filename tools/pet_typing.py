#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Windows 实时打字互动伴侣工具：检测本机敲键频率（不记录按键内容），
实时推送 {"v":1,"type":"typing","cps":N} 到开发板，让桌宠随打字手速加速律动。

仅依赖 pyserial（使用 Windows 原生 user32.GetAsyncKeyState，无需管理员权限）。

用法：
    python tools/pet_typing.py --port COM5
    python tools/pet_typing.py --fake        # 不接板子本地测试
"""

import argparse
from collections import deque
import ctypes
import sys
import time

from pet_smoke import Link, LoopTransport, PROTO, SerialTransport

# 仅统计常规打字键（字母、数字、空格、回车、退格、标点），不记录具体键值
WATCH_VKS = (
    list(range(0x30, 0x3A)) +  # 0-9
    list(range(0x41, 0x5B)) +  # A-Z
    [0x08, 0x09, 0x0D, 0x20] + # Backspace, Tab, Enter, Space
    list(range(0xBA, 0xC1)) +  # ; = , - . / `
    list(range(0xDB, 0xE0))    # [ \ ] '
)


def local_tz_minutes():
    offset = -time.altzone if (time.daylight and time.localtime().tm_isdst > 0) else -time.timezone
    return int(offset // 60)


def main():
    ap = argparse.ArgumentParser(description="Windows 实时打字状态推送工具")
    ap.add_argument("--port", help="设备 COM 口，例如 COM5")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--fake", action="store_true", help="用假设备本地调试")
    ap.add_argument("--label", default="Typing", help="独立运行时的顶栏标签")
    args = ap.parse_args()

    if sys.platform != "win32":
        raise SystemExit("当前脚本仅支持 Windows（依赖 user32.GetAsyncKeyState）")

    if args.fake:
        from fake_device import FakeDevice
        transport = LoopTransport(FakeDevice())
        print("假设备模式启动（敲击任意键查看 cps 推送，Ctrl+C 退出）")
    else:
        if not args.port:
            raise SystemExit("请指定 --port COMx，或用 --fake 本地测试")
        transport = SerialTransport(args.port, args.baud)
        print("已连接 %s（开始打字即可看到桌宠联动，Ctrl+C 退出）" % args.port)

    link = Link(transport)
    link.send_json({"v": PROTO, "type": "hello"})
    ready = link.wait_for({"ready"}, timeout=5)
    if ready:
        print("设备已就绪: pet=%s" % ready.get("pet", ""))

    get_key = ctypes.windll.user32.GetAsyncKeyState
    prev_down = {vk: False for vk in WATCH_VKS}
    hits = deque()  # 最近 1 秒内每次按下沿的时间戳

    tz_min = local_tz_minutes()
    last_state_ts = 0.0
    last_typing_ts = 0.0
    last_sent_cps = 0

    try:
        while True:
            now = time.monotonic()

            # 20ms 轮询按键按下沿，只计次数、不存键值
            for vk in WATCH_VKS:
                down = bool(get_key(vk) & 0x8000)
                if down and not prev_down[vk]:
                    hits.append(now)
                prev_down[vk] = down

            # 清理 1 秒滑动窗口外的记录
            cutoff = now - 1.0
            while hits and hits[0] < cutoff:
                hits.popleft()

            cps = min(30, len(hits))

            # 每 5s 发一次 idle 心跳 state（保持连接与顶栏时间）
            if now - last_state_ts >= 5.0:
                last_state_ts = now
                link.send_json({
                    "v": PROTO,
                    "type": "state",
                    "action": "idle",
                    "label": args.label,
                    "counts": {"error": 0, "running": 0, "waiting": 0, "done": 0},
                    "epoch": int(time.time()),
                    "tz": tz_min,
                })

            # 打字期间每 150ms 推送一次；停打时补发一次 cps=0
            if cps > 0 and now - last_typing_ts >= 0.15:
                last_typing_ts = now
                last_sent_cps = cps
                link.send_json({"v": PROTO, "type": "typing", "cps": cps})
                print("\r打字手速: %2d cps  " % cps, end="", flush=True)
            elif cps == 0 and last_sent_cps > 0 and now - last_typing_ts >= 0.35:
                last_typing_ts = now
                last_sent_cps = 0
                link.send_json({"v": PROTO, "type": "typing", "cps": 0})
                print("\r打字手速:  0 cps  ", end="", flush=True)

            # 消费设备回包，防止缓冲积压
            link.poll()
            time.sleep(0.02)
    except KeyboardInterrupt:
        if last_sent_cps > 0:
            link.send_json({"v": PROTO, "type": "typing", "cps": 0})
        print("\n已停止打字互动")


if __name__ == "__main__":
    main()
