#ifndef VEC_PLATFORM_H
#define VEC_PLATFORM_H

/* The few things the loader and the s3e shims need from the machine they
 * run on, implemented by src/platform/vita.c (kubridge, vitaGL, sceCtrl/Touch).
 * Everything in src/s3e/ and src/loader/ is otherwise plain C + stdio.
 */

#include <stdint.h>

/* Root of the game's data (rom://). ram:// is <root>/ram. */
extern char vec_data_dir[256];

/* Map 'text_size' RX bytes at 'addr' followed by 'data_size' RW bytes.
 * Returns the actual base (addr, or wherever the host put it), 0 on error. */
uintptr_t vec_plat_map_image(uintptr_t addr, uint32_t text_size, uint32_t data_size);
/* Copy into the RX mapping, then make it visible to instruction fetch. */
void vec_plat_write_text(void *dst, const void *src, uint32_t len);
void vec_plat_flush(void *addr, uint32_t len);

uint64_t vec_plat_time_us(void);
void vec_plat_sleep_us(uint32_t us);

/* Called first thing on every thread the game creates (s3eThread), so the
 * platform can keep them off the main game thread's core. */
void vec_plat_worker_thread(void);

/* A stable identifier for this device, as a hex string. The game refuses
 * to start (it flags its save as hacked) when the device ID is empty. */
const char *vec_plat_device_id(void);

/* Graphics: bring up a GLES2-capable context of the given size, present a
 * frame, and look up GL entry points by name (hardfp/native ABI). */
void  vec_plat_gl_init(int width, int height);
void  vec_plat_swap(void);
void *vec_plat_gl_proc(const char *name);
/* Free GPU-usable memory in KB (VRAM, RAM), for diagnostics; 0 if unknown. */
void vec_plat_gl_mem_free(uint32_t *vram_kb, uint32_t *ram_kb);

/* Audio: start a thread that keeps calling fill() for blocks of
 * interleaved stereo 16-bit frames at the given rate, in real time. */
typedef void (*vec_audio_fill)(int16_t *out, int frames);
void vec_plat_audio_start(int rate, vec_audio_fill fill);

/* How many times the game has come back after being suspended (the PS
 * button, or the power button and back), counted since boot. The game
 * gets no warning before; this tells it afterwards. Main thread. */
uint32_t vec_plat_resumes(void);

/* Open a web page in the system browser (the Vita's, over the game). */
void vec_plat_open_url(const char *url);

/* Video: play a file full screen to its end, or until the player skips it,
 * then return 0; -1 if it cannot be played. Blocks; main thread only. */
int vec_plat_video_play(const char *path);
void vec_plat_video_tick(void);   /* keep the screen lit while a video plays */

/* Input, sampled once per s3eDeviceYield. Coordinates are in surface
 * pixels. buttons uses the VEC_BTN_* bits. */
#define VEC_MAX_TOUCH 12
typedef struct vec_input {
    uint32_t buttons;
    int lx, ly;              /* left stick, -128..127, 0 = centred */
    int touch_count;
    struct { int id, x, y; } touch[VEC_MAX_TOUCH];
} vec_input;
enum {
    VEC_BTN_UP = 1 << 0, VEC_BTN_DOWN = 1 << 1, VEC_BTN_LEFT = 1 << 2, VEC_BTN_RIGHT = 1 << 3,
    VEC_BTN_CROSS = 1 << 4, VEC_BTN_CIRCLE = 1 << 5, VEC_BTN_SQUARE = 1 << 6,
    VEC_BTN_TRIANGLE = 1 << 7, VEC_BTN_L = 1 << 8, VEC_BTN_R = 1 << 9,
    VEC_BTN_START = 1 << 10, VEC_BTN_SELECT = 1 << 11,
};
void vec_plat_input(vec_input *out);

#endif
