# 真机验收清单

板子到货后按顺序跑。每步写清**怎么操作 / 看什么 / 什么算过 / 不过看哪里**。
烧录与构建命令见 [README](../README.md)，协议细节见 [PROTOCOL.md](PROTOCOL.md)、
主机侧写法见 [HOST-INTEGRATION.md](HOST-INTEGRATION.md)。

> `idf.py monitor` 和主机桥**不能同时占用同一个 COM 口**。看日志和发数据要轮流来，
> 或者先开 monitor 观察启动，再关掉换主机脚本。

## 0. 准备

- USB 数据线（能传数据，不是只充电的线）、ESP-IDF v5.5.2、主机脚本依赖
  （`pyserial` / `numpy` / `Pillow` / `fonttools`）。
- 确认 `python tools/selftest.py` 与 `python tools/check_protocol.py` 在本机是绿的——
  主机侧的问题先在 PC 上排掉，别带到板子上。

## 1. 烧录与启动

```
idf.py -p COMx flash
```

- 卡在"等待上电同步中"：断电 → 按住 BOOT → 上电。
- 启动日志应依次出现 PMIC、面板（`DisplayPort`）、LVGL、`pet_atlas`、`pet_link`。
- **通过标准**：`pet_atlas` 打印 `no valid atlas in flash`（首次）或 `atlas loaded: pet=...`；
  `main` 打印 `link up, animation waiting for atlas`。
- 不过：看是不是分区表/Flash 型号不对（`sdkconfig` 里 16MB）、或面板初始化失败。

## 2. 链路握手

```
python tools\pet_smoke.py --port COMx --rounds 1
```

- **通过标准**：收到 `ready`，`font` 里 `size=24 / line_height=30 / base_line=7 / glyph_h_max=32`。
- 不过：`err(badversion)` 说明固件与脚本协议版本不一致；收不到任何东西先确认 COM 口与固件是否烧对。

## 3. P1 最小链路（状态帧 → 屏幕文本）

- 脚本会轮发四个状态；屏幕应出现标签、服务计数、四态计数，时间显示在顶栏。
- **通过标准**：文本完整、无缺字；断连时标签变"未连接"、服务显示 `--/--`。
- 不过：中文缺字看第 5 步；颜色不对（红蓝反）看第 10 步。

## 4. P2/P3 图集下发与本地动画

```
python tools\make_atlas.py --pet-dir <主机桌宠目录>
python tools\pet_smoke.py --port COMx --atlas-file tools\out\<pet>
```

- **通过标准**：`commit` 回到 `ready` 且 `pet` / `atlas_crc` 与本地一致；屏幕出现桌宠并循环播放。
- 记录**上传耗时**（4.4MB）与是否有 `nack`——这是 USB CDC 吞吐与流控的第一手数据。
- 不过：`err(badfield)` 多半是分块规则（4096 对齐/覆盖整扇区）或帧尺寸不是 192×208；
  `err(crc)` 是整只 CRC 不对，重传即可；`nack(flash)` 连续出现要怀疑 Flash 分区。

## 5. 字形

- 状态帧带新汉字时设备会发 `glyph.req`，脚本应答后屏幕中文应完整。
- **通过标准**：无缺字、**字形顶部没有被裁**（放大看笔画齐全）、中西文风格一致。
- 不过：顶部被裁说明画布高度没按最高墨迹取（见 HOST-INTEGRATION §5）；
  一直缺字看 `glyph.req` 是否被应答、`glyph.begin` 是否超过单行 4096 字节。

## 6. P4 四态切换

- 四个状态轮发：`error>0` → `failed`（红），否则 `running`（绿）、`waiting`（黄），全 0 → `idle`（灰）。
- **通过标准**：动作与顶栏状态点颜色一致；切换时先清空再画首帧，**没有残影**。
- 不过：残影看 `pet_anim` 的清空回调与 LVGL 局部刷新边界。

## 7. P5 触摸

- 点桌宠显示区应播一次 `jumping`（图集里没有就 `waving`），播完回到状态动作；点别处只唤醒屏幕。
- **通过标准**：命中区域与看到的桌宠一致（含像素位移与布局轮换后的位置）。
- 不过：坐标偏移/镜像不对，改 `DisplayPort_TouchInit` 里的 `swap_xy` / `mirror_x` / `mirror_y`
  （官方例程是 `swap_xy=1, mirror_y=1`），改完重新烧录。

## 8. 防烧屏

- 阈值在 `firmware/components/pet_guard/include/pet_guard.h`；验收时可临时改小
  （如像素位移 60s→5s、布局轮换 60s→10s、空闲 5min→20s、30min→60s、断连 30s→5s、5min→20s），
  烧录后观察：顶栏整条滚动（状态点、标签、时间、面板点、电池一起循环，不压到桌宠底板）、
  布局轮换（桌宠区与四张状态卡每分钟整块换位置：桌宠上 → 卡片上 → 桌宠左 → 卡片左，
  不出屏、不互相压住、无残影）、像素位移（整屏平移 1–2px，无残影）、
  降亮到 30%、熄屏、触摸/新状态唤醒。
- 换了布局后点桌宠，命中区要跟着走（点在桌宠新位置触发、点卡片不触发）。
- 设备每次屏幕状态变化会发 `log`：`screen=active|dim|off on=<亮屏秒数>`，用它确认状态机。
- **验收完把阈值改回去重新烧录**。

## 9. 资源与性能

**堆需求清单**（当前估算，约 105KB；DIRAM 剩 144,912B）：

| 项 | 字节 | 来源 |
|---|---|---|
| LVGL 任务栈 | 20,480 | `Lvgl_PortInit` 的 `task_stack_size` |
| 绘制缓冲 480×60×2 | 57,600 | `lvgl_bsp.cpp` 的 `buffer_height` |
| USB Serial/JTAG 驱动 | 9,216 | `pet_link` 的 RX 8192 + TX 1024 |
| 主任务栈 | 3,584 | `CONFIG_ESP_MAIN_TASK_STACK_SIZE` |
| FreeRTOS idle/timer 任务栈 | ~4,096 | 系统默认 |
| LVGL 适配器、cJSON、esp_timer 等 | ~10,000 | 估算 |

- **堆**：`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` 在启动后与跑一段动画后各打印一次，
  和上表对照。**这是当前最大的未知数**。
- **帧耗时**：LVGL 代码现在从 Flash 执行（`CONFIG_LV_ATTRIBUTE_FAST_MEM_USE_IRAM` 已关，
  为了给堆腾空间），实测 1.5× 缩放 + 局部刷新的单帧耗时；动画明显卡顿就要考虑回退这一项
  （改用帧缓冲 mmap 或单缓冲方案腾 SRAM，见 D20 被否决项）。
- **Flash / DIRAM**：`idf.py size` 对照基线（应用 720KB、DIRAM 剩约 145KB）。
- **兜底开关**（堆不够时按这个顺序调）：
  1. LVGL 任务栈 20KB → 12KB（省 8KB）——`app_bsp/lvgl_bsp.cpp` 的 `task_stack_size`；
  2. 绘制缓冲 60 行 → 40 行（省 19.2KB，整屏重绘分块数增加）——同文件的 `buffer_height`；
  3. 还不够再考虑帧缓冲 mmap / 单缓冲（省 79,872–159,744B，但要改渲染架构）。

## 10. 风险项复核

| 项 | 怎么确认 | 不对时改哪里 |
|---|---|---|
| 颜色（红蓝反） | 预览图与真机对比 | `CONFIG_LV_COLOR_FORMAT_RGB565_SWAPPED`（D11） |
| 屏幕方向/镜像 | 文字是否正向 | 面板 `Set_Rotation` / 触摸 `swap_xy`、`mirror_*` |
| 触摸坐标 | 点桌宠四角 | 同上 |
| 背光与熄屏 | 降亮/熄屏是否生效 | `DisplayPort::Set_Backlight`、`esp_lcd_panel_disp_on_off` |
| 屏幕方向（四向手动，已放弃自动旋转） | 菜单点 `ROT` 逐档转 90°：画面正不正、能否从屏幕顶端下拉面板、点四角时宠物在哪个角跳 | MADCTL 与触摸两张实测表在 `display_bsp.cpp` 的 `Set_Rotation`（`kMadctl` / `kTouch`）；换向后的整屏重绘在 `main.cpp` 的 `do_menu_act` |
| 堆占用 | 第 9 步 | 任务栈、绘制缓冲行数 |
| 帧率 | 第 9 步 | IRAM 开关、帧缓冲方案 |

## 11. 收尾

- 恢复第 8 步临时改小的阈值，重新烧录最终固件。
- 把实测数据（上传耗时、堆剩余、帧耗时、触摸是否需要校正）补进
  [DECISIONS.md](DECISIONS.md) 对应条目的"待真机确认"里。
