#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成并打包 16kHz/16-bit 单声道 PCM 提示音（方案 B：真采样数据常驻 Flash，0 SRAM）。

默认用物理建模/泛音叠响/混响尾音生成 5 条高质感短音效：
  - tap.wav     轻脆气泡/木质触控音（~85ms）
  - waiting.wav 温暖玻璃马林巴上行五度（~440ms）
  - failed.wav  柔和低沉下行小三度双咚（~460ms）
  - done.wav    明亮钢片琴大九和弦琶音（~620ms）
  - notify.wav  全息棱镜水晶和弦泛音（~540ms）

同时将预览 .wav 输出到 tools/out/sfx/（可直接双击试听），并生成 C 数组：
  firmware/components/pet_audio/pet_sfx_data.h
  firmware/components/pet_audio/pet_sfx_data.c

如需替换成自己的 WAV，把同名文件放进某目录后运行：
  python tools/gen_sfx.py --wav-dir <你的wav目录>
"""

import argparse
import os
import wave

import numpy as np

SR = 16000
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT_WAV_DIR = os.path.join(ROOT, "tools", "out", "sfx")
OUT_H = os.path.join(ROOT, "firmware", "components", "pet_audio", "pet_sfx_data.h")
OUT_C = os.path.join(ROOT, "firmware", "components", "pet_audio", "pet_sfx_data.c")


def time_axis(dur_s):
    return np.arange(int(round(dur_s * SR)), dtype=np.float64) / SR


def soft_clip(x, drive=1.25):
    return np.tanh(x * drive) / np.tanh(drive)


def simple_reverb(x, wet=0.22):
    """轻量多抽头早期反射+尾音混响，增加空气感与玻璃通透度。"""
    taps = [
        (0.023, 0.42),
        (0.041, 0.31),
        (0.067, 0.23),
        (0.101, 0.16),
        (0.149, 0.11),
    ]
    out = x.copy()
    for delay_s, gain in taps:
        d = int(delay_s * SR)
        if d < len(x):
            shifted = np.zeros_like(x)
            shifted[d:] = x[:-d]
            out += shifted * gain * wet * 2.1
    return out


def bell_note(t, start, freq, decay, amp=1.0, brightness=1.0):
    """玻璃钢片琴/马林巴泛音音色（基频 + 偶/奇次谐波 + 微失谐闪光）。"""
    dt = t - start
    mask = dt >= 0
    out = np.zeros_like(t)
    u = dt[mask]
    # 极快起音（3ms）避免爆音，自然指数衰减
    attack = 1.0 - np.exp(-u / 0.003)
    body = (
        1.00 * np.sin(2 * np.pi * freq * u) * np.exp(-u / decay)
        + 0.34 * brightness * np.sin(2 * np.pi * freq * 2.0 * u) * np.exp(-u / (decay * 0.55))
        + 0.16 * brightness * np.sin(2 * np.pi * freq * 3.01 * u) * np.exp(-u / (decay * 0.32))
        + 0.07 * brightness * np.sin(2 * np.pi * freq * 4.02 * u) * np.exp(-u / (decay * 0.20))
    )
    out[mask] = attack * body * amp
    return out


def finish_pcm(x, peak=0.88):
    # 首尾微淡出保证零直流阶跃
    n = len(x)
    fade_in = min(int(0.002 * SR), n // 8)
    fade_out = min(int(0.018 * SR), n // 4)
    y = x - np.mean(x)
    if fade_in > 0:
        y[:fade_in] *= np.linspace(0.0, 1.0, fade_in)
    if fade_out > 0:
        y[-fade_out:] *= np.linspace(1.0, 0.0, fade_out) ** 1.5
    m = float(np.max(np.abs(y)))
    if m > 1e-9:
        y = y / m * peak
    return np.clip(np.round(y * 32767.0), -32768, 32767).astype(np.int16)


def synth_tap():
    """轻脆木质气泡触控音：短促下滑正弦 + 柔和瞬态敲击。"""
    t = time_axis(0.088)
    f0, f1 = 680.0, 210.0
    freq = f1 + (f0 - f1) * np.exp(-t / 0.016)
    phase = 2 * np.pi * np.cumsum(freq) / SR
    env = (1.0 - np.exp(-t / 0.0018)) * np.exp(-t / 0.022)
    pop = np.sin(phase) * env
    # 轻微木质咔哒瞬态
    rng = np.random.default_rng(7)
    click = rng.normal(0.0, 1.0, len(t))
    click = np.convolve(click, np.array([0.25, 0.5, 0.25]), mode="same")
    click *= np.exp(-t / 0.0035) * 0.22
    # 高频微泛音提亮
    ping = np.sin(2 * np.pi * 1580.0 * t) * np.exp(-t / 0.011) * 0.14
    return finish_pcm(soft_clip(pop + click + ping, 1.25), peak=0.78)


def warm_pluck(t, start, freq, decay, amp=1.0, body_2nd=0.22):
    """温暖木质/罗德斯电钢拨弦（低中频为主，无刺耳高频金属泛音）。"""
    dt = t - start
    mask = dt >= 0
    out = np.zeros_like(t)
    u = dt[mask]
    # 轻微起音音高微降，模拟手指轻敲木琴/按键的物理质感
    f = freq * (1.0 + 0.035 * np.exp(-u / 0.008))
    ph = 2 * np.pi * np.cumsum(f) / SR
    env = (1.0 - np.exp(-u / 0.003)) * np.exp(-u / decay)
    sig = 1.00 * np.sin(ph) + body_2nd * np.sin(2 * ph) * np.exp(-u / (decay * 0.45))
    # 极轻木质瞬态，与 tap / failed 风格统一
    rng = np.random.default_rng(int(freq) + 13)
    knock = rng.normal(0.0, 1.0, len(u))
    knock = np.convolve(knock, np.array([0.2, 0.3, 0.3, 0.2]), mode="same")
    knock *= np.exp(-u / 0.0028) * 0.08
    out[mask] = (sig * env + knock) * amp
    return out


def synth_waiting():
    """温暖木质双敲上升音 G4 -> C5（干脆不刺耳，与 tap/failed 同风格）。"""
    t = time_axis(0.28)
    x = (
        warm_pluck(t, 0.000, 392.00, 0.075, amp=0.88, body_2nd=0.25)
        + warm_pluck(t, 0.092, 523.25, 0.115, amp=0.95, body_2nd=0.20)
    )
    return finish_pcm(soft_clip(x, 1.28), peak=0.84)


def synth_failed():
    """柔和低沉下行小三度双咚（温暖提醒而非刺耳警报）。"""
    t = time_axis(0.46)

    def warm_thud(start, f_start, f_end, decay, amp):
        dt = t - start
        mask = dt >= 0
        out = np.zeros_like(t)
        u = dt[mask]
        freq = f_end + (f_start - f_end) * np.exp(-u / 0.032)
        ph = 2 * np.pi * np.cumsum(freq) / SR
        env = (1.0 - np.exp(-u / 0.005)) * np.exp(-u / decay)
        sig = 0.85 * np.sin(ph) + 0.28 * np.sin(2 * ph) + 0.09 * np.sin(3 * ph)
        out[mask] = sig * env * amp
        return out

    x = warm_thud(0.000, 315.0, 293.66, 0.125, 0.90) + warm_thud(0.145, 265.0, 233.08, 0.175, 0.95)
    return finish_pcm(soft_clip(simple_reverb(x, wet=0.14), 1.35), peak=0.86)


def bubble_pop(t, start, f0, f1, decay, amp=1.0):
    """弹性气泡音（和 tap 同源物理滑音，清脆活泼无金属尖刺）。"""
    dt = t - start
    mask = dt >= 0
    out = np.zeros_like(t)
    u = dt[mask]
    freq = f1 + (f0 - f1) * np.exp(-u / 0.018)
    ph = 2 * np.pi * np.cumsum(freq) / SR
    env = (1.0 - np.exp(-u / 0.0025)) * np.exp(-u / decay)
    sig = 0.90 * np.sin(ph) + 0.16 * np.sin(2 * ph) * np.exp(-u / (decay * 0.5))
    out[mask] = sig * env * amp
    return out


def synth_done():
    """轻快弹跳三连气泡「啵-啵-嘣！」：前两声短促俏皮，尾音温暖饱满收束。"""
    t = time_axis(0.42)
    x = (
        bubble_pop(t, 0.000, 380.0, 523.25, 0.060, amp=0.72)
        + bubble_pop(t, 0.072, 460.0, 659.25, 0.068, amp=0.80)
        + bubble_pop(t, 0.150, 580.0, 783.99, 0.155, amp=0.92)
        + bubble_pop(t, 0.150, 290.0, 392.00, 0.175, amp=0.42)
    )
    return finish_pcm(soft_clip(x, 1.22), peak=0.86)


def synth_notify():
    """单声温润声呐轻鸣（慢起音 + 五度底音衬托，和双敲/气泡节奏完全区分）。"""
    t = time_axis(0.40)
    # 22ms 柔和起音，像轻拍水面或静音通知灯亮起的呼吸感
    env = (1.0 - np.exp(-t / 0.022)) * np.exp(-t / 0.145)
    f_main = 440.0 * (1.0 - 0.015 * (t / 0.40))
    ph_main = 2 * np.pi * np.cumsum(f_main) / SR
    ph_sub = 2 * np.pi * 220.0 * t
    ph_fifth = 2 * np.pi * 329.63 * t
    sig = (
        0.78 * np.sin(ph_main)
        + 0.30 * np.sin(ph_fifth) * np.exp(-t / 0.11)
        + 0.24 * np.sin(ph_sub) * np.exp(-t / 0.13)
    ) * env
    return finish_pcm(soft_clip(simple_reverb(sig, wet=0.14), 1.15), peak=0.82)


SFX = [
    ("tap",     synth_tap),
    ("waiting", synth_waiting),
    ("failed",  synth_failed),
    ("done",    synth_done),
    ("notify",  synth_notify),
]


def save_wav(path, pcm):
    with wave.open(path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SR)
        wf.writeframes(pcm.tobytes())


def load_wav(path):
    with wave.open(path, "rb") as wf:
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        sr = wf.getframerate()
        raw = wf.readframes(wf.getnframes())
    if sw == 2:
        data = np.frombuffer(raw, dtype=np.int16).astype(np.float64) / 32768.0
    elif sw == 1:
        data = (np.frombuffer(raw, dtype=np.uint8).astype(np.float64) - 128.0) / 128.0
    else:
        raise SystemExit("%s: 仅支持 8/16-bit PCM WAV" % path)
    if ch > 1:
        data = data.reshape(-1, ch).mean(axis=1)
    if sr != SR:
        # 线性重采样到 16kHz
        new_len = max(1, int(round(len(data) * SR / sr)))
        old_x = np.linspace(0.0, 1.0, len(data))
        new_x = np.linspace(0.0, 1.0, new_len)
        data = np.interp(new_x, old_x, data)
    return finish_pcm(data, peak=0.88)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav-dir", default=None, help="自定义 WAV 目录（缺哪个仍用内置合成补齐）")
    args = ap.parse_args()

    os.makedirs(OUT_WAV_DIR, exist_ok=True)
    os.makedirs(os.path.dirname(OUT_C), exist_ok=True)

    clips = []
    total_bytes = 0
    for name, fn in SFX:
        custom = os.path.join(args.wav_dir, name + ".wav") if args.wav_dir else None
        if custom and os.path.exists(custom):
            pcm = load_wav(custom)
            src = "custom"
        else:
            pcm = fn()
            src = "synth"
        wav_path = os.path.join(OUT_WAV_DIR, name + ".wav")
        save_wav(wav_path, pcm)
        clips.append((name, pcm))
        total_bytes += len(pcm) * 2
        print("  %-8s [%s] %5d samples (%4.0f ms, %5d B) -> %s"
              % (name, src, len(pcm), len(pcm) * 1000.0 / SR, len(pcm) * 2, wav_path))

    with open(OUT_H, "w", encoding="utf-8") as fh:
        fh.write("#pragma once\n\n")
        fh.write("#include <stddef.h>\n#include <stdint.h>\n\n")
        fh.write("/* 由 tools/gen_sfx.py 生成（16kHz / 16-bit 单声道 PCM，常驻 Flash 零 SRAM） */\n\n")
        fh.write("#define PET_SFX_SAMPLE_HZ %d\n\n" % SR)
        for name, _ in clips:
            fh.write("extern const int16_t pet_sfx_%s_pcm[];\n" % name)
            fh.write("extern const size_t pet_sfx_%s_len;\n\n" % name)

    with open(OUT_C, "w", encoding="utf-8") as fc:
        fc.write('#include "pet_sfx_data.h"\n\n')
        for name, pcm in clips:
            arr = pcm.tolist()
            fc.write("const int16_t pet_sfx_%s_pcm[%d] = {\n" % (name, len(arr)))
            for i in range(0, len(arr), 12):
                fc.write("    %s,\n" % ", ".join(str(v) for v in arr[i:i + 12]))
            fc.write("};\n")
            fc.write("const size_t pet_sfx_%s_len = %d;\n\n" % (name, len(arr)))

    print("wrote %s and %s (total %d B Flash, 0 B SRAM)" % (OUT_H, OUT_C, total_bytes))


if __name__ == "__main__":
    main()
