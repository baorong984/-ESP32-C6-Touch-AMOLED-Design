#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成下拉菜单九宫格图标（32x32 A8 单色蒙版，4x 超采样抗锯齿，常驻 Flash 零 SRAM）。

用法：
    python tools/gen_ui_icons.py
产物：
    firmware/components/pet_ui/include/pet_ui_icons.h
    firmware/components/pet_ui/pet_ui_icons.c
"""

import math
import os
from PIL import Image, ImageDraw

SIZE = 32
SS = 4  # 4x 超采样（128x128 矢量绘制后 Lanczos 缩放到 32x32）
S = SIZE * SS
C = S / 2.0

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT_H = os.path.join(ROOT, "firmware", "components", "pet_ui", "include", "pet_ui_icons.h")
OUT_C = os.path.join(ROOT, "firmware", "components", "pet_ui", "pet_ui_icons.c")


def new_canvas():
    return Image.new("L", (S, S), 0)


def draw_settings():
    """齿轮（设置）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    for i in range(8):
        ang = i * math.pi / 4.0
        tx = C + math.cos(ang) * 42
        ty = C + math.sin(ang) * 42
        d.ellipse([tx - 11, ty - 11, tx + 11, ty + 11], fill=255)
    d.ellipse([C - 34, C - 34, C + 34, C + 34], fill=255)
    d.ellipse([C - 16, C - 16, C + 16, C + 16], fill=0)
    return img


def draw_bright():
    """太阳（亮度）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    d.ellipse([C - 22, C - 22, C + 22, C + 22], fill=255)
    for i in range(8):
        ang = i * math.pi / 4.0
        x1 = C + math.cos(ang) * 32
        y1 = C + math.sin(ang) * 32
        x2 = C + math.cos(ang) * 48
        y2 = C + math.sin(ang) * 48
        d.line([x1, y1, x2, y2], fill=255, width=10)
        d.ellipse([x1 - 5, y1 - 5, x1 + 5, y1 + 5], fill=255)
        d.ellipse([x2 - 5, y2 - 5, x2 + 5, y2 + 5], fill=255)
    return img


def draw_off():
    """电源符号（息屏）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    r = 40
    d.arc([C - r, C - r, C + r, C + r], start=-52, end=232, fill=255, width=11)
    # 顶部竖线
    d.rounded_rectangle([C - 6, 16, C + 6, C + 4], radius=6, fill=255)
    return img


def draw_cycle():
    """双弧循环箭头（桌面循环）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    r = 38
    d.arc([C - r, C - r, C + r, C + r], start=25, end=165, fill=255, width=11)
    d.arc([C - r, C - r, C + r, C + r], start=205, end=345, fill=255, width=11)
    # 右上箭头
    d.polygon([(C + 37, C - 2), (C + 20, C - 22), (C + 48, C - 24)], fill=255)
    # 左下箭头
    d.polygon([(C - 37, C + 2), (C - 20, C + 22), (C - 48, C + 24)], fill=255)
    return img


def draw_skin():
    """萌宠剪影（换肤）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 左耳、右耳
    d.polygon([(26, 56), (32, 18), (58, 42)], fill=255)
    d.polygon([(102, 56), (96, 18), (70, 42)], fill=255)
    # 圆脸
    d.ellipse([22, 36, 106, 110], fill=255)
    # 眼睛挖空
    d.ellipse([44, 62, 56, 74], fill=0)
    d.ellipse([72, 62, 84, 74], fill=0)
    # 小嘴
    d.arc([56, 78, 72, 92], start=10, end=170, fill=0, width=5)
    return img


def draw_rotate():
    """旋转箭头（旋转）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    r = 40
    d.arc([C - r, C - r, C + r, C + r], start=-70, end=220, fill=255, width=11)
    # 顶部箭头指向右
    d.polygon([(C + 24, 24), (C + 4, 10), (C + 4, 38)], fill=255)
    # 中心小方框代表屏幕
    d.rounded_rectangle([C - 15, C - 15, C + 15, C + 15], radius=5, fill=255)
    return img


def draw_sound():
    """喇叭+声波（声音开）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 喇叭箱体 + 锥体
    d.rounded_rectangle([18, 48, 40, 80], radius=4, fill=255)
    d.polygon([(36, 48), (68, 24), (68, 104), (36, 80)], fill=255)
    # 两道声波弧
    d.arc([62, 42, 92, 86], start=-50, end=50, fill=255, width=9)
    d.arc([74, 26, 112, 102], start=-55, end=55, fill=255, width=9)
    return img


def draw_mute():
    """喇叭+叉号（已静音）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([18, 48, 40, 80], radius=4, fill=255)
    d.polygon([(36, 48), (68, 24), (68, 104), (36, 80)], fill=255)
    # 右侧 X
    d.line([80, 48, 110, 80], fill=255, width=10)
    d.line([110, 48, 80, 80], fill=255, width=10)
    return img


def draw_pomo():
    """秒表/番茄钟（番茄）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 顶部按帽
    d.rounded_rectangle([C - 16, 14, C + 16, 25], radius=5, fill=255)
    d.rectangle([C - 6, 22, C + 6, 34], fill=255)
    # 表盘外圈
    r = 38
    cy = C + 8
    d.ellipse([C - r, cy - r, C + r, cy + r], outline=255, width=11)
    # 指针
    d.line([C, cy, C, cy - 22], fill=255, width=9)
    d.line([C, cy, C + 18, cy + 10], fill=255, width=9)
    d.ellipse([C - 6, cy - 6, C + 6, cy + 6], fill=255)
    return img


def draw_imu():
    """倾斜设备+波纹（手势）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 中心圆角矩形（设备本体）
    d.rounded_rectangle([42, 34, 86, 94], radius=12, outline=255, width=10)
    d.ellipse([C - 6, 76, C + 6, 88], fill=255)
    # 左右晃动波纹
    d.arc([12, 36, 38, 92], start=130, end=230, fill=255, width=9)
    d.arc([90, 36, 116, 92], start=-50, end=50, fill=255, width=9)
    return img


def draw_prism():
    """胶合分光棱镜立方体 + 对角分光面（全息棱镜）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 立方体外轮廓（正投影方框 + 45° 对角分光面）
    d.rounded_rectangle([20, 20, 108, 108], radius=14, outline=255, width=10)
    d.line([24, 104, 104, 24], fill=255, width=9)
    # 中心光点/折射星芒
    d.ellipse([C - 11, C - 11, C + 11, C + 11], fill=255)
    # 下方入射 + 前方出射短光束暗示
    d.line([C, 90, C, 118], fill=255, width=8)
    return img


def draw_mirror():
    """对称镜像符号（镜像翻转轴）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 中心虚线轴
    for y in range(18, 110, 22):
        d.rounded_rectangle([C - 4, y, C + 4, y + 13], radius=4, fill=255)
    # 左实心三角 + 右空心三角
    d.polygon([(16, 64), (48, 30), (48, 98)], fill=255)
    d.polygon([(112, 64), (80, 30), (80, 98)], outline=255, width=8)
    return img


def draw_daily():
    """三柱统计图（今日统计）"""
    img = new_canvas()
    d = ImageDraw.Draw(img)
    # 底座横线
    d.rounded_rectangle([18, 96, 110, 108], radius=5, fill=255)
    # 三根圆角柱体
    d.rounded_rectangle([24, 58, 44, 92], radius=6, fill=255)
    d.rounded_rectangle([54, 24, 74, 92], radius=6, fill=255)
    d.rounded_rectangle([84, 42, 104, 92], radius=6, fill=255)
    return img


ICONS = [
    ("ui_icon_settings", draw_settings),
    ("ui_icon_bright",   draw_bright),
    ("ui_icon_off",      draw_off),
    ("ui_icon_cycle",    draw_cycle),
    ("ui_icon_skin",     draw_skin),
    ("ui_icon_rotate",   draw_rotate),
    ("ui_icon_sound",    draw_sound),
    ("ui_icon_mute",     draw_mute),
    ("ui_icon_pomo",     draw_pomo),
    ("ui_icon_imu",      draw_imu),
    ("ui_icon_prism",    draw_prism),
    ("ui_icon_mirror",   draw_mirror),
    ("ui_icon_daily",    draw_daily),
]


def main():
    os.makedirs(os.path.dirname(OUT_H), exist_ok=True)

    with open(OUT_H, "w", encoding="utf-8") as fh:
        fh.write("#pragma once\n\n")
        fh.write("#include \"lvgl.h\"\n\n")
        fh.write("/* 由 tools/gen_ui_icons.py 生成（32x32 A8 抗锯齿单色蒙版，常驻 Flash 零 SRAM） */\n\n")
        fh.write("#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n")
        for name, _ in ICONS:
            fh.write("extern const lv_image_dsc_t %s;\n" % name)
        fh.write("\n#ifdef __cplusplus\n}\n#endif\n")

    with open(OUT_C, "w", encoding="utf-8") as fc:
        fc.write("#include \"pet_ui_icons.h\"\n\n")
        fc.write("#include <stdint.h>\n\n")
        for name, fn in ICONS:
            im = fn().resize((SIZE, SIZE), Image.Resampling.LANCZOS)
            data = im.tobytes()
            fc.write("static const uint8_t %s_map[%d] = {\n" % (name, len(data)))
            for i in range(0, len(data), 16):
                row = ", ".join("0x%02X" % b for b in data[i:i + 16])
                fc.write("    %s,\n" % row)
            fc.write("};\n\n")
            fc.write("const lv_image_dsc_t %s = {\n" % name)
            fc.write("    .header = {\n")
            fc.write("        .magic = LV_IMAGE_HEADER_MAGIC,\n")
            fc.write("        .cf = LV_COLOR_FORMAT_A8,\n")
            fc.write("        .flags = 0,\n")
            fc.write("        .w = %d,\n" % SIZE)
            fc.write("        .h = %d,\n" % SIZE)
            fc.write("        .stride = %d,\n" % SIZE)
            fc.write("    },\n")
            fc.write("    .data_size = sizeof(%s_map),\n" % name)
            fc.write("    .data = %s_map,\n" % name)
            fc.write("};\n\n")

    print("wrote %s and %s (%d icons, %d B Flash)" %
          (OUT_H, OUT_C, len(ICONS), len(ICONS) * SIZE * SIZE))


if __name__ == "__main__":
    main()
