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

/* Main menu (builder 0x4a079de0, MainScene init; docs/RE_NOTES.md
 * "Main menu buttons"): the FOLLOW US label is never added, so cocos2d
 * frees it with the frame's autorelease pool. The buttons cannot go this
 * way: their images live in a shared sprite batch, so a button left out
 * of its menu still shows (it only stops taking touches), and the scene
 * keeps some of them (Facebook and Twitter in its button list, used later
 * by 0x4a076bbc). menu.c hides those instead. */
/* Fonts: at boot the game extracts its fonts from fonts.dz into the
 * writable drive (Fonts/, which FreeType reads as files: the CJK ones are
 * 14 + 3.5 + 2 MB) and reads them from there afterwards. The old-version
 * cleanup 0x4a0e1e90 deletes "./Fonts/" first on every Android launch, so
 * each boot unpacked them again: ~8 s of LZMA on the Vita. The delete goes;
 * the other files it removes are of older versions. */
static const vec_patch s_patches[] = {
    { "keep extracted fonts", 0x4a0e1edc, 0xebfc7a17 /* bl s3eFileDeleteDirectory */, 0xe1a00000 /* nop */ },
    { "no FOLLOW US", 0x4a07be00, 0xe12fff33 /* blx r3 (addChild) */, 0xe1a00000 /* nop */ },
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
    vec_menu_install();
}
