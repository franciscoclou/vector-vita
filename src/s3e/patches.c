/* Patches to the game's code, applied after loading and before the entry
 * point runs. Every address is a link-time address in Vector 1.2.0
 * (versionCode 5000101), whose .s3e make_game_data.py checks by SHA-256.
 * Each patch also checks that the word it replaces is still the expected
 * original instruction, so a different image is left alone instead of
 * being corrupted. Same mechanism as Shadow Fight 2's patches.c.
 */
#include "s3e/s3e_internal.h"
#include "loader/s3e_loader.h"
#include "platform/platform.h"

typedef struct {
    const char *name;
    uint32_t link;       /* link-time address of the instruction */
    uint32_t orig, patched;
} vec_patch;

/* home label: the main menu builder 0x4a079de0 makes one "home" label,
 * "home_stars" when FUN_4a18dc80 (OS Bada, or s3eDeviceGetInt(25) ==
 * 1234567890) or FUN_4a18dd28 (OS Windows) holds, "home_records" when
 * FUN_4a18dccc (OS iPhone) holds, and then uses it unconditionally. On
 * Android (OS 19) neither branch runs and it calls through an
 * uninitialised stack slot: a fault in the harness right after the intro.
 * Android has no Game Center, so it gets the stars label: the beq that
 * skips that branch when FUN_4a18dc80 is false becomes a no-op. */
static const vec_patch s_patches[] = {
    { "home label", 0x4a07c1a4, 0x0a0004f5 /* beq 0x4a07d580 */, 0xe1a00000 /* nop */ },
};

void vec_apply_patches(const vec_s3e_module *mod)
{
    size_t i;
    for (i = 0; i < sizeof(s_patches) / sizeof(s_patches[0]); i++) {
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
