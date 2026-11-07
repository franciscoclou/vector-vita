/* s3ePointer, s3eKeyboard, s3eAccelerometer, s3eVibra.
 *
 * Touches are delivered as events, as in Shadow Fight 2's input.c: each
 * s3eDeviceYield on the main thread samples the platform and calls the
 * registered callbacks for every change.
 *
 * s3ePointerCallback: 0 BUTTON_EVENT, 1 MOTION_EVENT, 2 TOUCH_EVENT,
 * 3 TOUCH_MOTION_EVENT. Event structs as in s3ePointer.h. Touch id 0 also
 * drives the single-pointer events, and s3ePointerGetX/GetY (new in
 * Vector) report its last position.
 *
 * Touch ids are renumbered as Android numbers pointers: each new finger
 * takes the lowest index not in use, so the first finger down is 0. The
 * Vita's own report ids keep counting up from finger to finger.
 *
 * Buttons, in a run only: the game has keyboard controls of its own (it
 * shipped on GameStick and OUYA). The gameplay layer's keyClicked (Scene
 * 0x4a148160, SceneMobile 0x4a0ae32c) turns s3eKeyLeft/Up/Right/Down into
 * the "Left"/"Up"/"Right"/"Down" events a swipe sends the player. So the
 * D-pad, the left stick, Cross (Up = jump) and Circle (Down = slide) send
 * those keys, but only while the gameplay layer is in cocos2d's keypad
 * dispatcher: the menus' own key handlers (TrackScene, Shop, ...) never
 * see them, as asked.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"
#include "s3e/game.h"

#include <string.h>

typedef struct { int32_t button, pressed, x, y; } s3ePointerEvent;
typedef struct { int32_t x, y; } s3ePointerMotionEvent;
typedef struct { uint32_t id, pressed; int32_t x, y; } s3ePointerTouchEvent;
typedef struct { uint32_t id; int32_t x, y; } s3ePointerTouchMotionEvent;

static struct { s3eCallback fn; void *ud; } s_ptr_cb[4], s_key_cb[2];
static vec_input s_prev;
static int32_t s_ptr_x, s_ptr_y;

static void fire(s3eCallback fn, void *ud, void *ev)
{
    if (fn)
        fn(ev, ud);
}

/* platform id -> Android-style index, for the touches down last poll */
static struct { int plat, idx; } s_ids[VEC_MAX_TOUCH];
static int s_nids;

static void renumber(vec_input *in)
{
    struct { int plat, idx; } next[VEC_MAX_TOUCH];
    int n = 0, i, j;
    uint32_t used = 0;

    /* fingers still down keep their index */
    for (i = 0; i < in->touch_count; i++)
        for (j = 0; j < s_nids; j++)
            if (s_ids[j].plat == in->touch[i].id) {
                next[n].plat = in->touch[i].id;
                next[n++].idx = s_ids[j].idx;
                used |= 1u << s_ids[j].idx;
            }
    /* new fingers take the lowest free index */
    for (i = 0; i < in->touch_count; i++) {
        int known = 0, idx = 0;
        for (j = 0; j < n; j++)
            if (next[j].plat == in->touch[i].id)
                known = 1;
        if (known)
            continue;
        while (used & (1u << idx))
            idx++;
        used |= 1u << idx;
        next[n].plat = in->touch[i].id;
        next[n++].idx = idx;
    }
    for (i = 0; i < in->touch_count; i++)
        for (j = 0; j < n; j++)
            if (next[j].plat == in->touch[i].id) {
                in->touch[i].id = next[j].idx;
                break;
            }
    memcpy(s_ids, next, sizeof(next[0]) * (size_t)n);
    s_nids = n;
}

static int find_touch(const vec_input *in, int id)
{
    int i;
    for (i = 0; i < in->touch_count; i++)
        if (in->touch[i].id == id)
            return i;
    return -1;
}

/* --- buttons -> keys, in a run ------------------------------------------ */

typedef struct { int32_t key, pressed; } s3eKeyboardEvent;

/* s3eKey codes the gameplay layer handles. */
enum { KEY_LEFT = 9, KEY_UP = 10, KEY_RIGHT = 11, KEY_DOWN = 12 };

/* keyClicked thunks in the keypad vtables of the gameplay layers. */
#define SCENE_KEY_CLICKED        0x4a1486ec
#define SCENE_MOBILE_KEY_CLICKED 0x4a0ae78c

/* Is a gameplay layer among the keypad delegates? The keyboard callback
 * hands keys to CCDirector (0x4a1a2fa0) -> vtable+0x44 (keypad
 * dispatcher, 0x4a1cc58c), which walks dispatcher+0x14 (CCArray) ->
 * +0x14 (ccArray: num, max, arr) -> handler+0x14 (the delegate) and calls
 * delegate vtable+0xc for every other key. */
static int in_run(void)
{
    void *dir, *disp;
    uint8_t *array;
    uint32_t *ca, i;

    if (!s_key_cb[0].fn)   /* the game has not set up its input yet */
        return 0;
    dir = ((void *(*)(void))G(0x4a1a2fa0))();
    disp = dir ? ((void *(*)(void *))VT(dir, 0x44))(dir) : NULL;
    if (!disp || !(array = *(uint8_t **)((uint8_t *)disp + 0x14)) || !(ca = *(uint32_t **)(array + 0x14)))
        return 0;
    for (i = 0; i < ca[0]; i++) {
        uint8_t *handler = ((uint8_t **)(uintptr_t)ca[2])[i];
        void *delegate = handler ? *(void **)(handler + 0x14) : NULL;
        void *fn = delegate ? VT(delegate, 0xc) : NULL;
        if (fn == G(SCENE_KEY_CLICKED) || fn == G(SCENE_MOBILE_KEY_CLICKED))
            return 1;
    }
    return 0;
}

static void send_key(int32_t key, int pressed)
{
    s3eKeyboardEvent ev = { key, pressed };
    LOGV("key %d %s", (int)key, pressed ? "down" : "up");
    if (s_key_cb[0].fn)
        s_key_cb[0].fn(&ev, s_key_cb[0].ud);
}

#define STICK_ON  80   /* push past this to press, back under STICK_OFF to release */
#define STICK_OFF 40

static void poll_buttons(const vec_input *in)
{
    static int held[4];   /* left, up, right, down: pressed last poll */
    static int stick[4];
    int want[4], i;
    int run;

    stick[0] = in->lx < -(stick[0] ? STICK_OFF : STICK_ON);
    stick[2] = in->lx > (stick[2] ? STICK_OFF : STICK_ON);
    stick[1] = in->ly < -(stick[1] ? STICK_OFF : STICK_ON);
    stick[3] = in->ly > (stick[3] ? STICK_OFF : STICK_ON);
    want[0] = (in->buttons & VEC_BTN_LEFT) || stick[0];
    want[1] = (in->buttons & (VEC_BTN_UP | VEC_BTN_CROSS)) || stick[1];
    want[2] = (in->buttons & VEC_BTN_RIGHT) || stick[2];
    want[3] = (in->buttons & (VEC_BTN_DOWN | VEC_BTN_CIRCLE)) || stick[3];

    /* Only look for a run when something is newly pressed. */
    run = 0;
    for (i = 0; i < 4; i++)
        if (want[i] && !held[i])
            run = 1;
    if (run)
        run = in_run();
    for (i = 0; i < 4; i++) {
        if (want[i] && !held[i] && run)
            send_key(KEY_LEFT + i, 1);
        else if (!want[i] && held[i] == 2)
            send_key(KEY_LEFT + i, 0);
        held[i] = want[i] ? (held[i] ? held[i] : (run ? 2 : 1)) : 0;
    }
}

void vec_input_poll(void)
{
    vec_input in;
    int i;

    memset(&in, 0, sizeof(in));
    vec_plat_input(&in);
    renumber(&in);
    poll_buttons(&in);

    /* touch releases */
    for (i = 0; i < s_prev.touch_count; i++) {
        if (find_touch(&in, s_prev.touch[i].id) < 0) {
            s3ePointerTouchEvent ev = { (uint32_t)s_prev.touch[i].id, 0,
                                        s_prev.touch[i].x, s_prev.touch[i].y };
            s3ePointerEvent bev = { 1, 0, ev.x, ev.y };
            LOGV("touch %d up at %d,%d", s_prev.touch[i].id, ev.x, ev.y);
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (s_prev.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        }
    }
    /* presses and moves */
    for (i = 0; i < in.touch_count; i++) {
        int j = find_touch(&s_prev, in.touch[i].id);
        if (in.touch[i].id == 0) {
            s_ptr_x = in.touch[i].x;
            s_ptr_y = in.touch[i].y;
        }
        if (j < 0) {
            s3ePointerTouchEvent ev = { (uint32_t)in.touch[i].id, 1, in.touch[i].x, in.touch[i].y };
            s3ePointerEvent bev = { 1, 1, ev.x, ev.y };
            LOGV("touch %d down at %d,%d", in.touch[i].id, ev.x, ev.y);
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        } else if (s_prev.touch[j].x != in.touch[i].x || s_prev.touch[j].y != in.touch[i].y) {
            s3ePointerTouchMotionEvent ev = { (uint32_t)in.touch[i].id, in.touch[i].x, in.touch[i].y };
            s3ePointerMotionEvent mev = { ev.x, ev.y };
            fire(s_ptr_cb[3].fn, s_ptr_cb[3].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[1].fn, s_ptr_cb[1].ud, &mev);
        }
    }

    s_prev = in;
}

static int32_t vec_s3ePointerRegister(uint32_t id, s3eCallback fn, void *ud)
{
    LOGI("s3ePointerRegister(%u)", (unsigned)id);
    if (id >= 4)
        return S3E_RESULT_ERROR;
    s_ptr_cb[id].fn = fn;
    s_ptr_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3ePointerUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 4 && s_ptr_cb[id].fn == fn)
        s_ptr_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3ePointerUpdate(void) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3ePointerGetX(void) { return s_ptr_x; }
static int32_t vec_s3ePointerGetY(void) { return s_ptr_y; }

/* s3ePointerProperty (SF2's libs3e_android.so): 0 AVAILABLE = 1, 1 = 0,
 * 2/3 TYPE/STYLUS_TYPE = 2 (touch), 4 MULTI_TOUCH_AVAILABLE. */
static int32_t vec_s3ePointerGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: return 1;
    case 1: return 0;
    case 2: case 3: return 2;
    case 4: return 1;
    default:
        LOGI("s3ePointerGetInt(%u) -> 0", (unsigned)prop);
        return 0;
    }
}

static int32_t vec_s3ePointerSetInt(uint32_t prop, int32_t v) { return S3E_RESULT_SUCCESS; }

static int32_t vec_s3eKeyboardRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id >= 2)
        return S3E_RESULT_ERROR;
    s_key_cb[id].fn = fn;
    s_key_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eKeyboardUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 2 && s_key_cb[id].fn == fn)
        s_key_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eKeyboardUpdate(void) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3eKeyboardSetInt(uint32_t prop, int32_t v) { return S3E_RESULT_SUCCESS; }

/* No motion sensor on a PSTV: report the accelerometer as unavailable,
 * lying flat. */
static int32_t vec_s3eAccelerometerStart(void) { return S3E_RESULT_ERROR; }
static int32_t vec_s3eAccelerometerStop(void) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3eAccelerometerGetX(void) { return 0; }
static int32_t vec_s3eAccelerometerGetY(void) { return 0; }
static int32_t vec_s3eAccelerometerGetZ(void) { return -1000; }

/* s3eVibraVibrate(level 0-255, ms): no rumble on the Vita. */
static int32_t vec_s3eVibraVibrate(uint8_t level, uint32_t ms) { return S3E_RESULT_SUCCESS; }

const vec_export vec_exports_input[] = {
    { "s3ePointerRegister", (void *)vec_s3ePointerRegister },
    { "s3ePointerUnRegister", (void *)vec_s3ePointerUnRegister },
    { "s3ePointerUpdate", (void *)vec_s3ePointerUpdate },
    { "s3ePointerGetInt", (void *)vec_s3ePointerGetInt },
    { "s3ePointerSetInt", (void *)vec_s3ePointerSetInt },
    { "s3ePointerGetX", (void *)vec_s3ePointerGetX },
    { "s3ePointerGetY", (void *)vec_s3ePointerGetY },
    { "s3eKeyboardRegister", (void *)vec_s3eKeyboardRegister },
    { "s3eKeyboardUnRegister", (void *)vec_s3eKeyboardUnRegister },
    { "s3eKeyboardUpdate", (void *)vec_s3eKeyboardUpdate },
    { "s3eKeyboardSetInt", (void *)vec_s3eKeyboardSetInt },
    { "s3eAccelerometerStart", (void *)vec_s3eAccelerometerStart },
    { "s3eAccelerometerStop", (void *)vec_s3eAccelerometerStop },
    { "s3eAccelerometerGetX", (void *)vec_s3eAccelerometerGetX },
    { "s3eAccelerometerGetY", (void *)vec_s3eAccelerometerGetY },
    { "s3eAccelerometerGetZ", (void *)vec_s3eAccelerometerGetZ },
    { "s3eVibraVibrate", (void *)vec_s3eVibraVibrate },
    { NULL, NULL }
};
