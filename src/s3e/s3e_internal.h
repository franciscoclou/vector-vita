#ifndef VEC_S3E_INTERNAL_H
#define VEC_S3E_INTERNAL_H

/* Shared declarations for the s3e shims that replace libs3e_android.so.
 *
 * Calling convention: the game is armeabi-v7a **softfp** (floats travel in
 * core registers), while vitasdk builds hardfp. Integer-only signatures are
 * identical under both, but every shim the game calls with a float argument
 * must be SOFTFP, and so must every game callback we call that takes or
 * returns a float.
 *
 * The Shadow Fight 2 port (../com.nekki.shadowfight_*) has working shims for
 * 337 of Vector's 344 imports. Bring them over one subsystem at a time with
 * s/sf_/vec_/g; s/SF_/VEC_/g, and declare their hooks here.
 */

#include <stddef.h>
#include <stdint.h>
#include "platform/log.h"

#define SOFTFP __attribute__((pcs("aapcs")))

typedef struct vec_export {
    const char *name;
    void *fn;
} vec_export;
#define VEC_EXPORT(fn) { #fn, (void *)(fn) }

#define VEC_SCREEN_W 960
#define VEC_SCREEN_H 544

typedef int32_t s3eResult;   /* S3E_RESULT_SUCCESS = 0, ERROR = 1 */
#define S3E_RESULT_SUCCESS 0
#define S3E_RESULT_ERROR   1

/* Game callbacks: int32 (*)(void *systemData, void *userData). */
typedef int32_t (*s3eCallback)(void *system_data, void *user_data);

/* --- imports.c --- */
void *vec_import_resolve(const char *name);
void *vec_import_stub(int index, const char *name);

/* --- device.c --- */
void vec_device_init(const char *embedded_config);   /* before the entry point */
uint64_t vec_time_ms(void);
int  vec_quit_requested(void);

/* --- file.c --- */
void *vec_file_load(const char *name, uint32_t *size);   /* whole file, malloc'd */
void vec_file_sync(void);   /* wait for the deferred writes to reach the disk */
void vec_file_queue_append(const char *path, uint8_t *data, uint32_t len);   /* writer thread, takes data */
int  vec_file_disk_path(const char *name, char *out, size_t n);   /* 0 if a file is there */
void vec_file_frame_report(int slow);   /* prof.c, once per frame */
void *vec_calltime_wrap(const char *name, void *fn);   /* calltime.c (VEC_CALLTIME builds) */
void vec_calltime_frame_report(int slow);   /* calltime.c, once per frame */

/* --- video.c --- */
void vec_video_poll(void);   /* main thread: deliver the stop callback */

/* --- gl.c --- */
void vec_gl_init(void);
void *vec_gl_trace(const char *name, void *fn);   /* fn behind a GL error check */

/* --- input.c --- */
void vec_input_poll(void);   /* main thread, once per yield */

/* --- sound.c --- */
void vec_sound_poll(void);   /* main thread: deliver queued audio callbacks */

/* --- billing.c --- */
int  vec_billing_ext(uint32_t hash, void *table, uint32_t size);   /* 1 if provided */
void vec_billing_poll(void);   /* main thread: deliver the purchase callback */

/* --- patches.c --- */
struct vec_s3e_module;
void vec_apply_patches(const struct vec_s3e_module *mod);   /* before the entry point */
void vec_derbh_install(const struct vec_s3e_module *mod);   /* derbh.c, from vec_apply_patches */

/* --- prof.c --- */
enum { VEC_PROF_SHADER, VEC_PROF_LINK, VEC_PROF_TEXTURE, VEC_PROF_FOPEN, VEC_PROF_FREAD,
       VEC_PROF_DECOMP, VEC_PROF_DINIT, VEC_PROF_SWAP, VEC_PROF_N };
void vec_prof_add(int cat, uint64_t us, uint32_t bytes);
void vec_prof_frame(void);   /* once per presented frame */
void vec_compress_frame(void);   /* compress.c: queue the LZMA cache's new streams */

/* --- assets.c --- */
int vec_asset_wants(const char *name);   /* a game file the port changes */
const uint8_t *vec_asset_own(const char *name, uint32_t *size);   /* a file only the port has */
/* The changed file (malloc'd), or NULL to keep the original. */
uint8_t *vec_asset_patch(const char *name, const uint8_t *data, uint32_t size, uint32_t *out_size);

/* --- menu.c --- */
void vec_menu_install(void);   /* after the image is loaded, before the entry */
void vec_controls_install(void);   /* controls.c: the Options dialog's Controls page */
int  vec_controls_blocks_touch(int x, int y);   /* controls.c: a touch the page swallows */
int  vec_controls_key(int toggle, int back);   /* controls.c: a button press in the Options dialog */
int  vec_controls_pause_key(int toggle, int back);   /* controls.c: a button press in the pause menu */
void *vec_keypad_find(uint32_t vtable_link);   /* input.c: the keypad delegate of that class, or NULL */
void vec_input_send_key(int32_t key);            /* input.c: a key press, straight to the game */
void vec_input_tap(int x, int y);                /* input.c: a tap at x, y (960x544) next poll */
#define VEC_KEY_TAB_L 0x10001                    /* the port's pseudo-keys, for menupad.c only */
#define VEC_KEY_TAB_R 0x10002
int  vec_menupad_before(int32_t key);           /* menupad.c: 1 if it handled the menu key itself */
void vec_menupad_options_closed(void *dlg);     /* menupad.c: that OptionDialog is being destroyed */
int  vec_osexec_ext(uint32_t hash, void *table, uint32_t size);   /* 1 if provided */

/* --- thread.c --- */
int  vec_thread_is_main(void);

#endif
