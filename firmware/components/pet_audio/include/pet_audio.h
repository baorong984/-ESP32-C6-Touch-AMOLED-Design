#pragma once

#include <stdbool.h>
#include <stdint.h>

class I2cMasterBus;

typedef enum {
    PET_SOUND_NONE = 0,
    PET_SOUND_TAP,      /* 轻脆滴答（触摸/摇一摇） */
    PET_SOUND_WAITING,  /* 上升双音叮咚（waiting / info notify） */
    PET_SOUND_FAILED,   /* 低沉双嘟（failed / error notify） */
    PET_SOUND_DONE,     /* 明亮钢片琴大九和弦琶音（ok notify / 任务完成） */
    PET_SOUND_POMO_END, /* 全息水晶和弦（通用提醒，兼容旧枚举名） */
    PET_SOUND_NOTIFY = PET_SOUND_POMO_END,
} pet_sound_t;

/* ES8311 + I2S TX-only 真采样提示音组件（16kHz/16-bit PCM 常驻 Flash，0 SRAM） */
bool pet_audio_init(I2cMasterBus *bus, int mclk_gpio, int bclk_gpio,
                    int ws_gpio, int dout_gpio);
bool pet_audio_ready(void);

/* 非阻塞投递提示音请求（可在任意任务调用，静音时直接忽略） */
void pet_audio_play(pet_sound_t sound);

void pet_audio_set_mute(bool mute);
bool pet_audio_is_muted(void);

/* 音量 0..100 */
void pet_audio_set_volume(uint8_t vol);
uint8_t pet_audio_get_volume(void);
