/* The port's own images (assets.S), and game images it changes on the way
 * in. file.c asks here before reading a file.
 *
 *   banner_1024.png / banner_2048.png  the main menu's cross-promotion
 *       banner (GUI_*.dz, 512x128 / 1024x256, drawn by BannerController).
 *       The game's own image is kept and banner_overlay.png
 *       (scripts/make_banner_overlay.py: "NOW ON PS VITA!") is blended
 *       over its "PLAY NOW!", as the link now goes to the Vita port of
 *       Shadow Fight 2 (menu.c).
 *
 *   credits_eng.xml, credits_rus.xml  get "PORTED TO PS VITA BY
 *       FRANCISCOCLOU" after their title.
 *
 *   vecport_btn_*.png  the Vita button glyphs of the Options dialog's
 *       Controls page (controls.c, scripts/make_controls_icons.py). The
 *       port's own files: they exist only here, under any directory.
 */
#include "s3e/s3e_internal.h"

#include <png.h>
#include <stdlib.h>
#include <string.h>

extern const uint8_t vec_asset_banner_overlay[], vec_asset_banner_overlay_end[];

#define GLYPH(n) extern const uint8_t vec_asset_btn_##n[], vec_asset_btn_##n##_end[];
GLYPH(cross) GLYPH(circle) GLYPH(triangle) GLYPH(square) GLYPH(dpad_up) GLYPH(dpad_down)
GLYPH(dpad_left) GLYPH(dpad_right) GLYPH(start) GLYPH(select) GLYPH(l) GLYPH(r)
#undef GLYPH
#define GLYPH(n) { "vecport_btn_" #n ".png", vec_asset_btn_##n, vec_asset_btn_##n##_end },
static const struct { const char *name; const uint8_t *data, *end; } s_own[] = {
    GLYPH(cross) GLYPH(circle) GLYPH(triangle) GLYPH(square) GLYPH(dpad_up) GLYPH(dpad_down)
    GLYPH(dpad_left) GLYPH(dpad_right) GLYPH(start) GLYPH(select) GLYPH(l) GLYPH(r)
};
#undef GLYPH

static const char *basename_of(const char *name)
{
    const char *b = strrchr(name, '/');
    return b ? b + 1 : name;
}

const uint8_t *vec_asset_own(const char *name, uint32_t *size)
{
    unsigned i;
    const char *b;
    if (!name)
        return NULL;
    b = strrchr(name, '/');
    b = b ? b + 1 : name;
    for (i = 0; i < sizeof(s_own) / sizeof(s_own[0]); i++)
        if (!strcmp(b, s_own[i].name)) {
            *size = (uint32_t)(s_own[i].end - s_own[i].data);
            return s_own[i].data;
        }
    return NULL;
}

int vec_asset_wants(const char *name)
{
#ifdef VEC_HARNESS
    if (getenv("VEC_NO_ASSETS"))   /* to dump the game's own file */
        return 0;
#endif
    name = basename_of(name);
    return !strcmp(name, "banner_1024.png") || !strcmp(name, "banner_2048.png") ||
           !strcmp(name, "credits_eng.xml") || !strcmp(name, "credits_rus.xml");
}

/* The port's line in the credits, first after the title, as the game's
 * own entries: <SubCaption value="ROLE"> <str value="NAME"/>. */
static const char CREDITS_PORT[] =
    "\n\n<SubCaption value=\"PORTED TO PS VITA BY\">\n<str value=\"FRANCISCOCLOU\"/>\n</SubCaption>\n";

static uint8_t *credits_with_port(const uint8_t *data, uint32_t size, uint32_t *out_size)
{
    static const char tag[] = "</Caption>";
    const uint8_t *at = NULL;
    uint8_t *out;
    uint32_t i, cut, add = (uint32_t)sizeof(CREDITS_PORT) - 1;
    for (i = 0; i + sizeof(tag) - 1 <= size; i++)
        if (!memcmp(data + i, tag, sizeof(tag) - 1)) {
            at = data + i;
            break;
        }
    if (!at || !(out = malloc(size + add)))
        return NULL;
    cut = (uint32_t)(at - data) + (uint32_t)sizeof(tag) - 1;
    memcpy(out, data, cut);
    memcpy(out + cut, CREDITS_PORT, add);
    memcpy(out + cut + add, data + cut, size - cut);
    *out_size = size + add;
    return out;
}

static uint8_t *decode_rgba(const uint8_t *data, uint32_t size, png_image *img)
{
    uint8_t *px;
    memset(img, 0, sizeof(*img));
    img->version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(img, data, size))
        return NULL;
    img->format = PNG_FORMAT_RGBA;
    if (!(px = malloc(PNG_IMAGE_SIZE(*img))) || !png_image_finish_read(img, NULL, px, 0, NULL)) {
        free(px);
        png_image_free(img);
        return NULL;
    }
    return px;
}

/* Blend the overlay over the game's banner, scaled to its size. */
static uint8_t *compose_banner(const uint8_t *data, uint32_t size, uint32_t *out_size)
{
    png_image bi, oi;
    uint8_t *bp, *op = NULL, *out = NULL;
    png_alloc_size_t n = 0;
    uint32_t x, y;

    if (!(bp = decode_rgba(data, size, &bi)))
        return NULL;
    op = decode_rgba(vec_asset_banner_overlay,
                     (uint32_t)(vec_asset_banner_overlay_end - vec_asset_banner_overlay), &oi);
    if (!op)
        goto done;
    for (y = 0; y < bi.height; y++)
        for (x = 0; x < bi.width; x++) {
            const uint8_t *o = op + 4 * ((size_t)(y * oi.height / bi.height) * oi.width +
                                         x * oi.width / bi.width);
            uint8_t *b = bp + 4 * ((size_t)y * bi.width + x);
            int c;
            for (c = 0; c < 3; c++)
                b[c] = (uint8_t)((o[c] * o[3] + b[c] * (255 - o[3])) / 255);
            if (o[3] > b[3])
                b[3] = o[3];
        }
    bi.format = PNG_FORMAT_RGBA;
    if (!png_image_write_to_memory(&bi, NULL, &n, 0, bp, 0, NULL) || !(out = malloc(n)) ||
        !png_image_write_to_memory(&bi, out, &n, 0, bp, 0, NULL)) {
        free(out);
        out = NULL;
    } else {
        *out_size = (uint32_t)n;
    }
done:
    free(bp);
    free(op);
    return out;
}

uint8_t *vec_asset_patch(const char *name, const uint8_t *data, uint32_t size, uint32_t *out_size)
{
    uint8_t *out;
    if (!strncmp(basename_of(name), "credits_", 8)) {
        out = credits_with_port(data, size, out_size);
        LOGI("assets: %s %s", basename_of(name), out ? "with the port's credit" : "left as is (no caption)");
        return out;
    }
    out = compose_banner(data, size, out_size);
    LOGI("assets: %s %s", basename_of(name), out ? "with the port's overlay" : "left as is (decode failed)");
    return out;
}
