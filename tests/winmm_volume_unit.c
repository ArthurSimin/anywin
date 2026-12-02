/* Native unit test of aw_wave_apply_volume (runtime/winmm_volume.c): per-channel gain on 8/16/24/32-bit
 * PCM and float samples, stream volume times device volume, channels beyond stereo. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void aw_wave_apply_volume(int nch, int bytes, int is_float, uint8_t *buf, size_t len, uint32_t v1, uint32_t v2);

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

int main(void)
{
    /* 16-bit stereo: left at half, right at full */
    int16_t s16[4] = {10000, 10000, -20000, 20000};
    aw_wave_apply_volume(2, 2, 0, (uint8_t *)s16, sizeof s16, 0xFFFF8000u, 0xFFFFFFFFu);
    check(s16[0] == 5000 && s16[1] == 10000 && s16[2] == -10000 && s16[3] == 20000, "16-bit per-channel gain");
    /* muted */
    int16_t z[2] = {1234, -4321};
    aw_wave_apply_volume(2, 2, 0, (uint8_t *)z, sizeof z, 0, 0xFFFFFFFFu);
    check(z[0] == 0 && z[1] == 0, "volume 0 silences");
    /* full volume leaves the samples alone */
    int16_t f[2] = {1234, -4321};
    aw_wave_apply_volume(2, 2, 0, (uint8_t *)f, sizeof f, 0xFFFFFFFFu, 0xFFFFFFFFu);
    check(f[0] == 1234 && f[1] == -4321, "full volume is the identity");
    /* stream x device: 50% x 50% = 25% */
    int16_t d[2] = {20000, 20000};
    aw_wave_apply_volume(2, 2, 0, (uint8_t *)d, sizeof d, 0x80008000u, 0x80008000u);
    check(d[0] > 4900 && d[0] < 5100 && d[1] > 4900 && d[1] < 5100, "stream volume times device volume");
    /* unsigned 8-bit is centred on 128 */
    uint8_t u8[3] = {255, 0, 128};
    aw_wave_apply_volume(1, 1, 0, u8, sizeof u8, 0x80008000u, 0xFFFFFFFFu);
    check(u8[0] > 190 && u8[0] < 193 && u8[1] > 63 && u8[1] < 66 && u8[2] == 128, "8-bit around the 128 midpoint");
    /* 24-bit: little endian, sign extended */
    uint8_t s24[6] = {0x00, 0x00, 0x40, 0x00, 0x00, 0xC0}; /* +0x400000, -0x400000 */
    aw_wave_apply_volume(1, 3, 0, s24, sizeof s24, 0x80008000u, 0xFFFFFFFFu);
    int32_t a = (int32_t)((uint32_t)s24[0] << 8 | (uint32_t)s24[1] << 16 | (uint32_t)s24[2] << 24) >> 8;
    int32_t b = (int32_t)((uint32_t)s24[3] << 8 | (uint32_t)s24[4] << 16 | (uint32_t)s24[5] << 24) >> 8;
    check(a > 0x1FFF00 && a < 0x200100 && b < -0x1FFF00 && b > -0x200100, "24-bit samples");
    /* 32-bit integer */
    int32_t s32[1] = {1000000000};
    aw_wave_apply_volume(1, 4, 0, (uint8_t *)s32, sizeof s32, 0x40004000u, 0xFFFFFFFFu);
    check(s32[0] > 249900000 && s32[0] < 250100000, "32-bit samples");
    /* float */
    float fl[2] = {1.0f, -0.5f};
    aw_wave_apply_volume(1, 4, 1, (uint8_t *)fl, sizeof fl, 0x80008000u, 0xFFFFFFFFu);
    check(fabsf(fl[0] - 0.5f) < 0.001f && fabsf(fl[1] + 0.25f) < 0.001f, "float samples");
    /* a third channel gets the mean of left and right */
    int16_t m[3] = {10000, 10000, 10000};
    aw_wave_apply_volume(3, 2, 0, (uint8_t *)m, sizeof m, 0x8000FFFFu /* right half, left full */, 0xFFFFFFFFu);
    check(m[0] == 10000 && m[1] > 4900 && m[1] < 5100 && m[2] > 7400 && m[2] < 7600, "channel 3 takes the mean gain");
    printf("winmm_volume_unit: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
