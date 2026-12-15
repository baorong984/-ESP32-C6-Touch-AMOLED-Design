#pragma once

#include <stdbool.h>
#include <stdint.h>

class I2cMasterBus;

typedef enum {
    PET_SOUND_NONE = 0,
    PET_SOUND_TAP,      /* 轻脆滴答（触摸/摇一摇） */
    PET_SOUND_WAITING,  /* 上升双音叮咚（waiting / info notify） */
    PET_SOUND_FAILED,   /* 低沉双嘟（failed / error notify） */
    PET_SOUND_DONE,     /* 轻快单音（ok notify） */
    PET_SOUND_POMO_END, /* 三连提示音（番茄钟结束） */
} pet_sound_t;

/* 极简 ES8311 + I2S TX-only 音频提示音组件（零常驻 PCM，实时正弦合成） */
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
