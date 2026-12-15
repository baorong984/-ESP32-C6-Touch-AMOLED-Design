#ifndef USER_CONFIG_H
#define USER_CONFIG_H

// 引脚取值以 Arduino 例程 09_LVGL_V9_Test/user_config.h 为准。
// ESP-IDF 例程 main/user_config.h 里的 CS=5 / INT=15 是错值，未被 main.cpp 引用。

#define BSP_I2C_NUM             (I2C_NUM_0)
#define BSP_LCD_SPI_NUM         (SPI2_HOST)

#define BSP_I2C_SCL             (GPIO_NUM_7)
#define BSP_I2C_SDA             (GPIO_NUM_8)

#define BSP_LCD_H_RES           (480)
#define BSP_LCD_V_RES           (480)
#define BSP_LCD_CS              (GPIO_NUM_15)
#define BSP_LCD_PCLK            (GPIO_NUM_0)
#define BSP_LCD_DATA0           (GPIO_NUM_1)
#define BSP_LCD_DATA1           (GPIO_NUM_2)
#define BSP_LCD_DATA2           (GPIO_NUM_3)
#define BSP_LCD_DATA3           (GPIO_NUM_4)
#define BSP_LCD_BITS_PER_PIXEL  (16)

#define BSP_LCD_TOUCH_RST       (GPIO_NUM_11)
#define BSP_LCD_TOUCH_INT       (GPIO_NUM_5)

// BOOT 键（低电平有效，内部上拉）。PWR 键走 AXP2101 PEK，不占 GPIO。
#define BSP_BUTTON_BOOT         (GPIO_NUM_9)

// I2S 音频（ES8311 DAC，仅 TX 单工；无独立 PA 脚）
#define BSP_I2S_MCLK            (GPIO_NUM_19)
#define BSP_I2S_BCLK            (GPIO_NUM_20)
#define BSP_I2S_WS              (GPIO_NUM_22)
#define BSP_I2S_DOUT            (GPIO_NUM_23)

// SD 卡与屏幕 QSPI 共用 GPIO0/1/2，屏幕点亮期间不可用，本工程不使用。
#define BSP_SD_MOSI             (GPIO_NUM_1)
#define BSP_SD_MISO             (GPIO_NUM_2)
#define BSP_SD_CLK              (GPIO_NUM_0)
#define BSP_SD_CS               (GPIO_NUM_6)

#endif // USER_CONFIG_H
