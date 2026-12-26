#pragma once

#include <stddef.h>
#include <stdint.h>

/* 由 tools/gen_sfx.py 生成（16kHz / 16-bit 单声道 PCM，常驻 Flash 零 SRAM） */

#define PET_SFX_SAMPLE_HZ 16000

extern const int16_t pet_sfx_tap_pcm[];
extern const size_t pet_sfx_tap_len;

extern const int16_t pet_sfx_waiting_pcm[];
extern const size_t pet_sfx_waiting_len;

extern const int16_t pet_sfx_failed_pcm[];
extern const size_t pet_sfx_failed_len;

extern const int16_t pet_sfx_done_pcm[];
extern const size_t pet_sfx_done_len;

extern const int16_t pet_sfx_notify_pcm[];
extern const size_t pet_sfx_notify_len;

