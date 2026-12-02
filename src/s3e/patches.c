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
/* Labels (docs/RE_NOTES.md "Label rendering"): cocos2d's Marmalade
 * BitmapDC::openFont (0x4a1e76b4) keeps one FT_Face and calls FT_New_Face
 * (0x4a1f8be4) again whenever the font name OR the size differs from the
 * previous label's. The Tricks shop alternates sizes, so every label
 * reloaded and re-parsed Play-Bold.ttf from the disk: ~90 times per visit,
 * a 16 s freeze. The caller, getBitmap (0x4a1e9fac), sets the size itself
 * after openFont on that path (FT_Select_Charmap + FT_Set_Pixel_Sizes), so
 * the face is kept when only the size changed. Its own fast path skips
 * those calls when name and size match m_fontSize, so the new size is
 * still recorded:
 *   0x4a1e7814  ldr r6,[r4,#32]   ->  str r7,[r4,#32]   (m_fontSize = size)
 *   0x4a1e7818  subs r6,r6,r7     ->  mov r6,#0         (no reload)
 *   0x4a1e781c  movne r6,#1       ->  nop
 * then the original code frees the basename temporary and returns r6 (0). */
static const vec_patch s_patches[] = {
    { "keep extracted fonts", 0x4a0e1edc, 0xebfc7a17 /* bl s3eFileDeleteDirectory */, 0xe1a00000 /* nop */ },
    { "no FOLLOW US", 0x4a07be00, 0xe12fff33 /* blx r3 (addChild) */, 0xe1a00000 /* nop */ },
    { "font kept across sizes 1/3", 0x4a1e7814, 0xe5946020 /* ldr r6,[r4,#32] */, 0xe5847020 /* str r7,[r4,#32] */ },
    { "font kept across sizes 2/3", 0x4a1e7818, 0xe0566007 /* subs r6,r6,r7 */, 0xe3a06000 /* mov r6,#0 */ },
    { "font kept across sizes 3/3", 0x4a1e781c, 0x13a06001 /* movne r6,#1 */, 0xe1a00000 /* nop */ },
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
    vec_derbh_install(mod);
    vec_menu_install();
    vec_controls_install();
}
