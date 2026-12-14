#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""核对 PROTOCOL.md 与两端代码是否一致：消息类型、错误码、字段名。

文档和代码各改各的很容易漂移，这个脚本把三处（文档 / 固件 pet_link.c / 主机 pet_smoke.py）
抽出来比对，差异直接列出来。

    python tools/check_protocol.py

类型与错误码不一致时以非 0 退出；字段名只作提示（文档示例里会有对端字段）。
"""

import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
DOC = os.path.join(ROOT, "docs", "PROTOCOL.md")
DEVICE = os.path.join(ROOT, "firmware", "components", "pet_link", "pet_link.c")
HOST = os.path.join(ROOT, "tools", "pet_smoke.py")

TYPE_RE = r"[a-z][a-z0-9.]*"
TYPE_ACCESS = r'(?:\.get\(\s*"type"\s*\)|\[\s*"type"\s*\])'


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def doc_types(text):
    """类型来自三处：JSON 示例、消息表（首列 + 行内含 "type"）、小节标题"""
    found = set(re.findall(r'"type":"(%s)"' % TYPE_RE, text))
    for line in text.splitlines():
        if line.startswith("###"):
            found |= set(re.findall(r"\b(%s)\b" % TYPE_RE, line))
            continue
        if not line.startswith("|"):
            continue
        m = re.match(r"^\|\s*`(%s)`\s*\|" % TYPE_RE, line)
        if m and '"type"' in line:
            found.add(m.group(1))
    return found


def doc_reasons(text):
    """err.reason 取自 "`err.reason` 取值：" 那一行；nack.reason 取自 nack 所在行"""
    err, nack = set(), set()
    for line in text.splitlines():
        if line.startswith("`err.reason`"):
            err |= set(re.findall(r"`([a-z]+)`", line))
        elif line.startswith("| `nack`"):
            nack |= {n for n in re.findall(r"`([a-z]+)`", line)
                     if n not in ("nack", "reason")}
    return err, nack


def doc_fields(text):
    return set(re.findall(r'"([a-z_]+)":', text))


def device_types(text):
    accepted = set(re.findall(r'strcmp\(type_str,\s*"([^"]+)"\)', text))
    sent = set(re.findall(r'\\"type\\":\\"(%s)\\"' % TYPE_RE, text))
    return accepted, sent


def device_reasons(text):
    err, nack = set(), set()
    for call in re.findall(r"send_err\(([^;]*?)\);", text, re.S):
        err |= set(re.findall(r'"([a-z]+)"', call))
    for call in re.findall(r"send_nack\(([^;]*?)\);", text, re.S):
        nack |= set(re.findall(r'"([a-z]+)"', call))
    return err, nack


def device_fields(text):
    fields = set(re.findall(r'\\"([a-z_]+)\\":', text))
    fields |= set(re.findall(r'GetObjectItemCaseSensitive\(\w+,\s*"([a-z_]+)"\)',
                             text))
    fields |= set(re.findall(r'json_[ui]\d+\(\w+,\s*"([a-z_]+)"\)', text))
    return fields


def host_types(text):
    """主机侧类型：主动发送的字面量，以及按消息 type 字段分支处理的类型。

    分支判断只认左操作数是消息里的 type 字段（`msg.get("type")` / `msg["type"]`）
    或由它赋值的局部变量，否则 `name == "jumping"` 这类动作名比较会被误当成消息类型。
    """
    sent = set(re.findall(r'"type":\s*"(%s)"' % TYPE_RE, text))
    handled = set(re.findall(r'%s\s*==\s*"(%s)"' % (TYPE_ACCESS, TYPE_RE), text))
    for var in re.findall(r'(\w+)\s*=\s*\w+%s' % TYPE_ACCESS, text):
        handled |= set(re.findall(r'\b%s\s*==\s*"(%s)"' % (var, TYPE_RE), text))
    return sent, handled


def host_fields(text):
    return set(re.findall(r'"([a-z_]+)":', text))


def main():
    doc = read(DOC)
    dev = read(DEVICE)
    host = read(HOST)

    d_types = doc_types(doc)
    d_err, d_nack = doc_reasons(doc)
    d_fields = doc_fields(doc)

    dev_accept, dev_send = device_types(dev)
    dev_err, dev_nack = device_reasons(dev)
    dev_f = device_fields(dev)

    host_send, host_handle = host_types(host)
    host_f = host_fields(host)

    code_types = dev_accept | dev_send | host_send | host_handle
    problems = []

    print("消息类型：文档 %d，代码 %d" % (len(d_types), len(code_types)))
    for name in sorted(d_types - code_types):
        problems.append("文档有、代码没有的类型：%s" % name)
    for name in sorted(code_types - d_types):
        problems.append("代码有、文档没有的类型：%s" % name)

    print("err.reason：文档 %s" % sorted(d_err))
    print("            代码 %s" % sorted(dev_err))
    for name in sorted(d_err - dev_err):
        problems.append("文档有、固件不发的 err.reason：%s" % name)
    for name in sorted(dev_err - d_err):
        problems.append("固件发、文档没写的 err.reason：%s" % name)

    print("nack.reason：文档 %s" % sorted(d_nack))
    print("             代码 %s" % sorted(dev_nack))
    for name in sorted(d_nack - dev_nack):
        problems.append("文档有、固件不发的 nack.reason：%s" % name)
    for name in sorted(dev_nack - d_nack):
        problems.append("固件发、文档没写的 nack.reason：%s" % name)

    unknown = sorted(d_fields - dev_f - host_f)
    if unknown:
        print("提示：文档里的字段在两端代码中都没出现（可能是对端字段或已废弃）：%s"
              % ", ".join(unknown))

    if problems:
        print("\n发现 %d 处不一致：" % len(problems))
        for p in problems:
            print("  - %s" % p)
        return 1

    print("\n协议文档与两端代码一致")
    return 0


if __name__ == "__main__":
    sys.exit(main())
