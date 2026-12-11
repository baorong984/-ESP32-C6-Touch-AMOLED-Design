#ifndef PNG_WRITER_H
#define PNG_WRITER_H

/* 极简 PNG 编码器：zlib 使用 stored（不压缩）块，零第三方依赖 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t png_crc32(const uint8_t *data, size_t len)
{
    static uint32_t table[256];
    static int ready;

    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        ready = 1;
    }

    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static uint32_t png_adler32(const uint8_t *data, size_t len)
{
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

static void png_u32be(FILE *f, uint32_t v)
{
    uint8_t b[4] = {
        (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v,
    };
    fwrite(b, 1, 4, f);
}

static void png_chunk(FILE *f, const char *type, const uint8_t *data,
                      size_t len)
{
    uint8_t *buf = malloc(len + 4);
    if (!buf) {
        return;
    }
    memcpy(buf, type, 4);
    if (len > 0) {
        memcpy(buf + 4, data, len);
    }

    png_u32be(f, (uint32_t)len);
    fwrite(buf, 1, len + 4, f);
    png_u32be(f, png_crc32(buf, len + 4));
    free(buf);
}

/* rgb: w*h*3 字节，行优先 */
static int png_write_rgb(const char *path, const uint8_t *rgb, int w, int h)
{
    size_t row = (size_t)w * 3 + 1;
    size_t raw_len = row * (size_t)h;
    uint8_t *raw = malloc(raw_len);
    if (!raw) {
        return -1;
    }

    for (int y = 0; y < h; y++) {
        raw[(size_t)y * row] = 0;
        memcpy(raw + (size_t)y * row + 1, rgb + (size_t)y * w * 3,
               (size_t)w * 3);
    }

    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t *z = malloc(z_len);
    if (!z) {
        free(raw);
        return -1;
    }

    size_t pos = 0;
    z[pos++] = 0x78;
    z[pos++] = 0x01;
    size_t offset = 0;
    while (offset < raw_len) {
        size_t n = raw_len - offset;
        if (n > 65535) {
            n = 65535;
        }
        z[pos++] = (offset + n == raw_len) ? 1 : 0;
        z[pos++] = (uint8_t)(n & 0xFF);
        z[pos++] = (uint8_t)(n >> 8);
        z[pos++] = (uint8_t)(~n & 0xFF);
        z[pos++] = (uint8_t)((~n >> 8) & 0xFF);
        memcpy(z + pos, raw + offset, n);
        pos += n;
        offset += n;
    }
    uint32_t adler = png_adler32(raw, raw_len);
    z[pos++] = (uint8_t)(adler >> 24);
    z[pos++] = (uint8_t)(adler >> 16);
    z[pos++] = (uint8_t)(adler >> 8);
    z[pos++] = (uint8_t)adler;

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(raw);
        free(z);
        return -1;
    }

    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    fwrite(sig, 1, 8, f);

    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)(w >> 24);
    ihdr[1] = (uint8_t)(w >> 16);
    ihdr[2] = (uint8_t)(w >> 8);
    ihdr[3] = (uint8_t)w;
    ihdr[4] = (uint8_t)(h >> 24);
    ihdr[5] = (uint8_t)(h >> 16);
    ihdr[6] = (uint8_t)(h >> 8);
    ihdr[7] = (uint8_t)h;
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 2;  /* color type: truecolor */
    ihdr[10] = 0; /* compression */
    ihdr[11] = 0; /* filter */
    ihdr[12] = 0; /* interlace */
    png_chunk(f, "IHDR", ihdr, sizeof(ihdr));

    png_chunk(f, "IDAT", z, pos);
    png_chunk(f, "IEND", NULL, 0);

    fclose(f);
    free(raw);
    free(z);
    return 0;
}

#endif /* PNG_WRITER_H */
