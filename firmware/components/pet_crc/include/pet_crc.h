#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CRC-32/IEEE（与 zlib、PNG 相同）。首次调用传 crc = 0，可分段累加。 */
uint32_t pet_crc32(uint32_t crc, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
