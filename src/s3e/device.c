/* s3eDevice, s3eTimer, s3eDebug, s3eConfig, s3eSurface, s3eGL and s3eExt.
 * Enum values come from Marmalade's own headers (preserved in preprocessed
 * .ii files of open-source extensions) or from decompiling
 * libs3e_android.so with REA; see docs/RE_NOTES.md. Ported from Shadow
 * Fight 2's device.c; the differences are the config parser (Vector's
 * settings, condition blocks included, are all in the embedded config) and
 * no s3eDeviceUniqueID extension.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <ctype.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- timing ------------------------------------------------------------ */

static uint64_t s_t0;

uint64_t vec_time_ms(void)
{
    return (vec_plat_time_us() - s_t0) / 1000;
}

static uint64_t vec_s3eTimerGetMs(void) { return vec_time_ms(); }
static uint64_t vec_s3eTimerGetUST(void) { return vec_time_ms(); }

/* Wall-clock ms. It has to tick every millisecond, not every second: the
 * game's gettimeofday (0x4a78c660) is this split into seconds and
 * (ms % 1000) * 1000 us, and cocos2d times every action with it. With
 * time(NULL) * 1000 the actions saw a 0 s step most frames and a 1 s step
 * once a second, so menus, dialogs and the bodyguard line-up moved in
 * jumps. The seconds come from the clock once; the rest from the
 * monotonic timer. */
static uint64_t vec_s3eTimerGetUTC(void)
{
    static int64_t offset;
    if (!offset)
        offset = (int64_t)time(NULL) * 1000 - (int64_t)vec_time_ms();
    return (uint64_t)((int64_t)vec_time_ms() + offset);
}

static int64_t vec_s3eTimerGetLocaltimeOffset(void)
{
    return 0;
}

/* One-shot timers, dispatched from s3eDeviceYield like Marmalade does. */
#define MAX_TIMERS 32
static struct { uint64_t due; s3eCallback fn; void *ud; } s_timers[MAX_TIMERS];

static int32_t vec_s3eTimerCancelTimer(s3eCallback fn, void *ud)
{
    int i;
    for (i = 0; i < MAX_TIMERS; i++)
        if (s_timers[i].fn == fn && s_timers[i].ud == ud)
            s_timers[i].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eTimerSetTimer(uint32_t ms, s3eCallback fn, void *ud)
{
    int i;
    if (!fn)
        return S3E_RESULT_ERROR;
    vec_s3eTimerCancelTimer(fn, ud);
    for (i = 0; i < MAX_TIMERS; i++) {
        if (!s_timers[i].fn) {
            s_timers[i].due = vec_time_ms() + ms;
            s_timers[i].fn = fn;
            s_timers[i].ud = ud;
            return S3E_RESULT_SUCCESS;
        }
    }
    LOGE("s3eTimerSetTimer: out of timers");
    return S3E_RESULT_ERROR;
}

static void run_timers(void)
{
    uint64_t now = vec_time_ms();
    int i;
    for (i = 0; i < MAX_TIMERS; i++) {
        if (s_timers[i].fn && s_timers[i].due <= now) {
            s3eCallback fn = s_timers[i].fn;
            void *ud = s_timers[i].ud;
            s_timers[i].fn = NULL;
            fn(NULL, ud);
        }
    }
}

/* --- device ------------------------------------------------------------ */

static int s_quit;
static struct { s3eCallback fn; void *ud; } s_dev_cb[32];

int vec_quit_requested(void) { return s_quit; }

/* The game back from a suspension (vec_plat_resumes): Android's runtime
 * sends S3E_DEVICE_PAUSE when the app leaves the screen and
 * S3E_DEVICE_UNPAUSE when it comes back; the Vita warns of neither, so
 * both go on the next yield after it is back. The game registers them in
 * its main loop (0x4a1e10c0): AppDelegate's applicationDidEnterBackground
 * (0x4a0092b8) presses the run's pause button if a run is going, stops a
 * video and pauses the music; applicationWillEnterForeground (0x4a009000)
 * resumes the music. Main thread only, as every other callback. */
#define S3E_DEVICE_PAUSE   0
#define S3E_DEVICE_UNPAUSE 1

static void poll_resume(void)
{
    static uint32_t seen;
    uint32_t now = vec_plat_resumes();
    if (now == seen)
        return;
    seen = now;
    LOGI("device: back from a suspension: PAUSE%s, UNPAUSE%s", s_dev_cb[S3E_DEVICE_PAUSE].fn ? "" : " (none)",
         s_dev_cb[S3E_DEVICE_UNPAUSE].fn ? "" : " (none)");
    if (s_dev_cb[S3E_DEVICE_PAUSE].fn)
        s_dev_cb[S3E_DEVICE_PAUSE].fn(NULL, s_dev_cb[S3E_DEVICE_PAUSE].ud);
    if (s_dev_cb[S3E_DEVICE_UNPAUSE].fn)
        s_dev_cb[S3E_DEVICE_UNPAUSE].fn(NULL, s_dev_cb[S3E_DEVICE_UNPAUSE].ud);
}

/* Marmalade delivers every callback (input, timers) on the main thread.
 * The game's loader thread yields too; dispatching there would deliver
 * each touch twice, concurrently, and the second touch-end crashes in
 * cocos2d's touch dictionary (link 0x4a02f8cc). */
static int64_t yield(int32_t ms, int resume)
{
    uint64_t until = vec_time_ms() + (ms > 0 ? (uint32_t)ms : 0);
    if (!vec_thread_is_main()) {
        vec_plat_sleep_us(ms > 0 ? (uint32_t)ms * 1000 : 0);
        return 0;
    }
    if (resume)
        poll_resume();
    do {
        vec_input_poll();
        vec_sound_poll();
        vec_billing_poll();
        vec_video_poll();
        run_timers();
        if (ms > 0)
            vec_plat_sleep_us(1000);
    } while (vec_time_ms() < until);
    return 0;
}

/* Only the game's main loop (0x4a1e10c0, between frames) calls
 * s3eDeviceYield, so the resume callbacks go there and nowhere else. */
static int64_t vec_s3eDeviceYield(int32_t ms)
{
    return yield(ms, 1);
}

static int64_t vec_s3eDeviceYieldUntilEvent(int32_t ms)
{
    return yield(ms > 0 ? (ms < 16 ? ms : 16) : 0, 0);
}

static int32_t vec_s3eDeviceCheckQuitRequest(void) { return s_quit; }
static int32_t vec_s3eDeviceRequestQuit(void) { s_quit = 1; return 0; }

static void vec_s3eDeviceExit(int32_t code)
{
    LOGI("s3eDeviceExit(%d)", (int)code);
    vec_file_sync();
    vec_log_flush();
    exit(code);
}

static void vec_s3eDeviceAbort(void)
{
    LOGE("s3eDeviceAbort");
    vec_log_flush();
    abort();
}

static int32_t vec_s3eDeviceRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id < 32) {
        s_dev_cb[id].fn = fn;
        s_dev_cb[id].ud = ud;
    }
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eDeviceUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 32 && s_dev_cb[id].fn == fn)
        s_dev_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

/* s3eDeviceProperty, exact (s3eDevice.h). We present as an Android
 * device: the game's data and code paths are the Android ones.
 *
 * Total RAM is the Vita's 512 MB plus its 128 MB of CDRAM (SF2 needed
 * more than 512 MB to avoid a low-memory warning). */
static int32_t vec_s3eDeviceGetInt(uint32_t prop)
{
    switch (prop) {
    /* S3E_DEVICE_OS: Android is 18 in Vector's runtime (its
     * libs3e_android.so answers 0x12), not 19 as in SF2's newer one. The
     * game's Android code paths (shop products, the menu's stars label)
     * test for 18. */
    case 0:  return 18;
    case 1:  return 16000;       /* S3E_DEVICE_CLASS = ANDROID_GENERIC */
    case 4:  return 1;           /* S3E_DEVICE_LANGUAGE = ENGLISH */
    case 6:  return 128 * 1024;  /* S3E_DEVICE_FREE_RAM (KB) */
    case 7:  return 640 * 1024;  /* S3E_DEVICE_TOTAL_RAM (KB) */
    case 8:  return 12;          /* S3E_DEVICE_ARCHITECTURE = ARM7 */
    case 9:  return 0x00070400;  /* S3E_DEVICE_S3E_VERSION */
    case 10: return 100;         /* S3E_DEVICE_BATTERY_LEVEL */
    case 12: return 1;           /* S3E_DEVICE_MAINS_POWER */
    case 16: return 3;           /* S3E_DEVICE_FPU = NEON */
    case 28: return 3;           /* S3E_DEVICE_NUM_CPU_CORES */
    case 29: return 640 * 1024;  /* S3E_DEVICE_MEM_TOTAL (KB) */
    case 30: return 128 * 1024;  /* S3E_DEVICE_MEM_FREE (KB) */
    case 34: return 0;           /* S3E_DEVICE_SUPPORTS_SUSPEND_RESUME */
    default:
        LOGI("s3eDeviceGetInt(%u) -> 0", (unsigned)prop);
        return 0;
    }
}

static const char *vec_s3eDeviceGetString(uint32_t prop)
{
    switch (prop) {
    case 0:  return "ANDROID";              /* S3E_DEVICE_OS */
    /* S3E_DEVICE_ID. SF2 rated devices by this string; whether Vector
     * does is not known yet. */
    case 2:  return "PSVita";
    case 8:  return "ARM7";                 /* S3E_DEVICE_ARCHITECTURE */
    case 9:  return "7.4.0";                /* S3E_DEVICE_S3E_VERSION */
    case 13: return "4.4.2";                /* S3E_DEVICE_OS_VERSION */
    case 14: return "Cortex-A9";            /* S3E_DEVICE_CHIPSET */
    case 19: return "19";                   /* S3E_DEVICE_SDK_VERSION */
    case 20: return "en_US";                /* S3E_DEVICE_LOCALE */
    case 21: return "PS Vita";              /* S3E_DEVICE_NAME */
    case 25: return vec_plat_device_id();    /* S3E_DEVICE_UNIQUE_ID */
    case 31: return "UTC";                  /* S3E_DEVICE_TIMEZONE */
    default:
        LOGI("s3eDeviceGetString(%u) -> \"\"", (unsigned)prop);
        return "";
    }
}

static int32_t vec_s3eDeviceSetInt(uint32_t prop, int32_t v)
{
    LOGI("s3eDeviceSetInt(%u, %d)", (unsigned)prop, (int)v);
    return S3E_RESULT_SUCCESS;
}

/* --- debug ------------------------------------------------------------- */

static void vec_s3eDebugOutputString(const char *s) { if (s) LOGI("[game] %s", s); }
static void vec_s3eDebugTraceLine(const char *s) { if (s) LOGI("[trace] %s", s); }
static void vec_s3eDebugPrint(int x, int y, const char *s, int wrap) { (void)x; (void)y; (void)s; (void)wrap; }
static int32_t vec_s3eDebugIsDebuggerPresent(void) { return 0; }

static int32_t vec_s3eDebugErrorShow(uint32_t type, const char *s)
{
    LOGW("[error %u] %s", (unsigned)type, s ? s : "");
    return 2;   /* S3E_ERROR_SHOW_IGNORE */
}

static int32_t vec_s3eDebugAssertShow(uint32_t type, const char *s)
{
    LOGW("[assert %u] %s", (unsigned)type, s ? s : "");
    return 2;
}

static int32_t vec_s3eDebugGetInt(uint32_t prop)
{
    return prop == 0 ? 1 : 0;   /* S3E_DEBUG_TRACE_ENABLED */
}

/* --- config (.icf) ----------------------------------------------------- */

typedef struct { char sec[48], key[64], val[160]; } cfg_ent;
static cfg_ent *s_cfg;
static int s_ncfg, s_capcfg;

static const char *cfg_get(const char *sec, const char *key);

/* One "{...}" condition, braces stripped. Marmalade's forms, as used by
 * Vector's embedded config:
 *   KEY=VALUE          OS / ID / CLASS / RUNTIME; we are an Android device
 *                      on the ART runtime, and "ANY" always matches
 *   [Sec] key OP N     a numeric test on a setting or a display property
 *                      (DispAreaQ = width x height), OP one of > < >= <= ==
 * Anything else is false, so an unknown block is skipped as before. */
static int cond_true(const char *c)
{
    char key[64], val[64], sec[48], op[3];
    long lhs, rhs;
    const char *v;

    if (sscanf(c, " %63[^= ] = %63s", key, val) == 2 && !strchr(c, '[')) {
        if (!strcasecmp(val, "ANY"))
            return 1;
        if (!strcasecmp(key, "OS"))
            return !strcasecmp(val, "ANDROID");
        if (!strcasecmp(key, "RUNTIME"))
            return !strcasecmp(val, "ART");
        return 0;
    }
    if (sscanf(c, " [%47[^]]] %63s %2[<>=!] %ld", sec, key, op, &rhs) == 4) {
        if (!strcasecmp(key, "DispAreaQ"))
            lhs = (long)VEC_SCREEN_W * VEC_SCREEN_H;
        else if ((v = cfg_get(sec, key)))
            lhs = strtol(v, NULL, 0);
        else
            return 0;
        if (!strcmp(op, ">"))  return lhs > rhs;
        if (!strcmp(op, "<"))  return lhs < rhs;
        if (!strcmp(op, ">=")) return lhs >= rhs;
        if (!strcmp(op, "<=")) return lhs <= rhs;
        if (!strcmp(op, "==") || !strcmp(op, "=")) return lhs == rhs;
        if (!strcmp(op, "!=")) return lhs != rhs;
    }
    return 0;
}

/* Parse ICF text: "[Section]" headers, "key=value" lines, "#" comments and
 * "{...}" condition blocks. Consecutive conditions must all hold
 * ({OS=ANDROID}{RUNTIME=ART}); "{}" ends the block. */
static void parse_icf(const char *text)
{
    char sec[48] = "S3E", line[400];
    int skipping = 0;
    const char *p = text;

    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        char *s, *e, *eq;
        if (n >= sizeof(line))
            n = sizeof(line) - 1;
        memcpy(line, p, n);
        line[n] = 0;
        p = nl ? nl + 1 : NULL;

        if ((s = strchr(line, '#')))
            *s = 0;
        for (s = line; isspace((unsigned char)*s); s++) {}
        for (e = s + strlen(s); e > s && isspace((unsigned char)e[-1]); e--) {}
        *e = 0;
        if (!*s)
            continue;
        if (*s == '{') {
            if (!strcmp(s, "{}")) {
                skipping = 0;
            } else if (!skipping) {
                s[strcspn(s, "}")] = 0;
                skipping = !cond_true(s + 1);
            }
            continue;
        }
        if (skipping)
            continue;
        if (*s == '[') {
            snprintf(sec, sizeof(sec), "%.*s", (int)(strcspn(s + 1, "]")), s + 1);
            continue;
        }
        if (!(eq = strchr(s, '=')))
            continue;
        *eq = 0;
        for (e = eq; e > s && isspace((unsigned char)e[-1]); e--) {}
        *e = 0;
        for (eq++; isspace((unsigned char)*eq); eq++) {}
        if (*eq == '"') {
            eq++;
            if ((e = strrchr(eq, '"')))
                *e = 0;
        }
        if (s_ncfg == s_capcfg)
            s_cfg = realloc(s_cfg, sizeof(*s_cfg) * (s_capcfg = s_capcfg ? s_capcfg * 2 : 128));
        snprintf(s_cfg[s_ncfg].sec, sizeof(s_cfg[0].sec), "%s", sec);
        snprintf(s_cfg[s_ncfg].key, sizeof(s_cfg[0].key), "%s", s);
        snprintf(s_cfg[s_ncfg].val, sizeof(s_cfg[0].val), "%s", eq);
        s_ncfg++;
    }
}

static const char *cfg_get(const char *sec, const char *key)
{
    int i;
    /* Later entries (the app's settings) override earlier ones (s3e.icf). */
    for (i = s_ncfg - 1; i >= 0; i--)
        if (!strcasecmp(s_cfg[i].sec, sec) && !strcasecmp(s_cfg[i].key, key))
            return s_cfg[i].val;
    return NULL;
}

static int32_t vec_s3eConfigGetString(const char *sec, const char *key, char *out)
{
    const char *v = sec && key ? cfg_get(sec, key) : NULL;
    LOGV("s3eConfigGetString([%s] %s) = %s", sec ? sec : "", key ? key : "", v ? v : "(none)");
    if (!v || !out)
        return S3E_RESULT_ERROR;
    snprintf(out, 128, "%s", v);   /* S3E_CONFIG_STRING_MAX */
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eConfigGetInt(const char *sec, const char *key, int32_t *out)
{
    const char *v = sec && key ? cfg_get(sec, key) : NULL;
    LOGV("s3eConfigGetInt([%s] %s) = %s", sec ? sec : "", key ? key : "", v ? v : "(none)");
    if (!v || !out)
        return S3E_RESULT_ERROR;
    *out = (int32_t)strtol(v, NULL, 0);
    return S3E_RESULT_SUCCESS;
}

void vec_device_init(const char *embedded_config)
{
    if (!s_t0)
        s_t0 = vec_plat_time_us();
    if (!embedded_config)
        return;
    /* Vector has no app_android.icf: s3e.icf and the app's own settings
     * are both in the embedded config (docs/RE_NOTES.md). */
    s_ncfg = 0;
    parse_icf(embedded_config);
    /* The deluxe (paid) edition: the app object keeps isFree == 1 as its
     * "free version" byte (+0x48, set at 0x4a00ad9c), which picks the free
     * store and locks the paid content. Later entries win in cfg_get. */
    parse_icf("[MySettings]\nisFree = 0\n");
    LOGI("config: %d entries, MemSize=%s", s_ncfg, cfg_get("S3E", "MemSize") ? cfg_get("S3E", "MemSize") : "?");
}

/* --- surface + s3eGL --------------------------------------------------- */

/* s3eSurfaceProperty: 0 WIDTH, 1 HEIGHT, 2 PITCH, 3 PIXEL_TYPE,
 * 4 DEVICE_WIDTH, 5 DEVICE_HEIGHT, 6 DEVICE_PIXEL_TYPE, 7 DEVICE_PITCH,
 * 8 BLIT_DIRECTION, 9 DISPLAY, 10 NUM_DISPLAYS, 11 DEVICE_BLIT_DIRECTION,
 * 12/13 DEVICE_WIDTH/HEIGHT_QUANTISED, 14 ORIENTATION_LOCK, 15 GL_MODE,
 * 16/17 WIDTH/HEIGHT_UNSCALED (libs3e_android.so s3eSurfaceGetInt). */
static int32_t vec_s3eSurfaceGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: case 4: case 12: case 16: return VEC_SCREEN_W;
    case 1: case 5: case 13: case 17: return VEC_SCREEN_H;
    case 2: case 7: return VEC_SCREEN_W * 2;
    case 3: case 6: return 0x300565;   /* S3E_SURFACE_PIXEL_TYPE_RGB565 */
    case 8: case 11: return 0;         /* S3E_SURFACE_BLIT_DIR_NORMAL */
    case 9: return 0;
    case 10: return 1;
    case 14: return 2;                 /* landscape lock */
    case 15: return 1;
    default:
        LOGI("s3eSurfaceGetInt(%u) -> 0", (unsigned)prop);
        return 0;
    }
}

static int32_t vec_s3eSurfaceSetInt(uint32_t prop, int32_t v)
{
    LOGI("s3eSurfaceSetInt(%u, %d)", (unsigned)prop, (int)v);
    return S3E_RESULT_SUCCESS;
}

static uint16_t s_dummy_surface[16];
static void *vec_s3eSurfacePtr(void) { return s_dummy_surface; }
static int32_t vec_s3eSurfaceSetup(void) { return S3E_RESULT_SUCCESS; }
static void vec_s3eSurfaceShow(void) {}
static int32_t vec_s3eSurfaceRegister(uint32_t id, s3eCallback fn, void *ud) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3eSurfaceUnRegister(uint32_t id, s3eCallback fn) { return S3E_RESULT_SUCCESS; }

/* s3eGLProperty: 0 S3E_GL_VERSION, 1 S3E_EGL_VERSION, 2 S3E_GL_MUST_SUSPEND */
static int32_t vec_s3eGLGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: return 0x200;
    case 1: return 0x140;
    case 2: return 0;
    default: return -1;
    }
}

static int s_native_window[4] = { VEC_SCREEN_W, VEC_SCREEN_H, 0, 0 };
static void *vec_s3eGLGetNativeWindow(void)
{
    vec_gl_init();
    return s_native_window;
}
static int32_t vec_s3eGLRegister(uint32_t id, s3eCallback fn, void *ud) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3eGLUnRegister(uint32_t id, s3eCallback fn) { return S3E_RESULT_SUCCESS; }

/* --- extensions ------------------------------------------------------- */

/* Every Marmalade extension (billing, Facebook, AppsFlyer, ...) asks for its
 * function table here. Answering "not found" makes each one report itself
 * unavailable, which the game handles (as SF2; the call site at link
 * 0x4a345c3c shows the assert and carries on for a non-zero result). */
extern const void *const vec_s3eThread_table[20];

static int32_t vec_s3eExtGetHash(uint32_t hash, void *table, uint32_t size)
{
    if (vec_billing_ext(hash, table, size) || vec_osexec_ext(hash, table, size))
        return S3E_RESULT_SUCCESS;
    if (hash == 0xcc0b4a28 && table && size == 20 * sizeof(void *)) {   /* s3eThread */
        memcpy(table, vec_s3eThread_table, size);
        LOGI("s3eExtGetHash: s3eThread provided");
        return S3E_RESULT_SUCCESS;
    }
    LOGI("s3eExtGetHash(%#x, %u bytes) -> unavailable", (unsigned)hash, (unsigned)size);
    if (table && size)
        memset(table, 0, size);
    return S3E_RESULT_ERROR;
}

const vec_export vec_exports_device[] = {
    { "s3eTimerGetMs", (void *)vec_s3eTimerGetMs },
    { "s3eTimerGetUST", (void *)vec_s3eTimerGetUST },
    { "s3eTimerGetUTC", (void *)vec_s3eTimerGetUTC },
    { "s3eTimerGetLocaltimeOffset", (void *)vec_s3eTimerGetLocaltimeOffset },
    { "s3eTimerSetTimer", (void *)vec_s3eTimerSetTimer },
    { "s3eTimerCancelTimer", (void *)vec_s3eTimerCancelTimer },
    { "s3eDeviceYield", (void *)vec_s3eDeviceYield },
    { "s3eDeviceYieldUntilEvent", (void *)vec_s3eDeviceYieldUntilEvent },
    { "s3eDeviceCheckQuitRequest", (void *)vec_s3eDeviceCheckQuitRequest },
    { "s3eDeviceRequestQuit", (void *)vec_s3eDeviceRequestQuit },
    { "s3eDeviceExit", (void *)vec_s3eDeviceExit },
    { "s3eDeviceAbort", (void *)vec_s3eDeviceAbort },
    { "s3eDeviceRegister", (void *)vec_s3eDeviceRegister },
    { "s3eDeviceUnRegister", (void *)vec_s3eDeviceUnRegister },
    { "s3eDeviceGetInt", (void *)vec_s3eDeviceGetInt },
    { "s3eDeviceGetString", (void *)vec_s3eDeviceGetString },
    { "s3eDeviceSetInt", (void *)vec_s3eDeviceSetInt },
    { "s3eDebugOutputString", (void *)vec_s3eDebugOutputString },
    { "s3eDebugTraceLine", (void *)vec_s3eDebugTraceLine },
    { "s3eDebugPrint", (void *)vec_s3eDebugPrint },
    { "s3eDebugIsDebuggerPresent", (void *)vec_s3eDebugIsDebuggerPresent },
    { "s3eDebugErrorShow", (void *)vec_s3eDebugErrorShow },
    { "s3eDebugAssertShow", (void *)vec_s3eDebugAssertShow },
    { "s3eDebugGetInt", (void *)vec_s3eDebugGetInt },
    { "s3eConfigGetString", (void *)vec_s3eConfigGetString },
    { "s3eConfigGetInt", (void *)vec_s3eConfigGetInt },
    { "s3eSurfaceGetInt", (void *)vec_s3eSurfaceGetInt },
    { "s3eSurfaceSetInt", (void *)vec_s3eSurfaceSetInt },
    { "s3eSurfacePtr", (void *)vec_s3eSurfacePtr },
    { "s3eSurfaceSetup", (void *)vec_s3eSurfaceSetup },
    { "s3eSurfaceShow", (void *)vec_s3eSurfaceShow },
    { "s3eSurfaceRegister", (void *)vec_s3eSurfaceRegister },
    { "s3eSurfaceUnRegister", (void *)vec_s3eSurfaceUnRegister },
    { "s3eGLGetInt", (void *)vec_s3eGLGetInt },
    { "s3eGLGetNativeWindow", (void *)vec_s3eGLGetNativeWindow },
    { "s3eGLRegister", (void *)vec_s3eGLRegister },
    { "s3eGLUnRegister", (void *)vec_s3eGLUnRegister },
    { "s3eExtGetHash", (void *)vec_s3eExtGetHash },
    { NULL, NULL }
};
