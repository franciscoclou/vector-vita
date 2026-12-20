/* PS Vita implementation of platform.h. */
#include "platform/platform.h"
#include "platform/log.h"

#include <kubridge.h>
#include <psp2/appmgr.h>
#include <psp2/audioout.h>
#include <psp2/common_dialog.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/openpsid.h>
#include <psp2/message_dialog.h>
#include <psp2/power.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/touch.h>
#include <vitaGL.h>

void vec_video_reserve(void);   /* vita_video.c */
void vec_video_map(void);
void vec_plat_log_free_memory(const char *when);

#include <stdio.h>
#include <string.h>

/* Phycont memory vitaGL leaves free (of the ~26 MB free at boot): all of
 * it but 1 MB. sceAvPlayer's decoders take their working memory there,
 * and vita_video.c puts the player's frames and codec memory there too
 * (~17 MB for intro.mp4). */
#define VEC_VIDEO_PHYCONT (25 * 1024 * 1024)
/* Main memory vitaGL may take as its RAM pool (see vec_plat_gl_init). */
#define VEC_GL_RAM_POOL (48 * 1024 * 1024)
/* vitaGL's own (utils/mem_utils.h, not installed): vglInitExtended passes
 * it as the threshold, so vitaGL takes no common-dialog memory. */
#define SCE_KERNEL_MAX_MAIN_CDIALOG_MEM_SIZE 0x8C6000

void vec_plat_log_free_memory(const char *when)
{
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    sceKernelGetFreeMemorySize(&info);
    LOGI("free memory %s: user %d KB, cdram %d KB, phycont %d KB", when,
         info.size_user / 1024, info.size_cdram / 1024, info.size_phycont / 1024);
}

#ifndef SCE_KERNEL_MEMBLOCK_TYPE_USER_RX
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RX 0x0C20D050
#endif

char vec_data_dir[256] = "ux0:data/vector";

static int s_gl_inited;

static SceUID alloc_at(const char *name, SceKernelMemBlockType type, uintptr_t addr, uint32_t size)
{
    SceKernelAllocMemBlockKernelOpt opt;
    memset(&opt, 0, sizeof(opt));
    opt.size = sizeof(opt);
    opt.attr = 0x1;                 /* has fixed virtual base */
    opt.field_C = (SceUInt32)addr;
    return kuKernelAllocMemBlock(name, type, size, &opt);
}

uintptr_t vec_plat_map_image(uintptr_t addr, uint32_t text_size, uint32_t data_size)
{
    SceUID t = alloc_at("vec_text", SCE_KERNEL_MEMBLOCK_TYPE_USER_RX, addr, text_size);
    SceUID d = alloc_at("vec_data", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, addr + text_size, data_size);
    if (t < 0 || d < 0) {
        LOGE("kuKernelAllocMemBlock failed: text=%#x data=%#x", t, d);
        return 0;
    }
    return addr;
}

void vec_plat_write_text(void *dst, const void *src, uint32_t len)
{
    kuKernelCpuUnrestrictedMemcpy(dst, src, len);
}

void vec_plat_flush(void *addr, uint32_t len)
{
    kuKernelFlushCaches(addr, len);
}

uint64_t vec_plat_time_us(void)
{
    return sceKernelGetProcessTimeWide();
}

void vec_plat_sleep_us(uint32_t us)
{
    sceKernelDelayThread(us);
}

void vec_plat_worker_thread(void)
{
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_1);
}

/* The OpenPSID is unique per console and survives reinstalls, like the
 * Android ID the game gets on a phone. */
const char *vec_plat_device_id(void)
{
    static char id[33];
    SceKernelOpenPsId psid;
    int i;

    if (!id[0]) {
        memset(&psid, 0, sizeof(psid));
        sceKernelGetOpenPsId(&psid);
        for (i = 0; i < 16; i++)
            snprintf(id + i * 2, 3, "%02x", (unsigned char)psid.id[i]);
    }
    return id;
}

/* Resumes. An app is suspended without notice when the PS button takes the
 * player to LiveArea, or the power button puts the Vita to sleep; the
 * power callback then says it is back (APP_RESUME after LiveArea,
 * SYSTEM_RESUME after sleep: the non-system mask 0x00361180 has no
 * suspend flag). Power callbacks run only in a thread that waits with
 * callbacks enabled: this one, started on the first poll. */
static volatile uint32_t s_resumes;

static int power_cb(int notify_id, int count, int arg, void *common)
{
    (void)notify_id;
    (void)count;
    (void)common;
    if (arg & (SCE_POWER_CB_APP_RESUME | SCE_POWER_CB_SYSTEM_RESUME)) {
        s_resumes++;
        LOGI("power: resumed (%#x, process time %llu ms)", (unsigned)arg,
             (unsigned long long)(vec_plat_time_us() / 1000));
    }
    return 0;
}

static int power_thread(SceSize args, void *argp)
{
    SceUID cb;
    int r;
    (void)args;
    (void)argp;
    cb = sceKernelCreateCallback("vec_power_cb", 0, power_cb, NULL);
    r = cb < 0 ? cb : scePowerRegisterCallback(cb);
    if (r < 0) {
        LOGE("power callback: %#x; resumes go unnoticed", r);
        return 0;
    }
    for (;;)
        sceKernelDelayThreadCB(1000 * 1000);
    return 0;
}

uint32_t vec_plat_resumes(void)
{
    static int started;
    if (!started) {
        SceUID th = sceKernelCreateThread("vec_power", power_thread, 0x10000100, 0x4000, 0,
                                          SCE_KERNEL_CPU_MASK_USER_2, NULL);
        started = 1;
        if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0)
            LOGE("cannot start the power thread: %#x", th);
    }
    return s_resumes;
}

/* sceAudioOutOutput blocks until the previous block has played, so this
 * thread runs at exactly the output rate. */
#define AUDIO_GRAIN 1024

static vec_audio_fill s_audio_fill;
static int s_audio_rate;

static int audio_thread(SceSize args, void *argp)
{
    static int16_t buf[2][AUDIO_GRAIN * 2];
    int port, cur = 0;

    port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, AUDIO_GRAIN, s_audio_rate,
                               SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) {
        LOGE("sceAudioOutOpenPort failed: %#x", port);
        return 0;
    }
    for (;;) {
        s_audio_fill(buf[cur], AUDIO_GRAIN);
        sceAudioOutOutput(port, buf[cur]);
        cur ^= 1;
    }
    return 0;
}

void vec_plat_audio_start(int rate, vec_audio_fill fill)
{
    SceUID th;
    s_audio_fill = fill;
    s_audio_rate = rate;
    th = sceKernelCreateThread("vec_audio", audio_thread, 0x10000100, 0x10000, 0,
                               SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0)
        LOGE("cannot start the audio thread: %#x", th);
}

void vec_plat_gl_init(int width, int height)
{
    /* Small legacy pool (the game is GLES2, not immediate mode); the RAM
     * threshold leaves the rest of main memory to the game's heap. */
    /* Compiled shaders persist here, so only the first boot (and the first
     * sight of each effect) pays for SceShaccCg. */
    uint64_t t0 = vec_plat_time_us(), t1, t2;
    vglSetShaderCachePath("ux0:data/vector/shader_cache");
    vglSetupRuntimeShaderCompiler(SHARK_OPT_UNSAFE, SHARK_ENABLE, SHARK_ENABLE, SHARK_ENABLE);
    vec_video_reserve();   /* CDRAM for video, before vitaGL takes it all */
    t1 = vec_plat_time_us();
    /* vglInitExtended would take every free byte of phycont memory for
     * vitaGL's pool (its phycont threshold is 0). sceAvPlayer's hardware
     * AVC and AAC decoders allocate their working memory as phycont
     * memblocks of their own, outside the memory callbacks, so with none
     * left the player stopped at once (event 1, no frame). Same RAM
     * threshold as before, cdram all (the video pool is already out), and
     * VEC_VIDEO_PHYCONT of phycont left free. */
    /* vitaGL maps every byte of main memory above ram_threshold for the
     * GPU as its RAM pool. That was ~175 MB and 2.8 s of vglInit, for a
     * pool the game barely needs: its textures fit in the 88 MB of CDRAM.
     * The pool is capped at VEC_GL_RAM_POOL; the rest stays free. */
    {
        SceKernelFreeMemorySizeInfo info;
        int ram_threshold = 0x1000000;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetFreeMemorySize(&info) >= 0 && info.size_user - VEC_GL_RAM_POOL > ram_threshold)
            ram_threshold = info.size_user - VEC_GL_RAM_POOL;
        vglInitWithCustomThreshold(0x100000, width, height, ram_threshold, 0, VEC_VIDEO_PHYCONT,
                                   SCE_KERNEL_MAX_MAIN_CDIALOG_MEM_SIZE, SCE_GXM_MULTISAMPLE_NONE);
    }
    t2 = vec_plat_time_us();
    vec_video_map();
    LOGI("gl init: shader compiler + video pool %u ms, vglInit %u ms, map %u ms",
         (unsigned)((t1 - t0) / 1000), (unsigned)((t2 - t1) / 1000),
         (unsigned)((vec_plat_time_us() - t2) / 1000));
    vec_plat_log_free_memory("after vitaGL started");
    s_gl_inited = 1;
}

/* Show msg in a system dialog and wait for the user to dismiss it. The
 * dialog draws over a GXM display, so vitaGL comes up first if the game
 * has not started it yet. Only the main thread calls this, before the game
 * thread runs. */
void vec_vita_show_error(const char *msg)
{
    SceMsgDialogUserMessageParam user;
    SceMsgDialogParam param;

    if (!s_gl_inited) {
        vglInitExtended(0, 960, 544, 0x100000, SCE_GXM_MULTISAMPLE_NONE);
        s_gl_inited = 1;
    }
    memset(&user, 0, sizeof(user));
    user.buttonType = SCE_MSG_DIALOG_BUTTON_TYPE_OK;
    user.msg = (const SceChar8 *)msg;
    sceMsgDialogParamInit(&param);
    param.mode = SCE_MSG_DIALOG_MODE_USER_MSG;
    param.userMsgParam = &user;
    if (sceMsgDialogInit(&param) < 0)
        return;
    while (sceMsgDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) {
        glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_TRUE);
    }
    sceMsgDialogTerm();
}

/* Tell the system the game is running, about once a second: without it
 * the Vita's auto-standby timer can put it to sleep mid-game. Only
 * auto-standby is held off; the screen still dims on the user's timer
 * when nothing is pressed, and the power button still suspends. */
static void power_tick(int type)
{
    static uint64_t last;
    uint64_t now = vec_plat_time_us();
    if (now - last < 1000000)
        return;
    last = now;
    sceKernelPowerTick(type);
}

void vec_plat_swap(void)
{
    vglSwapBuffers(GL_FALSE);
    power_tick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
}

void vec_plat_video_tick(void)
{
    /* nothing is pressed while a video plays: keep the screen lit too */
    power_tick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_DIMMING);
}

void vec_plat_gl_mem_free(uint32_t *vram_kb, uint32_t *ram_kb)
{
    *vram_kb = (uint32_t)(vglMemFree(VGL_MEM_VRAM) >> 10);
    *ram_kb = (uint32_t)(vglMemFree(VGL_MEM_RAM) >> 10);
}

void *vec_plat_gl_proc(const char *name)
{
    return vglGetProcAddress(name);
}

void vec_plat_input(vec_input *out)
{
    static int inited;
    static const struct { uint32_t sce, sf; } map[] = {
        { SCE_CTRL_UP, VEC_BTN_UP }, { SCE_CTRL_DOWN, VEC_BTN_DOWN },
        { SCE_CTRL_LEFT, VEC_BTN_LEFT }, { SCE_CTRL_RIGHT, VEC_BTN_RIGHT },
        { SCE_CTRL_CROSS, VEC_BTN_CROSS }, { SCE_CTRL_CIRCLE, VEC_BTN_CIRCLE },
        { SCE_CTRL_SQUARE, VEC_BTN_SQUARE }, { SCE_CTRL_TRIANGLE, VEC_BTN_TRIANGLE },
        { SCE_CTRL_LTRIGGER, VEC_BTN_L }, { SCE_CTRL_RTRIGGER, VEC_BTN_R },
        { SCE_CTRL_START, VEC_BTN_START }, { SCE_CTRL_SELECT, VEC_BTN_SELECT },
    };
    SceCtrlData pad;
    SceTouchData touch;
    unsigned i;

    if (!inited) {
        sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
        sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
        inited = 1;
    }
    memset(out, 0, sizeof(*out));
    if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0) {
        for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
            if (pad.buttons & map[i].sce)
                out->buttons |= map[i].sf;
        out->lx = (int)pad.lx - 128;
        out->ly = (int)pad.ly - 128;
    }

    /* The front panel reports 1920x1088; the surface is 960x544. */
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) > 0) {
        for (i = 0; i < touch.reportNum && i < VEC_MAX_TOUCH / 2; i++) {
            out->touch[i].id = touch.report[i].id;
            out->touch[i].x = touch.report[i].x / 2;
            out->touch[i].y = touch.report[i].y / 2;
        }
        out->touch_count = (int)i;
    }
}

/* "webmodal:" opens the system web browser over the app; the game keeps
 * running underneath and is back when the browser closes. */
void vec_plat_open_url(const char *url)
{
    char uri[512];
    int r;
    snprintf(uri, sizeof(uri), "webmodal: %s", url);
    r = sceAppMgrLaunchAppByUri(0x20000, uri);
    LOGI("open %s -> %#x", url, (unsigned)r);
}
