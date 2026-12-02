/* anywin winmm: sample scaling for waveOutSetVolume. Pure functions of their arguments (no
 * runtime dependencies), so tests/winmm_volume_unit.c builds this file natively. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Applies the volume to the samples in buf, in place: stream volume v1 times device volume v2, each
 * a DWORD with the left channel in the low word and the right in the high word (0..0xFFFF, linear).
 * Channel 0 takes the left gain, channel 1 the right one, any further channel the mean of the two.
 * Formats: unsigned 8-bit, signed 16 / 24 / 32-bit integers (little endian) and 32-bit float. */
void aw_wave_apply_volume(int nch, int bytes, int is_float, uint8_t *buf, size_t len, uint32_t v1, uint32_t v2)
{
    uint32_t l = ((v1 & 0xFFFF) * (v2 & 0xFFFF) + 0x7FFF) / 0xFFFF;
    uint32_t r = ((v1 >> 16) * (v2 >> 16) + 0x7FFF) / 0xFFFF;
    uint32_t gain[2] = {l, r};
    uint32_t mean = (l + r) / 2;
    if (nch <= 0 || bytes <= 0)
        return;
    size_t frames = len / ((size_t)nch * (size_t)bytes);
    for (size_t fr = 0; fr < frames; fr++)
        for (int c = 0; c < nch; c++) {
            uint32_t g = c < 2 ? gain[c] : mean;
            uint8_t *p = buf + (fr * (size_t)nch + (size_t)c) * (size_t)bytes;
            if (g == 0xFFFF)
                continue;
            if (is_float && bytes == 4) {
                float x;
                memcpy(&x, p, 4);
                x = x * (float)g / 65535.0f;
                memcpy(p, &x, 4);
            } else if (bytes == 1) {
                int x = ((int)p[0] - 128) * (int)g / 65535;
                p[0] = (uint8_t)(x + 128);
            } else if (bytes == 2) {
                int16_t x;
                memcpy(&x, p, 2);
                x = (int16_t)((int32_t)x * (int32_t)g / 65535);
                memcpy(p, &x, 2);
            } else if (bytes == 3) {
                int32_t x = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
                x = (int32_t)((int64_t)x * g / 65535);
                p[0] = (uint8_t)x;
                p[1] = (uint8_t)(x >> 8);
                p[2] = (uint8_t)(x >> 16);
            } else if (bytes == 4) {
                int32_t x;
                memcpy(&x, p, 4);
                x = (int32_t)((int64_t)x * g / 65535);
                memcpy(p, &x, 4);
            }
        }
}
