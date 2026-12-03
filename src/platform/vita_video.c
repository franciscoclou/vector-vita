/* Full-screen video for s3eVideo, with sceAvPlayer.
 *
 * vec_plat_video_play() plays a file to the end (or until skipped) before
 * it returns, drawing straight to the screen with vitaGL. The game asked for
 * the video and waits for its stop callback anyway, so blocking inside
 * s3eVideoPlay loses nothing and keeps the game's GL frame untouched.
 *
 * Frames: sceAvPlayer decodes into GPU memory we hand it (gpu_alloc, from
 * a CDRAM pool set aside before vitaGL starts) as
 * YVU420 two-plane (NV21). Each frame is shown by pointing a vitaGL
 * texture's GXM descriptor at it (sceGxmTextureInitLinear with
 * YVU420P2_CSC1, which the GPU samples as RGB), as other Vita ports do: no
 * copy. Textures rotate so the GPU never reads a frame the decoder reuses.
 *
 * GL state: cocos2d caches the bound program, texture and enabled attribs,
 * so everything changed here is put back. The quad uses attribute slots 6
 * and 7, which cocos2d never enables.
 *
 * Audio goes to its own port from a thread (the game's mixer keeps the BGM
 * port). A fresh touch or Cross/Circle/Start skips.
 */
#include "platform/platform.h"
#include "platform/log.h"

#include <psp2/audioout.h>
#include <psp2/avplayer.h>
#include <psp2/ctrl.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/touch.h>
#include <vitaGL.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCREEN_W 960
#define SCREEN_H 544
#define NTEX 5
/* Frames the decoder keeps in flight. With 5 the player asked for 14 MiB
 * on top of its 3.8 MB workspace and overflowed the 16 MB pool on the Vita
 * (no frame was ever decoded); 3 still leaves the GPU two frames to finish
 * reading one before the decoder reuses it. */
#define NFRAMEBUF 3
#define ATTR_POS 6
#define ATTR_UV  7
#define AUDIO_GRAIN 1024

void vec_plat_log_free_memory(const char *when);   /* vita.c */

static SceAvPlayerHandle s_player;
static volatile int s_audio_run;
static volatile int s_audio_frames;

/* --- sceAvPlayer memory --------------------------------------------------- */

static void *mem_alloc(void *arg, uint32_t align, uint32_t size)
{
    void *p = memalign(align, size);
    if (!p)
        LOGE("video: no memory for a %u byte player allocation", (unsigned)size);
    return p;
}

static void mem_free(void *arg, void *p)
{
    free(p);
}

/* Frames: the hardware decoder writes into physically contiguous video
 * memory (CDRAM). vitaGL takes all of CDRAM when it starts, so POOL_SIZE is
 * set aside first (vec_video_reserve, before vglInit) and mapped for the
 * GPU after (vec_video_map). A 960x540 frame is ~1 MB with its alignment;
 * the decoder asks for a handful. One video plays at a time, so the pool is
 * a bump allocator that starts over when everything has been freed.
 * Earlier tries: a memblock of our own after vglInit (no CDRAM left,
 * 0x80024309), vitaGL's pools (the decoder produced no frame). Those all
 * failed for another reason too: vitaGL had taken every byte of phycont
 * memory, which the decoders need (vec_plat_gl_init leaves them some). */
/* 24 MB: 16 was too small for the player's first request (see NFRAMEBUF).
 * vitaGL still gets 88 MB of CDRAM, far more than the game's textures. */
#define POOL_SIZE (24 * 1024 * 1024)

static uint8_t *s_pool;
static uint32_t s_pool_used;
static int s_pool_live, s_pool_mapped;

void vec_video_reserve(void)
{
    SceUID block = sceKernelAllocMemBlock("vec_video_pool", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                          POOL_SIZE, NULL);
    void *base = NULL;
    if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0) {
        LOGW("video: no CDRAM for the video pool (%#x)", (unsigned)block);
        return;
    }
    s_pool = base;
}

void vec_video_map(void)
{
    int r;
    if (!s_pool || s_pool_mapped)
        return;
    r = sceGxmMapMemory(s_pool, POOL_SIZE, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE);
    s_pool_mapped = r >= 0;
    LOGI("video: %d MB of CDRAM set aside for video (map %#x)", POOL_SIZE >> 20, (unsigned)r);
}

/* The hardware codec engine cannot use CDRAM: given the pool's memory the
 * player logged "Vdec Codec Engine cannot be Opened, 0x80020001
 * [0x61300000 0xe00000]" (a 14 MiB request) and stopped with no frame.
 * So every request gets a physically contiguous main memory block of its
 * own (phycont, vita.c leaves it free), mapped for the GPU, which reads
 * the frames; the CDRAM pool is only a fallback. */
#define MAX_BLOCKS 16
static struct { void *base; SceUID uid; uint32_t size; } s_blocks[MAX_BLOCKS];

static void *phycont_alloc(uint32_t align, uint32_t size)
{
    uint32_t sz = (size + 0xfffff) & ~0xfffffu;   /* phycont blocks come in MB */
    void *base = NULL;
    SceUID uid;
    int i;
    if (align > 0x100000)
        return NULL;
    for (i = 0; i < MAX_BLOCKS && s_blocks[i].base; i++) {}
    if (i == MAX_BLOCKS)
        return NULL;
    uid = sceKernelAllocMemBlock("vec_video", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, sz, NULL);
    if (uid < 0 || sceKernelGetMemBlockBase(uid, &base) < 0) {
        LOGW("video: no phycont block of %u KB (%#x)", (unsigned)(sz >> 10), (unsigned)uid);
        if (uid >= 0)
            sceKernelFreeMemBlock(uid);
        return NULL;
    }
    if (sceGxmMapMemory(base, sz, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE) < 0) {
        sceKernelFreeMemBlock(uid);
        return NULL;
    }
    s_blocks[i].base = base;
    s_blocks[i].uid = uid;
    s_blocks[i].size = sz;
    LOGI("video: decoder took %u KB of phycont (align %#x)", (unsigned)(size >> 10), (unsigned)align);
    return base;
}

static void *gpu_alloc(void *arg, uint32_t align, uint32_t size)
{
    uint32_t at;
    void *p;
    if (align < 0x40000)
        align = 0x40000;
    if ((p = phycont_alloc(align, size)))
        return p;
    at = (s_pool_used + align - 1) & ~(align - 1);
    if (!s_pool || !s_pool_mapped || at + size > POOL_SIZE) {
        LOGE("video: pool cannot take a %u byte frame (%u of %u used)", (unsigned)size,
             (unsigned)s_pool_used, (unsigned)POOL_SIZE);
        return NULL;
    }
    s_pool_used = at + size;
    s_pool_live++;
    LOGI("video: decoder took %u KB of the CDRAM pool (align %#x, %u KB used)", (unsigned)(size >> 10),
         (unsigned)align, (unsigned)(s_pool_used >> 10));
    return s_pool + at;
}

static void gpu_free(void *arg, void *p)
{
    int i;
    if (!p)
        return;
    glFinish();   /* the GPU may still be reading it */
    for (i = 0; i < MAX_BLOCKS; i++) {
        if (s_blocks[i].base == p) {
            sceGxmUnmapMemory(p);
            sceKernelFreeMemBlock(s_blocks[i].uid);
            s_blocks[i].base = NULL;
            return;
        }
    }
    if (--s_pool_live <= 0) {
        s_pool_live = 0;
        s_pool_used = 0;
    }
}

/* The player's own events, to see why a video stops. */
static void on_event(void *p, int32_t id, int32_t source, void *data)
{
    LOGI("video: player event %d (source %d)", (int)id, (int)source);
}

/* --- audio ---------------------------------------------------------------- */

static int audio_thread(SceSize args, void *argp)
{
    SceAvPlayerFrameInfo f;
    int port = -1, rate = 0, chans = 0;

    while (s_audio_run) {
        if (!sceAvPlayerIsActive(s_player) || !sceAvPlayerGetAudioData(s_player, &f) || !f.pData) {
            sceKernelDelayThread(1000);
            continue;
        }
        if (port < 0 || (int)f.details.audio.sampleRate != rate || f.details.audio.channelCount != chans) {
            if (port >= 0)
                sceAudioOutReleasePort(port);
            rate = (int)f.details.audio.sampleRate;
            chans = f.details.audio.channelCount;
            port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, AUDIO_GRAIN, rate,
                                       chans == 1 ? SCE_AUDIO_OUT_MODE_MONO : SCE_AUDIO_OUT_MODE_STEREO);
            if (port < 0) {
                LOGW("video: no audio port (%#x)", (unsigned)port);
                port = -1;
                continue;
            }
        }
        sceAudioOutOutput(port, f.pData);
        s_audio_frames++;
    }
    if (port >= 0)
        sceAudioOutReleasePort(port);
    return sceKernelExitDeleteThread(0);
}

/* --- drawing -------------------------------------------------------------- */

static GLuint s_prog, s_tex[NTEX];
static SceGxmTexture *s_gxm[NTEX];

static const char *s_vs =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() { v_uv = a_uv; gl_Position = vec4(a_pos, 0.0, 1.0); }\n";
static const char *s_fs =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv); }\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok)
        LOGE("video: %s shader did not compile", type == GL_VERTEX_SHADER ? "vertex" : "fragment");
    return s;
}

/* Once: the program and the textures are kept for the next video. */
static int setup_gl(void)
{
    GLint ok = 0;
    int i;
    if (s_prog)
        return 0;
    s_prog = glCreateProgram();
    glAttachShader(s_prog, compile(GL_VERTEX_SHADER, s_vs));
    glAttachShader(s_prog, compile(GL_FRAGMENT_SHADER, s_fs));
    glBindAttribLocation(s_prog, ATTR_POS, "a_pos");
    glBindAttribLocation(s_prog, ATTR_UV, "a_uv");
    glLinkProgram(s_prog);
    glGetProgramiv(s_prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        LOGE("video: program did not link");
        glDeleteProgram(s_prog);
        s_prog = 0;
        return -1;
    }
    glGenTextures(NTEX, s_tex);
    for (i = 0; i < NTEX; i++) {
        glBindTexture(GL_TEXTURE_2D, s_tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        s_gxm[i] = vglGetGxmTexture(GL_TEXTURE_2D);
    }
    return 0;
}

static void draw(int tex, uint32_t w, uint32_t h)
{
    /* Letterboxed, aspect kept. */
    float sx = 1.0f, sy = 1.0f;
    float pos[8], uv[8] = { 0, 1, 1, 1, 0, 0, 1, 0 };
    if (w && h) {
        float va = (float)w / (float)h, sa = (float)SCREEN_W / SCREEN_H;
        if (va > sa)
            sy = sa / va;
        else
            sx = va / sa;
    }
    pos[0] = -sx; pos[1] = -sy; pos[2] = sx; pos[3] = -sy;
    pos[4] = -sx; pos[5] = sy;  pos[6] = sx; pos[7] = sy;

    glUseProgram(s_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_tex[tex]);
    glUniform1i(glGetUniformLocation(s_prog, "u_tex"), 0);
    glEnableVertexAttribArray(ATTR_POS);
    glEnableVertexAttribArray(ATTR_UV);
    glVertexAttribPointer(ATTR_POS, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glVertexAttribPointer(ATTR_UV, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(ATTR_POS);
    glDisableVertexAttribArray(ATTR_UV);
}

/* --- skipping ------------------------------------------------------------- */

/* A new press: inputs already held when the video starts are ignored until
 * they are let go. */
static int skip_requested(void)
{
    static uint32_t prev_buttons;
    static int prev_touch;
    SceCtrlData pad;
    SceTouchData touch;
    uint32_t buttons = 0, pressed;
    int touching = 0, skip;

    if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0)
        buttons = pad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_START);
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) > 0)
        touching = touch.reportNum > 0;
    pressed = buttons & ~prev_buttons;
    skip = pressed || (touching && !prev_touch);
    prev_buttons = buttons;
    prev_touch = touching;
    return skip;
}

/* --- playback ------------------------------------------------------------- */

int vec_plat_video_play(const char *path)
{
    static int module_loaded;
    SceAvPlayerInitData init;
    SceAvPlayerFrameInfo frame;
    char clean[512];
    int r, wait;
    /* Defaults in case vitaGL does not answer a query (it rejects
     * GL_SCISSOR_BOX, so the box is never touched here). */
    GLint prog = 0, tex = 0, active = GL_TEXTURE0, fb = 0;
    GLint viewport[4] = { 0, 0, SCREEN_W, SCREEN_H };
    GLfloat clear[4] = { 0, 0, 0, 1 };
    SceUID audio = -1;
    GLboolean depth, scissor, cull, blend;
    int cur = -1, next = 0, frames = 0, skipped = 0;
    uint32_t vw = 0, vh = 0;

    if (!module_loaded) {
        if (sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER) < 0) {
            LOGE("video: cannot load the AvPlayer module");
            return -1;
        }
        module_loaded = 1;
    }

    /* Save what cocos2d expects to find. */
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    depth = glIsEnabled(GL_DEPTH_TEST);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    cull = glIsEnabled(GL_CULL_FACE);
    blend = glIsEnabled(GL_BLEND);

    if (setup_gl() < 0)
        goto restore_fail;

    vec_plat_log_free_memory("before the video player starts");
    memset(&init, 0, sizeof(init));
    init.memoryReplacement.allocate = mem_alloc;
    init.memoryReplacement.deallocate = mem_free;
    init.memoryReplacement.allocateTexture = gpu_alloc;
    init.memoryReplacement.deallocateTexture = gpu_free;
    init.eventReplacement.eventCallback = on_event;
    init.debugLevel = 0;
    init.basePriority = 0xa0;
    init.numOutputVideoFrameBuffers = NFRAMEBUF;
    init.autoStart = 1;
    s_player = sceAvPlayerInit(&init);
    /* The handle is a pointer (0x81xxxxxx on the Vita), so it reads as
     * negative: only 0 and the player's own error codes (0x806Axxxx)
     * are failures. */
    if (!s_player || ((uint32_t)s_player & 0xffff0000u) == 0x806a0000u) {
        LOGE("video: sceAvPlayerInit failed (%#x)", (unsigned)s_player);
        goto restore_fail;
    }
    /* "ux0:data/vector/./video/intro.mp4" -> "ux0:data/vector/video/intro.mp4" */
    {
        char *p;
        snprintf(clean, sizeof(clean), "%s", path);
        while ((p = strstr(clean, "/./")))
            memmove(p, p + 2, strlen(p + 2) + 1);
    }
    r = sceAvPlayerAddSource(s_player, clean);
    if (r < 0) {
        LOGE("video: cannot open %s (%#x)", clean, (unsigned)r);
        sceAvPlayerClose(s_player);
        goto restore_fail;
    }
    /* The source opens asynchronously: wait for the player to start. */
    for (wait = 0; wait < 300 && !sceAvPlayerIsActive(s_player); wait++)
        sceKernelDelayThread(10000);
    LOGI("video: playing %s (active after %d ms)", clean, wait * 10);

    s_audio_run = 1;
    audio = sceKernelCreateThread("vec_video_audio", audio_thread, 0x10000100, 0x10000, 0,
                                  SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (audio >= 0)
        sceKernelStartThread(audio, 0, NULL);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, SCREEN_W, SCREEN_H);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 1);
    skip_requested();   /* take note of what is already held */

    s_audio_frames = 0;
    {
    uint64_t last_frame = vec_plat_time_us();
    int stalled = 0;
    while (sceAvPlayerIsActive(s_player)) {
        uint64_t now = vec_plat_time_us();
        /* A decoder that stops producing frames with the player still
         * active would leave the game behind a still picture for good. */
        if (now - last_frame > 5000000) {
            LOGW("video: no new frame for 5 s (%d video, %d audio frames); stopping it", frames,
                 (int)s_audio_frames);
            stalled = 1;
            break;
        }
        if (sceAvPlayerGetVideoData(s_player, &frame) && frame.pData) {
            last_frame = now;
            vw = frame.details.video.width;
            vh = frame.details.video.height;
            sceGxmTextureInitLinear(s_gxm[next], frame.pData, SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1,
                                    vw, vh, 0);
            sceGxmTextureSetMinFilter(s_gxm[next], SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(s_gxm[next], SCE_GXM_TEXTURE_FILTER_LINEAR);
            cur = next;
            next = (next + 1) % NTEX;
            frames++;
        }
        glClear(GL_COLOR_BUFFER_BIT);
        if (cur >= 0)
            draw(cur, vw, vh);
        vglSwapBuffers(GL_FALSE);
        vec_plat_video_tick();
        if (skip_requested()) {
            skipped = 1;
            break;
        }
    }
    if (stalled)
        skipped = 1;   /* what the game gets: as if skipped */
    }
    LOGI("video: %s after %d frames (%ux%u)", skipped ? "skipped" : "finished", frames,
         (unsigned)vw, (unsigned)vh);

    s_audio_run = 0;
    if (audio >= 0)
        sceKernelWaitThreadEnd(audio, NULL, NULL);
    sceAvPlayerStop(s_player);
    sceAvPlayerClose(s_player);
    s_player = 0;
    glClear(GL_COLOR_BUFFER_BIT);
    vglSwapBuffers(GL_FALSE);

    /* Back to the game's state. */
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fb);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glClearColor(clear[0], clear[1], clear[2], clear[3]);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND);
    glUseProgram((GLuint)prog);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    glActiveTexture((GLenum)active);
    /* Nothing decoded: let the game take its "no video" path. */
    return frames || skipped ? 0 : -1;

restore_fail:
    glUseProgram((GLuint)prog);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    glActiveTexture((GLenum)active);
    return -1;
}
