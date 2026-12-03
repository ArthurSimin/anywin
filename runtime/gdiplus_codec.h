/* GDI+ image codecs: the interface between the decoders (gdiplus_png.c, gdiplus_bmp.c,
 * gdiplus_jpeg.c, gdiplus_gif.c, gdiplus_ico.c) and the flat API (gdiplus.c).
 *
 * A decoder reads a whole encoded file from memory and fills a gp_decoded. Pixels are always
 * delivered as 32-bit ARGB, non-premultiplied, one uint32_t per pixel (0xAARRGGBB in native
 * order, which is GDI+'s PixelFormat32bppARGB memory layout), top-down, stride = width * 4.
 * pixel_format says what GDI+ on Windows reports for that file (GdipGetImagePixelFormat), so the
 * flat API can answer like Windows while working on ARGB internally.
 *
 * This header depends only on the C standard library, so a decoder can be compiled and unit-tested
 * natively on its own (gcc -I runtime runtime/gdiplus_png.c runtime/gdiplus_codec.c my_test.c). */
#ifndef AW_GDIPLUS_CODEC_H
#define AW_GDIPLUS_CODEC_H

#include <stddef.h>
#include <stdint.h>

/* GDI+ PixelFormat values (gdipluspixelformats.h) */
#define GP_PF_1BPP_INDEXED 0x00030101u
#define GP_PF_4BPP_INDEXED 0x00030402u
#define GP_PF_8BPP_INDEXED 0x00030803u
#define GP_PF_16BPP_GRAYSCALE 0x00101004u
#define GP_PF_16BPP_RGB555 0x00021005u
#define GP_PF_16BPP_RGB565 0x00021006u
#define GP_PF_16BPP_ARGB1555 0x00061007u
#define GP_PF_24BPP_RGB 0x00021808u
#define GP_PF_32BPP_RGB 0x00022009u
#define GP_PF_32BPP_ARGB 0x0026200Au
#define GP_PF_32BPP_PARGB 0x000E200Bu
#define GP_PF_48BPP_RGB 0x0010300Cu
#define GP_PF_64BPP_ARGB 0x0034400Du
#define GP_PF_64BPP_PARGB 0x001C400Eu

/* encoded formats (gp_sniff, gp_decoded.format) */
enum { GP_IMG_UNKNOWN = 0, GP_IMG_PNG, GP_IMG_BMP, GP_IMG_JPEG, GP_IMG_GIF, GP_IMG_ICO };

/* decoder results */
#define GP_DEC_OK 0
#define GP_DEC_BAD_DATA (-1)    /* not this format, corrupt or truncated: nothing allocated */
#define GP_DEC_NO_MEMORY (-2)   /* allocation failed: nothing allocated */
#define GP_DEC_UNSUPPORTED (-3) /* valid file using a feature this decoder does not handle */

typedef struct gp_decoded {
    int format;            /* GP_IMG_* */
    int width, height;     /* > 0 */
    uint32_t *pixels;      /* frame 0, width * height ARGB (malloc) */
    uint32_t pixel_format; /* GP_PF_* that GDI+ reports for this file */
    /* indexed source (palette PNG, GIF, 1/4/8 bpp BMP, palette ICO entry): the palette as ARGB
     * (transparent entries have alpha 0) and the index of each pixel of frame 0 (malloc,
     * width * height bytes), so 8bppIndexed LockBits and GdipGetImagePalette can be exact.
     * palette_count 0 and indices NULL otherwise. */
    uint32_t palette[256];
    int palette_count;
    uint8_t *indices;
    int palette_has_alpha; /* a palette entry is (partly) transparent */
    double dpi_x, dpi_y;   /* 0 when the file does not say (GDI+ then reports 96) */
    /* animation (GIF): frame_count >= 1. With more than one frame, frames[i] is frame i fully
     * composed onto the logical screen (disposal methods applied), width * height ARGB each
     * (malloc; frames[0] == pixels), and delays[i] is its delay in 1/100 s (malloc).
     * frames and delays are NULL when frame_count == 1. loop_count: NETSCAPE2.0 loops, 0 = forever,
     * -1 = the file has no loop extension (play once; GDI+ then has no PropertyTagLoopCount). */
    int frame_count;
    uint32_t **frames;
    int *delays;
    int loop_count;
} gp_decoded;

/* Every decoder: data/len is the whole file. On GP_DEC_OK *out is filled (zeroed first by the
 * decoder) and owned by the caller (gp_decoded_free); on error *out holds nothing to free. */
int gp_decode_png(const uint8_t *data, size_t len, gp_decoded *out);
int gp_decode_bmp(const uint8_t *data, size_t len, gp_decoded *out); /* file with BITMAPFILEHEADER */
int gp_decode_jpeg(const uint8_t *data, size_t len, gp_decoded *out);
int gp_decode_gif(const uint8_t *data, size_t len, gp_decoded *out);
int gp_decode_ico(const uint8_t *data, size_t len, gp_decoded *out); /* .ico and .cur */

/* A packed DIB without BITMAPFILEHEADER: BITMAPINFOHEADER (or core/V4/V5) + color table + bits,
 * as in CF_DIB, icon entries and resources. icon != 0: the header height is twice the image
 * height and a 1 bpp AND mask follows the XOR bits (set mask bits make the pixel transparent
 * when the image has no alpha of its own). Implemented in gdiplus_bmp.c. */
int gp_decode_dib(const uint8_t *data, size_t len, int icon, gp_decoded *out);

/* gdiplus_codec.c */
int gp_sniff(const uint8_t *data, size_t len);                    /* GP_IMG_* from the signature */
int gp_decode_any(const uint8_t *data, size_t len, gp_decoded *out); /* sniff + the right decoder */
void gp_decoded_free(gp_decoded *d);                              /* frees and zeroes; NULL-safe */

#endif
