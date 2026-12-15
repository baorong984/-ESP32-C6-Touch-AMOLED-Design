#include "pet_audio.h"

#include <math.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bsp.h"

static const char *TAG = "pet_audio";

#define ES8311_ADDR      0x18
#define AUDIO_SAMPLE_HZ  16000
#define AUDIO_CHUNK_FRM  128 /* 每块 128 立体声帧 = 512 字节栈缓冲 */

static I2cMasterBus *s_bus;
static i2c_master_dev_handle_t s_dev;
static i2s_chan_handle_t s_tx;
static TaskHandle_t s_task;
static bool s_ready;
static volatile bool s_muted;
static volatile uint8_t s_vol = 70;

static esp_err_t es_write(uint8_t reg, uint8_t val)
{
    return s_bus->i2c_write_buff(s_dev, reg, &val, 1);
}

static void es8311_apply_volume(uint8_t vol)
{
    if (!s_ready) {
        return;
    }
    /* ES8311 DAC_REG32: 0x00=-95.5dB, 0xBF=0dB；映射到实用范围 0x60..0xBC */
    uint8_t reg = (vol == 0) ? 0x00 : (uint8_t)(0x60 + (uint32_t)vol * (0xBC - 0x60) / 100);
    es_write(0x32, reg);
}

static void es8311_hw_mute(bool mute)
{
    if (!s_ready) {
        return;
    }
    es_write(0x31, mute ? 0x60 : 0x00);
}

static bool es8311_init_regs(void)
{
    static const uint8_t kSeq[][2] = {
        {0x45, 0x00},
        {0x01, 0x30},
        {0x02, 0x00}, /* 16kHz / MCLK=4.096MHz (256*fs): pre_div=1, pre_multi=1 */
        {0x03, 0x10}, /* adc_osr=0x10 */
        {0x16, 0x24},
        {0x04, 0x20}, /* dac_osr=0x20 */
        {0x05, 0x00}, /* adc_div=1, dac_div=1 */
        {0x0B, 0x00},
        {0x0C, 0x00},
        {0x10, 0x1F},
        {0x11, 0x7F},
        {0x00, 0x80}, /* Power on, Slave mode */
        {0x01, 0x3F}, /* Use MCLK */
        {0x06, 0x03}, /* bclk_div=4 -> reg 3 */
        {0x07, 0x00}, /* lrck_h */
        {0x08, 0xFF}, /* lrck_l */
        {0x09, 0x0C}, /* I2S normal, 16-bit, DAC active */
        {0x0A, 0x4C}, /* ADC disabled */
        {0x13, 0x10},
        {0x1B, 0x0A},
        {0x1C, 0x6A},
        {0x44, 0x58},
        {0x0E, 0x02}, /* Power up analog */
        {0x12, 0x00}, /* Enable DAC */
        {0x14, 0x1A},
        {0x0D, 0x01},
        {0x37, 0x08},
        {0x45, 0x00},
        {0x31, 0x60}, /* 初始静音防上电爆音 */
    };

    for (size_t i = 0; i < sizeof(kSeq) / sizeof(kSeq[0]); i++) {
        if (es_write(kSeq[i][0], kSeq[i][1]) != ESP_OK) {
            return false;
        }
    }
    return true;
}

typedef struct {
    uint16_t freq_hz; /* 0 表示静音间隔 */
    uint16_t dur_ms;
} tone_note_t;

static void play_tone(uint16_t freq_hz, uint16_t dur_ms)
{
    int16_t buf[AUDIO_CHUNK_FRM * 2];
    uint32_t total = (uint32_t)AUDIO_SAMPLE_HZ * dur_ms / 1000;
    uint32_t done = 0;
    float phase = 0.0f;
    float step = (freq_hz > 0) ? (2.0f * 3.14159265f * (float)freq_hz / (float)AUDIO_SAMPLE_HZ) : 0.0f;
    uint32_t fade = AUDIO_SAMPLE_HZ * 8 / 1000; /* 8ms 淡入淡出防爆音 */
    if (fade * 2 > total) {
        fade = total / 2;
    }

    while (done < total) {
        uint32_t n = total - done;
        if (n > AUDIO_CHUNK_FRM) {
            n = AUDIO_CHUNK_FRM;
        }
        for (uint32_t i = 0; i < n; i++) {
            int16_t s = 0;
            if (freq_hz > 0) {
                uint32_t idx = done + i;
                float env = 1.0f;
                if (fade > 0 && idx < fade) {
                    env = (float)idx / (float)fade;
                } else if (fade > 0 && idx > total - fade) {
                    env = (float)(total - idx) / (float)fade;
                }
                s = (int16_t)(sinf(phase) * 14000.0f * env);
                phase += step;
                if (phase >= 6.2831853f) {
                    phase -= 6.2831853f;
                }
            }
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
        }
        size_t written = 0;
        i2s_channel_write(s_tx, buf, n * 4, &written, pdMS_TO_TICKS(100));
        done += n;
    }
}

static void play_sequence(const tone_note_t *notes, size_t count)
{
    if (!s_tx || !s_ready) {
        return;
    }
    i2s_channel_enable(s_tx);
    es8311_apply_volume(s_vol);
    es8311_hw_mute(false);
    for (size_t i = 0; i < count; i++) {
        play_tone(notes[i].freq_hz, notes[i].dur_ms);
    }
    /* 尾段静音 24ms 再关 DAC 静音，彻底消除收尾咔哒声 */
    play_tone(0, 24);
    es8311_hw_mute(true);
    i2s_channel_disable(s_tx);
}

static void audio_task(void *arg)
{
    (void)arg;
    static const tone_note_t kTap[] = {{1047, 35}};
    static const tone_note_t kWaiting[] = {{659, 85}, {0, 35}, {880, 120}};
    static const tone_note_t kFailed[] = {{392, 110}, {0, 40}, {294, 160}};
    static const tone_note_t kDone[] = {{784, 70}, {0, 25}, {1047, 100}};
    static const tone_note_t kPomoEnd[] = {
        {880, 90}, {0, 45}, {880, 90}, {0, 45}, {1175, 180}
    };

    for (;;) {
        uint32_t val = 0;
        xTaskNotifyWait(0, 0xFFFFFFFFu, &val, portMAX_DELAY);
        if (s_muted || s_vol == 0) {
            continue;
        }
        switch ((pet_sound_t)val) {
        case PET_SOUND_TAP:
            play_sequence(kTap, sizeof(kTap) / sizeof(kTap[0]));
            break;
        case PET_SOUND_WAITING:
            play_sequence(kWaiting, sizeof(kWaiting) / sizeof(kWaiting[0]));
            break;
        case PET_SOUND_FAILED:
            play_sequence(kFailed, sizeof(kFailed) / sizeof(kFailed[0]));
            break;
        case PET_SOUND_DONE:
            play_sequence(kDone, sizeof(kDone) / sizeof(kDone[0]));
            break;
        case PET_SOUND_POMO_END:
            play_sequence(kPomoEnd, sizeof(kPomoEnd) / sizeof(kPomoEnd[0]));
            break;
        default:
            break;
        }
    }
}

bool pet_audio_init(I2cMasterBus *bus, int mclk_gpio, int bclk_gpio,
                    int ws_gpio, int dout_gpio)
{
    if (!bus) {
        return false;
    }
    s_bus = bus;

    i2c_device_config_t icfg = {};
    icfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    icfg.scl_speed_hz = 400000;
    icfg.device_address = ES8311_ADDR;
    if (i2c_master_bus_add_device(bus->Get_I2cBusHandle(), &icfg, &s_dev) != ESP_OK) {
        ESP_LOGW(TAG, "i2c add ES8311 failed");
        return false;
    }

    if (!es8311_init_regs()) {
        ESP_LOGW(TAG, "ES8311 not found or init failed");
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return false;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = 128; /* 4 × 128 × 4B = 2KB DMA RAM */
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &s_tx, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed");
        return false;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_HZ);
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                            I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = (gpio_num_t)mclk_gpio;
    std_cfg.gpio_cfg.bclk = (gpio_num_t)bclk_gpio;
    std_cfg.gpio_cfg.ws = (gpio_num_t)ws_gpio;
    std_cfg.gpio_cfg.dout = (gpio_num_t)dout_gpio;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;

    if (i2s_channel_init_std_mode(s_tx, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed");
        i2s_del_channel(s_tx);
        s_tx = NULL;
        return false;
    }

    s_ready = true;
    es8311_apply_volume(s_vol);
    xTaskCreate(audio_task, "pet_audio", 2560, NULL, 3, &s_task);
    ESP_LOGI(TAG, "ES8311 TX-only ready (16kHz, 2KB DMA, 2.5KB task)");
    return true;
}

bool pet_audio_ready(void)
{
    return s_ready;
}

void pet_audio_play(pet_sound_t sound)
{
    if (!s_ready || !s_task || s_muted || sound == PET_SOUND_NONE) {
        return;
    }
    xTaskNotify(s_task, (uint32_t)sound, eSetValueWithOverwrite);
}

void pet_audio_set_mute(bool mute)
{
    s_muted = mute;
    if (mute) {
        es8311_hw_mute(true);
    }
}

bool pet_audio_is_muted(void)
{
    return s_muted;
}

void pet_audio_set_volume(uint8_t vol)
{
    if (vol > 100) {
        vol = 100;
    }
    s_vol = vol;
    es8311_apply_volume(vol);
}

uint8_t pet_audio_get_volume(void)
{
    return s_vol;
}
