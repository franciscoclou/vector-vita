/* Patches to the game's code, applied after loading and before the entry
 * point runs. Every address is a link-time address in Vector 1.2.0
 * (versionCode 5000101), whose .s3e make_game_data.py checks by SHA-256.
 * Each patch also checks that the word it replaces is still the expected
 * original instruction, so a different image is left alone instead of
 * being corrupted. Same mechanism as Shadow Fight 2's patches.c.
 */
#include "s3e/s3e_internal.h"
#include "s3e/game.h"
#include "loader/s3e_loader.h"
#include "platform/platform.h"

typedef struct {
    const char *name;
    uint32_t link;       /* link-time address of the instruction */
    uint32_t orig, patched;
} vec_patch;

/* None for now. The main menu's home label crash (0x4a07c348) was the
 * shim reporting the wrong OS id; see device.c s3eDeviceGetInt. */
static const vec_patch s_patches[] = {
    { NULL, 0, 0, 0 },
};

uintptr_t vec_game_delta;

void vec_game_init(const vec_s3e_module *mod)
{
    vec_game_delta = mod->base - mod->hdr.base;
}

void vec_apply_patches(const vec_s3e_module *mod)
{
    size_t i;
    vec_game_init(mod);
    for (i = 0; s_patches[i].name; i++) {
        const vec_patch *p = &s_patches[i];
        uint32_t *at = (uint32_t *)(mod->base + (p->link - mod->hdr.base));
        if (*at != p->orig) {
            LOGW("patch %s: %#x holds %#x, not %#x; skipped", p->name,
                 (unsigned)p->link, (unsigned)*at, (unsigned)p->orig);
            continue;
        }
        vec_plat_write_text(at, &p->patched, sizeof(uint32_t));
        vec_plat_flush(at, sizeof(uint32_t));
        LOGI("patch %s applied at %#x", p->name, (unsigned)p->link);
    }
}
