# ESP32-C6-Touch-AMOLED-2.16 桌宠状态牌

USB 线连 Windows 主机，接收主机推送的 AI Agent 会话状态，在 480×480 AMOLED 上显示
「桌宠动画 + 服务状态 + 会话计数」，会话四态变化时切换桌宠动作。

本仓库只实现**设备端**。主机侧串口桥与素材转码在 `AI-WORKFOLOW-HARNESS` 仓库；
本仓库不存放任何图片/桌宠素材，换桌宠由主机重新下发。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/PRD.md](docs/PRD.md) | 目标、范围、硬件事实、交付阶段、开放项 |
| [docs/PROTOCOL.md](docs/PROTOCOL.md) | 主机↔设备协议 v1 |
| [docs/HOST-INTEGRATION.md](docs/HOST-INTEGRATION.md) | 主机侧桥接怎么接、踩过哪些坑 |
| [docs/PROTOTYPE.md](docs/PROTOTYPE.md) | 屏幕布局原型、桌面预览器 |
| [docs/DECISIONS.md](docs/DECISIONS.md) | 决策记录与被否决项 |
| [docs/BRINGUP.md](docs/BRINGUP.md) | 板子到货后的验收清单 |
| [docs/ATLAS-RESUME.md](docs/ATLAS-RESUME.md) | 图集断点续传设计（暂未实现） |

## 目录

```
firmware/     ESP-IDF 工程（基于微雪官方例程改 CO5300 驱动）
  components/
    port_bsp/   官方：CO5300 面板、I2C、触摸
    pmicpower/  官方：AXP2101 电源
    app_bsp/    官方：LVGL 适配
    pet_ui/     布局与文本（纯 LVGL）
    pet_link/   协议解析
    pet_atlas/  图集 Flash 存储
    pet_font/   主机下发字形缓存 + 自定义字体
    pet_anim/   动画调度
    pet_guard/  防烧屏：像素位移、空闲降亮/熄屏、断连保护
sim/          桌面无头预览器（同一份 pet_ui 代码，导出 PNG）
tools/        图集转码、字体生成、真机冒烟、协议检查与假设备联调
docs/         设计与协议文档
```

## 构建

工具链：ESP-IDF v5.5.2，装在 `D:\Project\0-tools`。

**CMD**

```cmd
cd /d D:\Project\ESP32-C6-Touch-AMOLED-Design\firmware
set IDF_TOOLS_PATH=D:\Project\0-tools\tools
call D:\Project\0-tools\esp-idf-v5.5.2\export.bat
idf.py build
```

**PowerShell**

```powershell
Set-Location D:\Project\ESP32-C6-Touch-AMOLED-Design\firmware
$env:IDF_TOOLS_PATH = 'D:\Project\0-tools\tools'
& D:\Project\0-tools\esp-idf-v5.5.2\export.ps1
idf.py build
```

**Git Bash**（`install.bat` 会拒绝 Git Bash 环境，需借道 CMD）

```bash
cd /d/Project/ESP32-C6-Touch-AMOLED-Design/firmware
cmd.exe //c "set MSYSTEM=&& set IDF_TOOLS_PATH=D:\Project\0-tools\tools&& call D:\Project\0-tools\esp-idf-v5.5.2\export.bat && idf.py build"
```

## 烧录

```cmd
idf.py -p COMx flash monitor
```

- 卡在「等待上电同步中」时：断电 → 按住 BOOT → 上电。
- 整片擦除（Flash Download Tool 的 ERASE）会**连同 `pet` 图集分区一起清掉**，换桌宠需重新下发。

## 真机冒烟测试

`tools/pet_smoke.py` 不依赖主机仓库的正式桥接，用合成数据直接验证设备端：发状态帧、
下发合成图集、应答设备的字形请求（用系统字体现场渲染中文）。

```cmd
python tools\pet_smoke.py --port COM5 --atlas
```

依赖：`pyserial`、`numpy`、`Pillow`。图集是程序生成的色块，不含任何真实桌宠素材。

### 下发真实桌宠

设备不能解码 WebP/GIF，换桌宠要先在主机侧转码成 RGB565 图集：

```cmd
python tools\make_atlas.py --pet-dir D:\Project\AI-WORKFOLOW-HARNESS\apps\electron\pet\assets\bamboo
python tools\pet_smoke.py --port COM5 --atlas-file tools\out\bamboo
```

转码产物落在 `tools/out/`（已 gitignore，本仓库保持零素材）。精灵图各行对应哪个动作
随桌宠而异，脚本按 `previews/*.gif` 的内容自动匹配行序，不写死顺序。

## 预览器

不接板子看布局与状态切换，见 [docs/PROTOTYPE.md §6](docs/PROTOTYPE.md)。

## 一键回归

```cmd
python tools\check_all.py
```

依次跑协议一致性检查（文档 ↔ 固件 ↔ 主机脚本）、主机脚本与假设备的全流程联调、
模拟器断言；任一项失败以非 0 退出。板子到货后的验收步骤见 [docs/BRINGUP.md](docs/BRINGUP.md)。

## 字体

中文字形由主机按需下发，默认用思源黑体 Medium 渲染；拉丁与数字是固件内置的 LVGL 字体，
由同一套思源黑体转出，中西文风格统一：

```cmd
python tools\gen_fonts.py
```

依赖：`fonttools`、`lv_font_conv`（`npm install lv_font_conv`）。产物
`firmware/components/pet_font/noto_24.c` / `noto_32.c` / `noto_48.c` 已入库，
重新生成会覆盖它们；字体授权见同目录的 `NOTO-ATTRIBUTION.txt`（SIL OFL 1.1）。
