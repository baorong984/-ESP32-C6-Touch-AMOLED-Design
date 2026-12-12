#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一键回归：协议一致性 + 主机↔假设备联调 + 模拟器断言。

    python tools/check_all.py

任一项失败以非 0 退出。模拟器没构建时该项记为"跳过"并提示构建命令，不算失败。
"""

import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     ".."))
TOOLS = os.path.join(ROOT, "tools")
SIM_DIR = os.path.join(ROOT, "sim", "build")
SIM_EXE = os.path.join(SIM_DIR, "pet_sim.exe")


def run(title, cmd, cwd=None):
    print("\n=== %s ===" % title)
    return subprocess.run(cmd, cwd=cwd).returncode


def main():
    results = []

    results.append(("协议一致性", run(
        "协议一致性（文档 / 固件 / 主机脚本）",
        [sys.executable, os.path.join(TOOLS, "check_protocol.py")])))

    results.append(("主机联调", run(
        "主机脚本与假设备全流程",
        [sys.executable, os.path.join(TOOLS, "selftest.py")])))

    if os.path.exists(SIM_EXE):
        results.append(("模拟器断言", run("模拟器断言", [SIM_EXE], cwd=SIM_DIR)))
    else:
        print("\n=== 模拟器断言 ===")
        print("  跳过：%s 不存在，先按 docs/PROTOTYPE.md §6 构建" % SIM_EXE)

    print("\n=== 汇总 ===")
    failed = 0
    for name, code in results:
        print("  %-8s %s" % (name, "通过" if code == 0 else "失败"))
        failed += 1 if code else 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
