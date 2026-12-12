# 原型：屏幕布局与预览方案

版本：v0.1（2026-12-11）　已裁决：三段式布局 + 分区整块重绘

## 1. 屏幕分区（480×480）

所有区域坐标取**偶数**——CO5300 要求写入区域按 2 像素对齐（官方例程用 rounder 回调实现）。

```
480×480
+--------------------------------------------+
| ● Qoder · 进行中        14:32  服务 3/3 ●  |  顶栏   y 0–47
+--------------------------------------------+
|                                            |
|            [ 桌宠 288×312 ]                |  桌宠区 y 56–367
|                                            |
+--------------------------------------------+
| [异常] [进行中] [待操作] [已结束]          |  计数区 y 376–479
| [ 0  ] [  2   ] [  3   ] [  5   ]          |
+--------------------------------------------+
```

| 区域 | x | y | w | h | 说明 |
|---|---|---|---|---|---|
| 顶栏 | 0 | 0 | 480 | 48 | `state` 内容变化或分钟跳变时重绘 |
| 状态点 | 20 | 20 | 8 | 8 | 圆点，颜色跟随当前动作 |
| 顶栏标签 | 36 | 12 | 200 | 一行 | 主色白，超宽截断成省略号 |
| 时间 | 256 | 12 | 76 | 一行 | 右对齐，内置 `noto_24`；没有 `epoch` 时隐藏 |
| 服务计数 | 342 | 12 | 100 | 一行 | 右对齐，次级灰 |
| 健康点 | 452 | 20 | 8 | 8 | 绿/红，表示服务健康，与动作色无关 |
| 桌宠底板 | 8 | 52 | 464 | 320 | 圆角 24，底色 `#101010`（与转码合成底色绑定） |
| 桌宠区 | 96 | 56 | 288 | 312 | 动画每帧整块推送 |
| 计数区 | 0 | 376 | 480 | 104 | `state` 帧内容变化时整块重绘 |
| 背景 | — | — | — | — | 纯黑，其余区域不绘制 |

桌宠区居中：`(480-288)/2 = 96`，`y=56` 距顶栏 8px、距计数区 8px。

**配色**（iOS 深色系统色）：主色 `#FFFFFF`、次级 `#8E8E93`、异常 `#FF453A`、进行中 `#30D158`、
待操作 `#FFD60A`、卡片 `#1C1C1E`、底板 `#101010`。状态色只出现在状态点与计数标题上，
标签与数字用主色白，层次靠字重与灰度拉开。

**顶栏状态化**：左侧圆点跟随当前动作色（异常红 / 进行中绿 / 待操作黄 / 其余灰），断连时统一变灰；
右侧圆点表示**服务健康**（绿/红），不与动作色混用。

**桌宠显示尺寸是源帧的 1.5 倍**：源帧仍是主机下发的 192×208（RAM 占用不变），
屏上 288×312 由 LVGL 在绘制时按 `scale=384`（256 = 1.0）缩放得到，锚点设为左上角。
不要手动放大 image 对象尺寸——LVGL 会把源图在对象内居中，导致缩放后整体偏移。

## 2. 计数区四列

每列宽 120px：`x = 0 / 120 / 240 / 360`，每列内嵌一张圆角卡片（左右各内缩 6px，底色 `#1C1C1E`，圆角 20）。
卡片内容左对齐，内边距 14px。

| 列 | 标题 | 计数来源 | 标题颜色 |
|---|---|---|---|
| 1 | 异常 | `counts.error` | 红 |
| 2 | 进行中 | `counts.running` | 绿 |
| 3 | 待操作 | `counts.waiting` | 黄 |
| 4 | 已结束 | `counts.done` | 灰 |

标题用主机下发字形（24px），数字用内置 `noto_48`，颜色为主色白；
数字位数多了按可用宽度在 `noto_48` / `noto_32` / `noto_24` 之间降字号，三个字号按基线对齐。

**字体**：中文由主机用思源黑体 Medium 渲染成 24×24 A8 字形下发；拉丁与数字用
`tools/gen_fonts.py` 从同一套思源黑体转出的 LVGL 字体（`noto_24` 全 ASCII、`noto_32`/`noto_48` 仅数字），
所以中西文是同一个风格。

## 3. 状态 → 动作

| 主机四态 | 桌宠动作 | 触发条件 |
|---|---|---|
| error | `failed` | `counts.error > 0`（优先级最高） |
| running | `running` | `counts.running > 0` |
| waiting | `waiting` | `counts.waiting > 0` |
| 其余 | `idle` | 以上都不成立 |

动作切换时先清空桌宠区再绘制新动作首帧，避免残影。

## 4. 防烧屏叠加层

在上述静态布局之上叠加，详见 PRD §3 与 PROTOCOL §6：

| 措施 | 触发 | 表现 |
|---|---|---|
| 像素位移 | 每 60s | 整个界面平移 1–2px，25 个位置循环；位移时做一次全屏重绘 |
| 空闲降亮 | 5min 无状态变化 | 亮度降到 30% |
| 空闲熄屏 | 30min 无状态变化 | Display Off，触摸/按键/新状态唤醒 |
| 断连降亮 | 30s 无有效 `state` | 显示"未连接"，亮度 30% |
| 断连熄屏 | 5min 无有效 `state` | Display Off |

实现：`firmware/components/pet_guard/`，阈值就是 `pet_guard.h` 里的常量。亮度走
`DisplayPort::Set_Backlight`，熄屏走 `esp_lcd_panel_disp_on_off`，位移走 `pet_ui_set_offset`
（移动根容器后整屏重绘）。屏幕状态每次变化，设备发一条 `log`：`screen=active|dim|off on=<亮屏秒数>`。

## 5. 预览方案：桌面无头渲染器

LVGL 是纯软件 UI 库，UI 代码与硬件无关。同一份 UI 代码可以在 Windows 上编译，
把 480×480 画面渲染到内存缓冲后导出 PNG——**不用接板子、不用装 SDL**。

```
firmware/
├── components/
│   ├── port_bsp/    官方：CO5300 面板、I2C、触摸
│   ├── pmicpower/   官方：AXP2101 电源
│   ├── app_bsp/     官方：LVGL 适配（esp_lvgl_adapter）
│   ├── pet_ui/      本仓库：布局与文本（纯 LVGL，不含硬件头文件）
│   └── pet_link/    本仓库：协议解析、图集存储、动画调度
└── main/
sim/
├── CMakeLists.txt 桌面构建
├── main.cpp       无头渲染：LVGL → 480×480 内存缓冲 → PNG
├── lv_conf.h      LVGL 桌面配置
└── scenarios/     场景脚本：状态序列、动作切换
```

### 能验证

- 布局与坐标、字体与字形、文本截断
- 四态切换与动作帧序
- 脏区范围（可打印每次刷新的矩形）
- 像素位移后的画面（`out/05-shift.png`）
- 触摸命中：点桌宠区内 / 计数区 / 位移后的边界（4 项断言）
- 防烧屏状态机：位移 25 个位置、空闲 5min/30min、断连 30s/5min、唤醒（14 项断言）
- 像素级断言：桌宠帧确实画进显示区、断连时确实清空（同时验证 LVGL 静态池够用）
- 边界输入：超长标签截断、4/5 位计数、服务 255/255、缺字形收集（`out/06-boundary.png`）
- 顶栏时间：有 `epoch` 时显示、没有时隐藏（`pet_ui_set_time`）

### 不能验证（必须真机）

- CO5300 刷屏时序与 QSPI 吞吐
- USB CDC 协议收发与 CRC/ACK 流程
- Flash 分区读写与图集落盘
- 内存占用（PC 内存充裕，掩盖 SRAM 压力）
- 触摸坐标与镜像/旋转校正

### 约束

- `sim/out/` 下的预览图不入库（本仓库零素材）。
- 模拟器使用的桌宠帧由脚本临时生成占位图，不读取主机仓库素材。

## 6. 运行预览器

依赖：CMake、Ninja、MinGW-w64 gcc（均已装在 `D:\Project\0-tools`），LVGL 源码取自固件工程
`firmware/managed_components/lvgl__lvgl`（`idf.py build` 时由组件管理器拉取）。

**Git Bash**

```bash
cd /d/Project/ESP32-C6-Touch-AMOLED-Design/sim
/d/Project/0-tools/tools/tools/cmake/3.30.2/bin/cmake.exe -G Ninja \
  -DCMAKE_MAKE_PROGRAM=D:/Project/0-tools/tools/tools/ninja/1.12.1/ninja.exe \
  -DCMAKE_C_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/gcc.exe \
  -DCMAKE_CXX_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/g++.exe \
  -B build -S .
/d/Project/0-tools/tools/tools/cmake/3.30.2/bin/cmake.exe --build build
cd build && ./pet_sim.exe
```

**PowerShell**

```powershell
Set-Location D:\Project\ESP32-C6-Touch-AMOLED-Design\sim
& D:\Project\0-tools\tools\tools\cmake\3.30.2\bin\cmake.exe -G Ninja `
  -DCMAKE_MAKE_PROGRAM=D:/Project/0-tools/tools/tools/ninja/1.12.1/ninja.exe `
  -DCMAKE_C_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/gcc.exe `
  -DCMAKE_CXX_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/g++.exe `
  -B build -S .
& D:\Project\0-tools\tools\tools\cmake\3.30.2\bin\cmake.exe --build build
Set-Location build; .\pet_sim.exe
```

**CMD**

```cmd
cd /d D:\Project\ESP32-C6-Touch-AMOLED-Design\sim
D:\Project\0-tools\tools\tools\cmake\3.30.2\bin\cmake.exe -G Ninja -DCMAKE_MAKE_PROGRAM=D:/Project/0-tools/tools/tools/ninja/1.12.1/ninja.exe -DCMAKE_C_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/gcc.exe -DCMAKE_CXX_COMPILER=D:/Project/0-tools/mingw64/mingw64/bin/g++.exe -B build -S .
D:\Project\0-tools\tools\tools\cmake\3.30.2\bin\cmake.exe --build build
cd build && pet_sim.exe
```

输出：`out/01-running.png`、`out/02-error.png`、`out/03-waiting.png`、`out/04-disconnected.png`、
`out/05-shift.png`，并在终端打印每次刷新的脏矩形。末尾会跑触摸命中与防烧屏两组断言，
全部通过时打印 `failed checks: 0`，否则进程以非 0 退出。

### 预览真实中文

首次运行会用占位方块字形出图，并写出 `out/glyph_request.json`（预览需要的码点与字体基线）。
再用系统字体把它渲染成 `glyphs.bin`，第二次运行就是真实中文：

```bash
cd /d/Project/ESP32-C6-Touch-AMOLED-Design/sim/build
./pet_sim.exe                      # 占位字形 + 生成 out/glyph_request.json
python ../../tools/gen_glyphs.py   # 渲染 glyphs.bin（思源黑体 Medium）
./pet_sim.exe                      # 真实中文
```

`gen_glyphs.py` 默认用思源黑体 Medium，可用 `--font` / `--weight` 换字体与字重。

`gen_glyphs.py` 产出的字形位图与主机下发给设备的完全一致（A8、同一基线处理），
所以预览图里的中文就是设备上的中文。

原理说明：预览器链接的是 `firmware/components/pet_ui/pet_ui.c` 与 `pet_font/pet_font.c` 本身，
不是另写一份布局代码，所以预览图与真机走同一套坐标、样式与字形装载路径；
`lv_conf.h` 里 `LV_COLOR_FORMAT_RGB565_SWAPPED` 与固件一致，保证导出的颜色与真机字节序相同。

## 7. 触摸互动

屏幕对象接 `LV_EVENT_PRESSED`，其余对象全部不可点，命中测试按桌宠**显示区**
（`x 96..383 y 56..367`，随像素位移平移）判定：

| 落点 | 行为 |
|---|---|
| 桌宠显示区内 | 唤醒屏幕（若已降亮/熄屏）+ 播一次 `jumping`，图集里没有就播 `waving` |
| 其他区域 | 只唤醒屏幕 |

一次性动作播完自动回到状态决定的动作，不打断状态显示；没有图集时什么都不播。
触摸回调在 LVGL 任务里执行，所以只置标志，实际切动作由主循环消费。
