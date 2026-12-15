#include "pcf85063.h"

#include "esp_log.h"
#include "i2c_bsp.h"

static const char *TAG = "pcf85063";

#define PCF85063_ADDR      0x51
#define PCF85063_REG_CTRL1 0x00
#define PCF85063_REG_SEC   0x04

static I2cMasterBus *s_bus;
static i2c_master_dev_handle_t s_dev;
static bool s_ready;

static uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

static uint8_t bin2bcd(uint8_t v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

/* Howard Hinnant 公历↔天数换算（纯整数，不依赖时区环境变量） */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (unsigned)(m + (m > 2 ? -3 : 9)) + 2) / 5 + (unsigned)d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *out_y, int *out_m, int *out_d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    *out_y = y;
    *out_m = (int)m;
    *out_d = (int)d;
}

bool pcf85063_init(I2cMasterBus *bus)
{
    if (!bus) {
        return false;
    }
    s_bus = bus;

    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.scl_speed_hz = 400000;
    cfg.device_address = PCF85063_ADDR;

    if (i2c_master_bus_add_device(bus->Get_I2cBusHandle(), &cfg, &s_dev) != ESP_OK) {
        ESP_LOGW(TAG, "i2c add device failed");
        return false;
    }

    uint8_t ctrl1 = 0;
    if (s_bus->i2c_read_buff(s_dev, PCF85063_REG_CTRL1, &ctrl1, 1) != ESP_OK) {
        ESP_LOGW(TAG, "PCF85063 not found at 0x%02X", PCF85063_ADDR);
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return false;
    }

    /* 确保 24 小时制（bit1=0）且时钟运行（STOP bit5=0） */
    uint8_t want = ctrl1 & (uint8_t)~((1u << 5) | (1u << 1));
    if (want != ctrl1) {
        s_bus->i2c_write_buff(s_dev, PCF85063_REG_CTRL1, &want, 1);
    }

    s_ready = true;
    int64_t ep = 0;
    if (pcf85063_get_epoch(&ep)) {
        ESP_LOGI(TAG, "RTC ready, epoch=%lld", (long long)ep);
    } else {
        ESP_LOGI(TAG, "RTC ready (unsynced, waiting for host epoch)");
    }
    return true;
}

bool pcf85063_ready(void)
{
    return s_ready;
}

bool pcf85063_get_epoch(int64_t *out_epoch)
{
    uint8_t raw[7];

    if (!s_ready || !out_epoch) {
        return false;
    }
    if (s_bus->i2c_read_buff(s_dev, PCF85063_REG_SEC, raw, sizeof(raw)) != ESP_OK) {
        return false;
    }
    /* bit7 为 OS（Oscillator Stop）标志，置位表示掉电后尚未对时 */
    if (raw[0] & 0x80) {
        return false;
    }

    int sec = bcd2bin(raw[0] & 0x7F);
    int min = bcd2bin(raw[1] & 0x7F);
    int hour = bcd2bin(raw[2] & 0x3F);
    int day = bcd2bin(raw[3] & 0x3F);
    int month = bcd2bin(raw[5] & 0x1F);
    int year = 2000 + bcd2bin(raw[6]);

    if (year < 2024 || year > 2099 || month < 1 || month > 12 ||
        day < 1 || day > 31 || hour > 23 || min > 59 || sec > 59) {
        return false;
    }

    int64_t days = days_from_civil(year, month, day);
    *out_epoch = days * 86400LL + hour * 3600LL + min * 60LL + sec;
    return true;
}

bool pcf85063_set_epoch(int64_t epoch)
{
    if (!s_ready || epoch < 1704067200LL) { /* 2024-01-01 */
        return false;
    }

    int64_t days = epoch / 86400LL;
    int64_t rem = epoch % 86400LL;
    if (rem < 0) {
        rem += 86400LL;
        days -= 1;
    }

    int y, m, d;
    civil_from_days(days, &y, &m, &d);
    if (y < 2000 || y > 2099) {
        return false;
    }

    int hour = (int)(rem / 3600LL);
    int min = (int)((rem % 3600LL) / 60LL);
    int sec = (int)(rem % 60LL);
    int wday = (int)((days + 4) % 7); /* 1970-01-01 为周四(4) */
    if (wday < 0) {
        wday += 7;
    }

    uint8_t raw[7];
    raw[0] = bin2bcd((uint8_t)sec) & 0x7F; /* 清 OS 位 */
    raw[1] = bin2bcd((uint8_t)min);
    raw[2] = bin2bcd((uint8_t)hour);
    raw[3] = bin2bcd((uint8_t)d);
    raw[4] = (uint8_t)wday;
    raw[5] = bin2bcd((uint8_t)m);
    raw[6] = bin2bcd((uint8_t)(y - 2000));

    return s_bus->i2c_write_buff(s_dev, PCF85063_REG_SEC, raw, sizeof(raw)) == ESP_OK;
}
