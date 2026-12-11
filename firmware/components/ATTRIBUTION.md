# 第三方组件来源

以下组件直接取自微雪官方示例仓库，未做功能改动（仅修正了构建依赖声明，见 docs/DECISIONS.md D12）：

来源：<https://gitee.com/waveshare/ESP32-C6-Touch-AMOLED-2.16>
路径：`02_Example/ESP-IDF-v5.5.3/09_LVGL_V9_Test/components/`

| 本仓库路径 | 上游路径 | 说明 |
|---|---|---|
| `port_bsp/` | `port_bsp/` | CO5300 面板（`esp_lcd_sh8601` + QSPI）、I2C、CST9220 触摸 |
| `pmicpower/` | `pmicpower/` | AXP2101 电源管理（XPowers 库） |
| `app_bsp/` | `app_bsp/` | LVGL 适配（`esp_lvgl_adapter`） |

上游仓库未在本次拷贝中附带许可证文件，使用时请遵循其原始许可条款。

本仓库自研组件：`pet_ui/`、`pet_link/`、`pet_atlas/`、`pet_anim/`。
