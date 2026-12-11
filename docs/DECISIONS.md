# 决策记录

每条记录：结论 / 理由 / 被否决的选项 / 依据。日期均为 2026-12-11。

## D1 屏幕布局：三段式

- **结论**：顶栏 48px + 桌宠区 208px + 底部四态计数 200px，桌宠 192×208 居中 1:1 不缩放。
- **理由**：桌宠区与文本区物理隔离，局部刷新边界最清晰。
- **否决**：左右分栏（桌宠偏一侧，视觉重心不稳）；环绕式（四角各自成脏区，刷新块数最多）。
- **依据**：用户裁决。

## D2 刷新策略：分区整块重绘

- **结论**：桌宠区每帧整块推送 192×208（双缓冲 2×79,872B 常驻 RAM）；文本区仅在状态变化时整块重绘。
- **理由**：实现简单、无残影。QSPI 40MHz 四线整块写约数毫秒。
- **否决**：脏矩形（需额外 diff 与裁剪，半透明边缘易残影）；文本区也走脏矩形（文本区小，收益有限）。
- **依据**：用户裁决；官方例程 `esp_lvgl_adapter` 已用 `buffer_height=100` 的部分缓冲打通局部刷新。

## D3 串口链路：921600 名义 + 块级 ACK

- **结论**：主机按 921600 打开 COM；设备侧调大 `usb_serial_jtag` 驱动 RX 缓冲；帧数据分块下发，逐块 CRC-32 + ACK/NACK。
- **理由**：ESP32-C6 **无 USB-OTG**，TinyUSB 不可用，CDC 来自片上 USB Serial/JTAG 控制器——波特率是名义值，不决定吞吐。真正决定 4.4MB 图集下发速度的是驱动缓冲、主机写块大小与流控。块级流控让图集可中断、可续传。
- **否决**：115200（吞吐不受波特率限制，徒增保守）；2M 无 ACK（丢字节只能整只图集重传）。
- **依据**：用户裁决；Espressif issue #11908、ESP-FAQ。

## D4 渲染栈：LVGL V9 + 子集 CJK 字库

- **结论**：沿用官方 `DisplayPort`/CO5300 驱动，LVGL 用小尺寸部分缓冲做局部刷新，文本与布局由 LVGL 提供；Flash 放子集中文字库。
- **理由**：官方 `09_LVGL_V9_Test` 已打通部分缓冲局部刷新与偶数对齐 rounder；标签含中文，LVGL 直接渲染最省事。
- **否决**：裸驱动 + ASCII 点阵字体（中文标签要主机转位图，协议复杂度上升）；裸驱动 + 内置 CJK（字库占 Flash 大、排版要自己写）。
- **依据**：用户裁决。**待定**：字库字形范围（固定常用字集 vs 主机下发），见 PRD §7。

## D5 图集存储：Flash 数据分区，只存当前一只

- **结论**：16MB Flash 中划出 `pet` 数据分区存一只桌宠的 RGB565 图集（约 4.34MB），换桌宠由主机重新下发。
- **理由**：17 只全存约 75MB 装不下；设备无法解码 GIF/WebP，必须主机转码。
- **否决**：SD 卡存多只——**硬件互斥**：SD 的 `MOSI/MISO/CLK = GPIO1/2/0` 与屏幕 QSPI 的 `DATA0/DATA1/PCLK` 同脚，屏幕点亮期间用不了 SD 卡。
- **依据**：ESP-IDF 与 Arduino 两套例程的 `user_config.h` 一致。

## D6 工具链：ESP-IDF v5.5.2，装在 `D:\Project\0-tools`

- **结论**：git 克隆 v5.5.2 到 `D:\Project\0-tools\esp-idf-v5.5.2`，`IDF_TOOLS_PATH=D:\Project\0-tools\tools`，目标 `esp32c6`。
- **理由**：微雪文档要求 V5.5.2；例程 `sdkconfig.defaults` 头部标注由 5.5.2 生成。用户指定安装路径。
- **否决**：EIM 离线安装器（GUI，无法无人值守）；v5.5.3（例程目录名如此，但文档与 sdkconfig 证据指向 5.5.2）。若编译受阻可改用 v5.5.3。
- **依据**：微雪 ESP-IDF 页、用户指示。

## D7 驱动来源：基于官方例程改

- **结论**：抄官方 `port_bsp`（DisplayPort/CO5300、I2C）、`pmicpower`（AXP2101）、`app_bsp`（LVGL 适配）到本仓库并标注出处；面板走 `esp_lcd_sh8601` 组件 + CO5300 兼容初始化序列。
- **理由**：任务书要求优先基于官方例程；例程已验证 QSPI 40MHz、ALDO3 复位、触摸 CST9217 驱动。
- **否决**：从零写驱动。
- **依据**：Gitee `waveshare/ESP32-C6-Touch-AMOLED-2.16`。

## D8 引脚：以 Arduino 例程为准

- **结论**：`LCD_CS=GPIO15`、`TP_INT=GPIO5`、`TP_RST=GPIO11`。
- **理由**：Arduino `09_LVGL_V9_Test/user_config.h` 与 ESP-IDF 例程 `DisplayPort` 默认参数一致。
- **否决**：ESP-IDF 例程 `main/user_config.h` 的 `CS=5 / INT=15`——该文件未被 `main.cpp` 引用，是错值。
- **依据**：两套例程源码比对。

## D9 防烧屏：多层措施

- **结论**：纯黑背景 + 像素位移（每 60s，25 位置循环）+ 空闲降亮（5min）+ 空闲熄屏（30min）+ 断连保护（30s 降亮 / 5min 熄屏）+ 亮屏时长计数。
- **理由**：设备 7×24 常亮且桌宠与计数区长时间静止，仅调亮度不足以抵消固定像素的累计老化。像素位移与局部刷新架构兼容——位移时做一次全屏重绘（分 5 次 96KB 局部缓冲，约 25–30ms）。
- **否决**：只做亮度自适应。
- **依据**：用户提出并确认。

## D10 验证方式：桌面无头渲染器 + 真机

- **结论**：`sim/` 用同一份 `firmware/components/pet_ui/` 代码在 Windows 上把 480×480 渲染到内存缓冲并导出 PNG。
- **理由**：LVGL 是纯软件库，UI 层与硬件无关；使用者是软件开发者，看图比接板子快。
- **否决**：只靠真机；Wokwi（C6 无 USB-OTG 且不支持 CO5300 QSPI 面板）。
- **限制**：模拟器验证不了刷屏时序、QSPI 吞吐、USB CDC 协议、Flash 分区、内存占用、触摸坐标——这些必须真机验证。

## D11 LVGL 版本与颜色格式：9.6 + RGB565_SWAPPED

- **结论**：跟随官方例程的 `lvgl/lvgl: ^9.5.0`，实际解析到 **9.6.0~1**；显示格式用
  `CONFIG_LV_COLOR_FORMAT_RGB565_SWAPPED=y`，图集帧按 `LV_COLOR_FORMAT_RGB565_SWAPPED` 直接贴图。
- **理由**：官方例程 `sdkconfig.defaults` 里的 `LV_COLOR_16_SWAP`、`LV_COLOR_SCREEN_TRANSP` 在 9.6
  已不是有效 Kconfig 符号（构建时报警告并被忽略），照抄会让面板红蓝反色。9.6 的正确做法是把显示格式
  选成 Big-endian；图集帧用同一格式可避免逐像素转换。
- **否决**：继续用 `LV_COLOR_16_SWAP`（9.6 中仅是 v8 兼容 shim）；锁定 LVGL 9.5（官方清单本身就是 `^9.5.0`，
  锁版本等于偏离官方配置）。
- **依据**：LVGL 9.6 `Kconfig` 的 `LV_COLOR_FORMAT_DEFAULT` 选项；`src/core/lv_refr.c` 中的弃用警告。

## D12 官方例程在 ESP-IDF 5.5.2 下需要的三处构建修正

- **结论**：
  1. `app_bsp` 补 `esp_timer` 依赖（`lvgl_bsp.cpp` 引用 `esp_timer.h`）。
  2. `port_bsp` 把 `driver` / `esp_lcd` / `esp_lcd_sh8601` / `esp_lcd_touch_cst9217` 从 `PRIV_REQUIRES`
     改为 `REQUIRES`——`display_bsp.h` 是公共头文件且直接 include 了它们。
  3. `app_bsp` 把 `port_bsp` / `lvgl__lvgl` 改为 `REQUIRES`——`lvgl_bsp.h` 同理。
- **理由**：ESP-IDF 的 `PRIV_REQUIRES` 不向上传递包含路径；公共头文件 include 的依赖必须声明为公共依赖。
  官方例程在旧版本下能过，5.5.2 下会报 `No such file or directory`。
- **依据**：三次构建失败的实际报错。

## D13 中文字形：主机按需下发

- **结论**：设备不内置中文字库。实现一个自定义 `lv_font_t`：ASCII/数字回退到内置 Montserrat 24，
  中文字形由主机经 `glyph.req` → `glyph.begin/chunk/commit` 下发到 RAM 缓存（32 个 × 24×24 A8）。
  设备启动时与每次收到状态帧后，扫描标签与固定文案，缺字就发 `glyph.req`。
- **理由**：标签内容由主机决定（应用名、工作区名），任何固定子集都可能缺字；按需下发只传用到的字形。
- **否决**：设备内置子集 CJK 字库（缺字风险）；内置全量 GB2312（占 Flash 大且仍可能缺字）；
  主机把整行文本转位图下发（丢字形复用、流量大）。
- **依据**：用户裁决；LVGL 9.6 的 `lv_font_t` 回调接口。
- **踩坑**：`get_glyph_bitmap` 必须同时支持两条路径——`req_raw_bitmap=1` 时返回裸 A8 指针，
  否则把位图写入 `draw_buf` 并返回 `draw_buf`；同时 `font.static_bitmap` 要置 1 才能走 SW 渲染的快速路径。
  只实现裸指针会在渲染时段错误（预览器已复现并修正）。

## D14 SRAM 预算收紧

- **结论**：字形缓存上限 32 个（18KB）；LVGL 绘制缓冲由 100 行降为 60 行（96KB → 57.6KB）。
- **理由**：加入字形缓存后链接器报 `region 'sram_seg' overflowed by 4400 bytes`。
- **代价**：整屏重绘的分块数由 5 次增至 8 次。
- **依据**：链接器实际报错；`app_bsp/lvgl_bsp.cpp` 的 `buffer_height`。

