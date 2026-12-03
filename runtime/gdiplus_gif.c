/* GDI+ gif decoder: GIF87a and GIF89a, every frame composed onto the logical screen.
 *
 * What is implemented, and the choices where the format or GDI+ leaves room:
 *  - Logical screen, global and local color tables, interlaced images, LZW with minimum code
 *    sizes 2..8 (clear and end codes, growth up to 12 bits, the deferred-clear case when the table
 *    is full, the KwKwK case), sub-blocks, trailer. Unknown extensions are skipped by their
 *    sub-block chain.
 *  - Graphic Control Extension (transparent index, delay in 1/100 s, disposal) applies to the one
 *    image that follows it. Disposal 0 and 1 leave the frame, 2 clears the frame's rectangle, 3
 *    restores the rectangle to what it held before the frame; 4..7 are undefined and act as 0.
 *  - NETSCAPE2.0 / ANIMEXTS1.0 give loop_count (0 = forever). Without the extension loop_count is
 *    -1: the animation plays once.
 *  - Composition follows GDI+ when it selects a frame: the canvas starts fully transparent
 *    (0x00000000), not in the background color, and disposal 2 clears to the same transparent
 *    value. The logical screen's background index is never painted. Each frame is drawn at its
 *    offset, clipped to the screen; pixels of the transparent index leave the canvas untouched.
 *    frames[i] is a snapshot of the canvas right after frame i was drawn (disposal of frame i-1
 *    applied first). A logical screen of 0 x 0 takes the size of the first frame.
 *  - pixel_format is 8bppIndexed, as GDI+ reports for GIF. The palette is the one the indices of
 *    frame 0 refer to: its local color table when it has one, otherwise the global one; its
 *    transparent entry keeps its RGB with alpha 0 (palette_has_alpha). indices hold frame 0 on
 *    the canvas; screen pixels frame 0 does not cover (or leaves transparent) hold the transparent
 *    index, or the background index when the frame has none (then pixels[] is transparent there
 *    while palette[background] is opaque: indexed access shows the background, ARGB does not).
 *    Indices beyond the color table read as opaque black.
 *  - Errors: a bad signature, no color table for frame 0, or a first frame that does not decode
 *    completely give GP_DEC_BAD_DATA. After at least one complete frame, any later damage (a
 *    truncated file, a corrupt LZW stream, an unknown block, no trailer) ends decoding and the
 *    frames so far are returned. A frame counts as complete once all its pixels were decoded, even
 *    if its sub-block terminator is missing.
 *  - Limits: screen width * height at most 2^26, and the frames together at most 1 GiB; frames
 *    that would exceed the total are dropped like a truncation. All reads are bounded by len. */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

#define GIF_MAX_PIXELS ((uint64_t)1 << 26)
#define GIF_MAX_BYTES ((uint64_t)1 << 30)

/* sub-block reader: the bytes of consecutive sub-blocks as one stream, with a bit reader on top
 * for LZW. term is set when the zero-length terminator (or the end of the file) was reached. */
typedef struct {
    const uint8_t *d;
    size_t len, pos;
    unsigned left; /* bytes left in the current sub-block */
    int term;
    int trunc; /* ran off the end of the file */
    uint32_t bits;
    int nbits;
} gif_rd;

static int rd_byte(gif_rd *r)
{
    if (r->term)
        return -1;
    if (!r->left) {
        if (r->pos >= r->len) {
            r->term = r->trunc = 1;
            return -1;
        }
        r->left = r->d[r->pos++];
        if (!r->left) {
            r->term = 1;
            return -1;
        }
    }
    if (r->pos >= r->len) {
        r->term = r->trunc = 1;
        return -1;
    }
    r->left--;
    return r->d[r->pos++];
}

/* skip the rest of a sub-block chain; returns 0 when the file ended before its terminator */
static int rd_skip(gif_rd *r)
{
    while (!r->term) {
        if (!r->left) {
            if (r->pos >= r->len) {
                r->term = r->trunc = 1;
                break;
            }
            r->left = r->d[r->pos++];
            if (!r->left) {
                r->term = 1;
                break;
            }
        }
        size_t n = r->len - r->pos;
        if (n > r->left)
            n = r->left;
        r->pos += n;
        r->left -= (unsigned)n;
        if (r->left) /* the file ended inside the block */
            r->term = r->trunc = 1;
    }
    return !r->trunc;
}

static int rd_code(gif_rd *r, int width)
{
    while (r->nbits < width) {
        int b = rd_byte(r);
        if (b < 0)
            return -1;
        r->bits |= (uint32_t)b << r->nbits;
        r->nbits += 8;
    }
    int c = (int)(r->bits & ((1u << width) - 1));
    r->bits >>= width;
    r->nbits -= width;
    return c;
}

typedef struct {
    uint32_t *canvas;      /* sw * sh working canvas */
    uint32_t *prev;        /* same size, saved pixels for disposal 3 (lazy) */
    uint8_t *indices;      /* sw * sh, frame 0 only */
    uint32_t **frames;     /* snapshots */
    int *delays;
    int count, cap;
    uint64_t bytes;
    int sw, sh;
} gif_state;

static void gif_release(gif_state *s)
{
    for (int i = 0; i < s->count; i++)
        free(s->frames[i]);
    free(s->frames);
    free(s->delays);
    free(s->canvas);
    free(s->prev);
    free(s->indices);
    memset(s, 0, sizeof *s);
}

typedef struct {
    int fx, fy, fw, fh, interlaced;
    int tidx;           /* -1: none */
    uint32_t pal[256];  /* ARGB, entries past the table are opaque black */
    int fill_indices;   /* write frame indices (frame 0) */
} gif_frame;

/* First row of each interlace pass and its step (GIF89a appendix E). */
static const int il_start[4] = {0, 4, 2, 1};
static const int il_step[4] = {8, 8, 4, 2};

/* Decode the LZW data of one image straight onto the canvas. Returns 1 when all fw * fh pixels
 * were produced, 0 on a corrupt or truncated stream. */
static int gif_lzw(gif_rd *r, int minbits, const gif_frame *f, gif_state *s)
{
    /* 4096 entries; the stack can hold the longest string, which is 4096 pixels */
    uint16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4097];
    int clear = 1 << minbits, eoi = clear + 1, next = eoi + 1, width = minbits + 1;
    int prev = -1, first = 0;
    int x = 0, row = 0, pass = 0;
    int cy; /* actual image row of the current row */
    uint64_t remaining = (uint64_t)f->fw * (uint64_t)f->fh;

    cy = 0;
    memset(prefix, 0, sizeof prefix);
    memset(suffix, 0, sizeof suffix);
    while (remaining) {
        int code = rd_code(r, width);
        if (code < 0)
            return 0;
        if (code == clear) {
            next = eoi + 1;
            width = minbits + 1;
            prev = -1;
            continue;
        }
        if (code == eoi)
            return 0; /* the image data ended before its last pixel */
        int sp = 0;
        if (prev < 0) {
            if (code >= clear)
                return 0;
            stack[sp++] = (uint8_t)code;
            first = code;
        } else {
            int c = code;
            if (code > next || (code == next && next >= 4096))
                return 0;
            if (code == next) { /* KwKwK: the string is the previous one plus its first pixel */
                stack[sp++] = (uint8_t)first;
                c = prev;
            }
            while (c >= clear) {
                if (c <= eoi || sp >= 4096)
                    return 0;
                stack[sp++] = suffix[c];
                c = prefix[c];
            }
            stack[sp++] = (uint8_t)c;
            first = c;
            if (next < 4096) {
                prefix[next] = (uint16_t)prev;
                suffix[next] = (uint8_t)first;
                next++;
                if (next == (1 << width) && width < 12)
                    width++;
            }
        }
        prev = code;
        /* the string was collected backwards */
        while (sp && remaining) {
            int idx = stack[--sp];
            int px = f->fx + x, py = f->fy + cy;
            if (px < s->sw && py < s->sh) {
                size_t o = (size_t)py * (size_t)s->sw + (size_t)px;
                if (idx != f->tidx) {
                    s->canvas[o] = f->pal[idx];
                    if (f->fill_indices)
                        s->indices[o] = (uint8_t)idx;
                }
            }
            remaining--;
            if (++x == f->fw) {
                x = 0;
                row++;
                if (!f->interlaced) {
                    cy = row;
                } else {
                    /* next row of the pass; a pass can be empty for a short image */
                    cy += il_step[pass];
                    while (cy >= f->fh && pass < 3) {
                        pass++;
                        cy = il_start[pass];
                    }
                }
            }
        }
        /* a string longer than the pixels left means the stream is longer than the image: the
         * extra is dropped (the loop above stops at remaining == 0) */
    }
    return 1;
}

/* Convert a color table of n RGB triplets at d to opaque ARGB. */
static void gif_table(const uint8_t *d, int n, uint32_t *pal)
{
    for (int i = 0; i < n; i++)
        pal[i] = 0xFF000000u | (uint32_t)d[i * 3] << 16 | (uint32_t)d[i * 3 + 1] << 8 | d[i * 3 + 2];
}

static int gif_u16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

int gp_decode_gif(const uint8_t *data, size_t len, gp_decoded *out)
{
    gif_state s;
    gif_rd r;
    uint32_t gpal[256];
    int gcount = 0, bg = 0;
    int loop_count = -1;
    int gce_tidx = -1, gce_disp = 0, gce_delay = 0;
    int last_disp = 0, last_fx = 0, last_fy = 0, last_fw = 0, last_fh = 0;
    uint32_t first_pal[256];
    int first_pal_count = 0, first_tidx = -1;
    int result = GP_DEC_BAD_DATA;
    int sw, sh;
    size_t pos;

    memset(out, 0, sizeof *out);
    memset(&s, 0, sizeof s);
    memset(&r, 0, sizeof r);
    r.d = data;
    r.len = len;
    if (!data || len < 13 || memcmp(data, "GIF8", 4) || (data[4] != '7' && data[4] != '9') ||
        data[5] != 'a')
        return GP_DEC_BAD_DATA;
    sw = gif_u16(data + 6);
    sh = gif_u16(data + 8);
    bg = data[11];
    pos = 13;
    if (data[10] & 0x80) {
        gcount = 2 << (data[10] & 7);
        if (len - pos < (size_t)gcount * 3)
            return GP_DEC_BAD_DATA;
        gif_table(data + pos, gcount, gpal);
        pos += (size_t)gcount * 3;
    }

    for (;;) {
        int b;
        if (pos >= len)
            break; /* no trailer: whatever was decoded stands */
        b = data[pos++];
        if (b == 0x3B)
            break;
        if (b == 0x21) { /* extension */
            int label;
            if (pos >= len)
                break;
            label = data[pos++];
            r.pos = pos;
            r.left = 0;
            r.term = r.trunc = 0;
            if (label == 0xF9) {
                /* the first sub-block holds the flags; read it whole, then skip the rest */
                uint8_t blk[8];
                int n = 0, c;
                while (n < 8 && (c = rd_byte(&r)) >= 0)
                    blk[n++] = (uint8_t)c;
                if (n >= 4) {
                    gce_disp = (blk[0] >> 2) & 7;
                    gce_delay = blk[1] | blk[2] << 8;
                    gce_tidx = (blk[0] & 1) ? blk[3] : -1;
                }
            } else if (label == 0xFF) {
                uint8_t id[11];
                int n = 0, c;
                while (n < 11 && (c = rd_byte(&r)) >= 0)
                    id[n++] = (uint8_t)c;
                if (n == 11 && r.left == 0 && !r.term &&
                    (!memcmp(id, "NETSCAPE2.0", 11) || !memcmp(id, "ANIMEXTS1.0", 11))) {
                    /* the next sub-block: id 1, 16-bit loop count */
                    uint8_t sb[3];
                    int m = 0;
                    while (m < 3 && (c = rd_byte(&r)) >= 0)
                        sb[m++] = (uint8_t)c;
                    if (m == 3 && sb[0] == 1)
                        loop_count = sb[1] | sb[2] << 8;
                }
            }
            rd_skip(&r);
            pos = r.pos;
            if (r.trunc)
                break;
            continue;
        }
        if (b == 0x2C) { /* image descriptor */
            gif_frame f;
            uint8_t local[768];
            int lcount = 0, minbits, packed, ok;
            int tabcount;

            if (len - pos < 9)
                break;
            memset(&f, 0, sizeof f);
            f.fx = gif_u16(data + pos);
            f.fy = gif_u16(data + pos + 2);
            f.fw = gif_u16(data + pos + 4);
            f.fh = gif_u16(data + pos + 6);
            packed = data[pos + 8];
            pos += 9;
            f.interlaced = (packed & 0x40) != 0;
            f.tidx = gce_tidx;
            if (!f.fw || !f.fh)
                break;
            if (packed & 0x80) {
                lcount = 2 << (packed & 7);
                if (len - pos < (size_t)lcount * 3)
                    break;
                memcpy(local, data + pos, (size_t)lcount * 3);
                pos += (size_t)lcount * 3;
            }
            if (pos >= len)
                break;
            minbits = data[pos++];
            if (minbits < 2 || minbits > 8)
                break;

            memset(f.pal, 0, sizeof f.pal);
            for (int i = 0; i < 256; i++)
                f.pal[i] = 0xFF000000u;
            if (lcount) {
                gif_table(local, lcount, f.pal);
                tabcount = lcount;
            } else if (gcount) {
                memcpy(f.pal, gpal, (size_t)gcount * sizeof gpal[0]);
                tabcount = gcount;
            } else {
                break; /* no color table at all */
            }

            if (!s.canvas) {
                /* the first image fixes the screen: allocate everything that depends on it */
                if (!sw || !sh) {
                    sw = f.fw;
                    sh = f.fh;
                }
                if ((uint64_t)sw * (uint64_t)sh > GIF_MAX_PIXELS) {
                    result = GP_DEC_BAD_DATA;
                    goto fail;
                }
                s.sw = sw;
                s.sh = sh;
                s.canvas = calloc((size_t)sw * sh, sizeof(uint32_t));
                s.indices = malloc((size_t)sw * sh);
                if (!s.canvas || !s.indices) {
                    result = GP_DEC_NO_MEMORY;
                    goto fail;
                }
            }
            if (s.count == 0) {
                int fill = f.tidx >= 0 ? f.tidx : (bg < tabcount ? bg : 0);
                memset(s.indices, fill, (size_t)s.sw * s.sh);
                f.fill_indices = 1;
            }
            {
                /* room for one more snapshot? */
                uint64_t cost = (uint64_t)s.sw * s.sh * 4 + 16;
                if (s.bytes + cost > GIF_MAX_BYTES) {
                    if (s.count)
                        break;
                    result = GP_DEC_BAD_DATA;
                    goto fail;
                }
            }

            /* dispose of the previous frame before drawing this one */
            if (s.count) {
                int x0 = last_fx, y0 = last_fy;
                int x1 = last_fx + last_fw, y1 = last_fy + last_fh;
                if (x1 > s.sw)
                    x1 = s.sw;
                if (y1 > s.sh)
                    y1 = s.sh;
                if ((last_disp == 2 || last_disp == 3) && x0 < x1 && y0 < y1) {
                    for (int y = y0; y < y1; y++) {
                        uint32_t *dst = s.canvas + (size_t)y * s.sw + x0;
                        size_t n = (size_t)(x1 - x0);
                        if (last_disp == 2)
                            memset(dst, 0, n * sizeof *dst);
                        else
                            memcpy(dst, s.prev + (size_t)y * s.sw + x0, n * sizeof *dst);
                    }
                }
            }
            /* disposal 3 of this frame needs what the canvas holds now, inside its rectangle */
            if (gce_disp == 3) {
                int x0 = f.fx, y0 = f.fy, x1 = f.fx + f.fw, y1 = f.fy + f.fh;
                if (!s.prev) {
                    s.prev = malloc((size_t)s.sw * s.sh * sizeof(uint32_t));
                    if (!s.prev) {
                        result = GP_DEC_NO_MEMORY;
                        goto fail;
                    }
                }
                if (x1 > s.sw)
                    x1 = s.sw;
                if (y1 > s.sh)
                    y1 = s.sh;
                for (int y = y0; y < y1 && x0 < x1; y++)
                    memcpy(s.prev + (size_t)y * s.sw + x0, s.canvas + (size_t)y * s.sw + x0,
                           (size_t)(x1 - x0) * sizeof(uint32_t));
            }

            r.pos = pos;
            r.left = 0;
            r.term = r.trunc = 0;
            r.bits = 0;
            r.nbits = 0;
            ok = gif_lzw(&r, minbits, &f, &s);
            if (!ok)
                break;
            /* complete: step over the rest of the sub-blocks, if the file still has them */
            rd_skip(&r);
            pos = r.pos;

            /* keep the snapshot */
            if (s.count == s.cap) {
                int ncap = s.cap ? s.cap * 2 : 4;
                uint32_t **nf = realloc(s.frames, (size_t)ncap * sizeof *nf);
                if (!nf) {
                    result = GP_DEC_NO_MEMORY;
                    goto fail;
                }
                s.frames = nf;
                int *nd = realloc(s.delays, (size_t)ncap * sizeof *nd);
                if (!nd) {
                    result = GP_DEC_NO_MEMORY;
                    goto fail;
                }
                s.delays = nd;
                s.cap = ncap;
            }
            {
                uint32_t *snap = malloc((size_t)s.sw * s.sh * sizeof(uint32_t));
                if (!snap) {
                    result = GP_DEC_NO_MEMORY;
                    goto fail;
                }
                memcpy(snap, s.canvas, (size_t)s.sw * s.sh * sizeof(uint32_t));
                s.frames[s.count] = snap;
                s.delays[s.count] = gce_delay;
                s.count++;
                s.bytes += (uint64_t)s.sw * s.sh * 4 + 16;
            }
            if (s.count == 1) {
                memcpy(first_pal, f.pal, sizeof first_pal);
                first_pal_count = tabcount;
                first_tidx = f.tidx;
            }
            last_disp = (gce_disp == 2 || gce_disp == 3) ? gce_disp : 0;
            last_fx = f.fx;
            last_fy = f.fy;
            last_fw = f.fw;
            last_fh = f.fh;
            gce_tidx = -1;
            gce_disp = 0;
            gce_delay = 0;
            if (r.trunc)
                break;
            continue;
        }
        break; /* not a block we know: the stream is damaged */
    }

    if (!s.count) {
        result = GP_DEC_BAD_DATA;
        goto fail;
    }

    out->format = GP_IMG_GIF;
    out->width = s.sw;
    out->height = s.sh;
    out->pixel_format = GP_PF_8BPP_INDEXED;
    memcpy(out->palette, first_pal, sizeof out->palette);
    out->palette_count = first_pal_count;
    if (first_tidx >= 0 && first_tidx < first_pal_count) {
        out->palette[first_tidx] &= 0x00FFFFFFu;
        out->palette_has_alpha = 1;
    }
    out->indices = s.indices;
    s.indices = NULL;
    out->pixels = s.frames[0];
    out->frame_count = s.count;
    out->loop_count = loop_count;
    if (s.count > 1) {
        out->frames = s.frames;
        out->delays = s.delays;
        s.frames = NULL;
        s.delays = NULL;
    } else {
        s.frames[0] = NULL; /* now owned by out->pixels; one frame has no frames[] or delays[] */
    }
    s.count = s.count > 1 ? 0 : 1;
    gif_release(&s);
    return GP_DEC_OK;

fail:
    gif_release(&s);
    return result;
}
