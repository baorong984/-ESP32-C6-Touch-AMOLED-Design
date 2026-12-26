#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把思源黑体（Noto Sans SC）转成固件内置的 LVGL 字体。

中文不编进固件（字形由主机按需下发，见 DECISIONS D13），这里只转拉丁与数字：

    noto_24  ASCII 0x20-0x7E   顶栏时间、标签里的拉丁字符、计数降字号
    noto_32  数字 0x30-0x39     计数降字号
    noto_48  数字 0x30-0x39     计数主字号

NotoSansSC-VF.ttf 是可变字体，默认实例是 Thin，必须先用 fonttools 固定字重再转换。

依赖：fonttools、lv_font_conv（npm）。
用法：
    python tools/gen_fonts.py
    python tools/gen_fonts.py --src <ttf> --weight 500
"""

import argparse
import os
import subprocess
import tempfile

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

DEFAULT_SRC = r"C:\Windows\Fonts\NotoSansSC-VF.ttf"
DEFAULT_CONV = r"D:\Project\0-tools\lv-font-conv\node_modules\lv_font_conv\lv_font_conv.js"
DEFAULT_OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                           "firmware", "components", "pet_font")

# 设备固定界面中文（编进 Flash，0 SRAM，不占主机 32 字动态缓存）
UI_CN_CHARS = "".join(sorted(set(
    "设置亮度息屏循环换肤旋转静音番茄手势"
    "皮肤返回未连接推送中已切换无此可用"
    "专注休息钟离线开始暂停重置工作准备就绪计时"
    "下右上左声音开关高摇一摇电池模式供电低极正在完成结束关机音量"
    "异常进行待操作"
    "棱镜镜像水平垂直双向无全息"
    "今日统计活跃时长估算费用待机"
    "·！："
)))

FONTS = [
    ("noto_24", 24, "0x20-0x7E", None),
    ("noto_32", 32, "0x30-0x39", None),
    ("noto_48", 48, "0x30-0x39", None),
    ("noto_prism_68", 68, "0x2D,0x30-0x3A", None),
    ("noto_ui_16", 16, "0x20-0x7E", UI_CN_CHARS),
    ("noto_ui_24", 24, "0x20-0x7E", UI_CN_CHARS),
]


def name_records(path):
    font = TTFont(path)
    out = {}
    for rec in font["name"].names:
        if rec.nameID in (0, 1, 13, 14) and rec.nameID not in out:
            try:
                out[rec.nameID] = rec.toUnicode()
            except UnicodeDecodeError:
                pass
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=DEFAULT_SRC, help="思源黑体可变字体路径")
    ap.add_argument("--weight", type=int, default=500, help="字重，Medium=500")
    ap.add_argument("--conv", default=DEFAULT_CONV, help="lv_font_conv.js 路径")
    ap.add_argument("--out", default=DEFAULT_OUT, help="输出目录")
    args = ap.parse_args()

    if not os.path.exists(args.src):
        raise SystemExit("找不到字体：%s" % args.src)
    if not os.path.exists(args.conv):
        raise SystemExit("找不到 lv_font_conv：%s（npm install lv_font_conv）" % args.conv)

    out_dir = os.path.abspath(args.out)
    os.makedirs(out_dir, exist_ok=True)
    names = name_records(args.src)

    with tempfile.TemporaryDirectory() as tmp:
        static = os.path.join(tmp, "noto.ttf")
        instancer.instantiateVariableFont(TTFont(args.src),
                                          {"wght": args.weight}).save(static)

        for name, size, rng, extra in FONTS:
            dst = os.path.join(out_dir, name + ".c")
            # 区间要用 -r；--symbols 是字面字符列表，写区间会被当成字符逐个提取
            cmd = ["node", args.conv, "--font", static, "--size",
                   str(size), "--bpp", "4", "--format", "lvgl",
                   "--no-compress", "--lv-include", "lvgl.h",
                   "-r", rng]
            if extra:
                cmd += ["--symbols", extra]
            cmd += ["-o", dst]
            subprocess.run(cmd, check=True)
            print("wrote %s (%d bytes)" % (dst, os.path.getsize(dst)))

    note = os.path.join(out_dir, "NOTO-ATTRIBUTION.txt")
    with open(note, "w", encoding="utf-8") as f:
        f.write("本目录的 noto_24.c / noto_32.c / noto_48.c 由 tools/gen_fonts.py 生成。\n\n")
        f.write("字体：%s\n" % names.get(1, "Noto Sans SC"))
        f.write("版权：%s\n" % names.get(0, ""))
        f.write("许可：%s\n" % names.get(13, ""))
        f.write("许可链接：%s\n" % names.get(14, ""))
    print("wrote %s" % note)


if __name__ == "__main__":
    main()
