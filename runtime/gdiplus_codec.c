/* GDI+ image codecs: format detection, dispatch to the decoders, and release of decoded images.
 * The decoders themselves are in gdiplus_png.c, gdiplus_bmp.c, gdiplus_jpeg.c, gdiplus_gif.c and
 * gdiplus_ico.c; the interface is gdiplus_codec.h. */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

int gp_sniff(const uint8_t *d, size_t n)
{
    if (!d)
        return GP_IMG_UNKNOWN;
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8))
        return GP_IMG_PNG;
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF)
        return GP_IMG_JPEG;
    if (n >= 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6)))
        return GP_IMG_GIF;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M')
        return GP_IMG_BMP;
    /* ICONDIR: reserved 0, type 1 (icon) or 2 (cursor), at least one entry */
    if (n >= 6 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || d[2] == 2) && d[3] == 0 && (d[4] | d[5]))
        return GP_IMG_ICO;
    return GP_IMG_UNKNOWN;
}

int gp_decode_any(const uint8_t *data, size_t len, gp_decoded *out)
{
    memset(out, 0, sizeof *out);
    switch (gp_sniff(data, len)) {
    case GP_IMG_PNG:
        return gp_decode_png(data, len, out);
    case GP_IMG_JPEG:
        return gp_decode_jpeg(data, len, out);
    case GP_IMG_GIF:
        return gp_decode_gif(data, len, out);
    case GP_IMG_BMP:
        return gp_decode_bmp(data, len, out);
    case GP_IMG_ICO:
        return gp_decode_ico(data, len, out);
    default:
        return GP_DEC_BAD_DATA;
    }
}

void gp_decoded_free(gp_decoded *d)
{
    if (!d)
        return;
    if (d->frames) {
        for (int i = 0; i < d->frame_count; i++)
            if (d->frames[i] != d->pixels)
                free(d->frames[i]);
        free(d->frames);
    }
    free(d->pixels);
    free(d->indices);
    free(d->delays);
    memset(d, 0, sizeof *d);
}
