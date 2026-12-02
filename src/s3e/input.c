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

/* Where the game is, from its keypad delegates. The keyboard callback
 * hands keys to CCDirector (0x4a1a2fa0) -> vtable+0x44 (keypad
 * dispatcher, 0x4a1cc58c), which walks dispatcher+0x14 (CCArray) -> +0x14
 * (ccArray: num, max, arr) -> handler+0x14 (the delegate) and calls
 * delegate vtable+0xc for every other key.
 * - In a run, the delegate is the gameplay layer's CCKeypadDelegate base
 *   (layer + 0xec): its keyClicked is Scene's or SceneMobile's thunk.
 * - While the run is paused, the gameplay layer is no longer a delegate:
 *   the pause layer is, its CCKeypadDelegate vtable at 0x4a3f6c5c
 *   (keyClicked 0x4a09ce44, a menu handler that moves a selection on
 *   keys 9-12). Its SceneMobile+0x1a8 pointer is set even when hidden,
 *   so it says nothing on its own. The main menu's delegate is another
 *   class (vtable 0x4a3f6ec4).
 * - The pause menu's menu button asks "QUIT / Back to menu?" in a message
 *   box (keypad vtable 0x4a3f59a8, keyClicked 0x4a07fc38 -> 0x4a07fa84,
 *   which also moves a selection). That class makes other message boxes
 *   too, so it counts as the quit confirm only when the last press found
 *   the pause menu (or this box). */
#define SCENE_KEY_CLICKED        0x4a1486ec
#define SCENE_MOBILE_KEY_CLICKED 0x4a0ae78c
#define PAUSE_KEYPAD_VTABLE      0x4a3f6c5c
#define MSGBOX_KEYPAD_VTABLE     0x4a3f59a8
enum { ELSEWHERE, IN_RUN, PAUSED, QUIT };
static int run_state(void)
{
    void *dir, *disp;
    uint8_t *array;
    uint32_t *ca, i;
    int state = ELSEWHERE;
    static int last;

    if (!s_key_cb[0].fn)   /* the game has not set up its input yet */
        return ELSEWHERE;
    dir = ((void *(*)(void))G(0x4a1a2fa0))();
    disp = dir ? ((void *(*)(void *))VT(dir, 0x44))(dir) : NULL;
    if (!disp || !(array = *(uint8_t **)((uint8_t *)disp + 0x14)) || !(ca = *(uint32_t **)(array + 0x14)))
        return ELSEWHERE;
    for (i = 0; i < ca[0]; i++) {
        uint8_t *handler = ((uint8_t **)(uintptr_t)ca[2])[i];
        uint8_t *delegate = handler ? *(uint8_t **)(handler + 0x14) : NULL;
        void *fn;
        if (!delegate)
            continue;
        if (*(void **)delegate == G(PAUSE_KEYPAD_VTABLE))
            return last = PAUSED;
        if (*(void **)delegate == G(MSGBOX_KEYPAD_VTABLE) && (last == PAUSED || last == QUIT))
            return last = QUIT;
        fn = VT(delegate, 0xc);
        if (fn == G(SCENE_KEY_CLICKED) || fn == G(SCENE_MOBILE_KEY_CLICKED))
            state = IN_RUN;
    }
    return last = state;
}

/* --- taps on the run's own buttons -------------------------------------
 * Pause, restart and the pause menu's buttons are pressed as a finger
 * would press them: a touch down for one poll, then up. The run's HUD
 * and pause menu sit at fixed places on the 960x544 screen. */
static struct { int x, y, state; } s_tap;   /* state: 1 down next poll, 2 down, 0 none */
#define TAP_ID 0x7ffe                        /* a platform id no real finger has */

static void tap(int x, int y)
{
    if (s_tap.state)
        return;
    s_tap.x = x;
    s_tap.y = y;
    s_tap.state = 1;
}

static void tap_poll(vec_input *in)
{
    if (s_tap.state == 1 && in->touch_count < VEC_MAX_TOUCH) {
        in->touch[in->touch_count].id = TAP_ID;
        in->touch[in->touch_count].x = s_tap.x;
        in->touch[in->touch_count].y = s_tap.y;
        in->touch_count++;
        s_tap.state = 2;
    } else if (s_tap.state == 2)
        s_tap.state = 0;   /* not in the list this poll: released */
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

/* Each slot: the buttons (or stick direction) that hold it down, and what
 * it does in a run, in the pause menu and in its quit confirm: a key (held
 * as long as the button) or a tap. The Options dialog's Controls page (controls.c) shows
 * this table; keep the two in step. */
enum { STICK_L = 1, STICK_U, STICK_R, STICK_D };
enum { NONE, KEY, TAP };
typedef struct { int kind, a, b; } action;   /* KEY: a = s3eKey; TAP: a, b = x, y */
static const struct { uint32_t buttons; int stick; action run, pause, quit; } s_map[] = {
    { VEC_BTN_LEFT, STICK_L, { KEY, KEY_LEFT, 0 }, { NONE, 0, 0 }, { NONE, 0, 0 } },
    { VEC_BTN_UP, STICK_U, { KEY, KEY_UP, 0 }, { NONE, 0, 0 }, { NONE, 0, 0 } },
    { VEC_BTN_RIGHT, STICK_R, { KEY, KEY_RIGHT, 0 }, { NONE, 0, 0 }, { NONE, 0, 0 } },
    { VEC_BTN_DOWN, STICK_D, { KEY, KEY_DOWN, 0 }, { NONE, 0, 0 }, { NONE, 0, 0 } },
    /* jump / resume / Ok */
    { VEC_BTN_CROSS, 0, { KEY, KEY_UP, 0 }, { TAP, 878, 490 }, { TAP, 363, 387 } },
    /* slide / resume / Cancel */
    { VEC_BTN_CIRCLE, 0, { KEY, KEY_DOWN, 0 }, { TAP, 878, 490 }, { TAP, 597, 387 } },
    /* restart: the HUD's restart button, or the pause menu's */
    { VEC_BTN_TRIANGLE, 0, { TAP, 760, 45 }, { TAP, 797, 490 }, { NONE, 0, 0 } },
    /* pause / resume / Cancel */
    { VEC_BTN_START, 0, { TAP, 853, 45 }, { TAP, 878, 490 }, { TAP, 597, 387 } },
    /* leave the level: the pause menu's menu button, which asks first */
    { VEC_BTN_SELECT, 0, { NONE, 0, 0 }, { TAP, 80, 490 }, { NONE, 0, 0 } },
};
#define NMAP (int)(sizeof(s_map) / sizeof(s_map[0]))

static void poll_buttons(const vec_input *in)
{
    static int held[NMAP];       /* down last poll */
    static int32_t sent[NMAP];   /* the key a slot holds down, 0 if none */
    static int stick[5];
    int want[NMAP], i, fresh = 0, state = ELSEWHERE;

    stick[STICK_L] = in->lx < -(stick[STICK_L] ? STICK_OFF : STICK_ON);
    stick[STICK_R] = in->lx > (stick[STICK_R] ? STICK_OFF : STICK_ON);
    stick[STICK_U] = in->ly < -(stick[STICK_U] ? STICK_OFF : STICK_ON);
    stick[STICK_D] = in->ly > (stick[STICK_D] ? STICK_OFF : STICK_ON);
    for (i = 0; i < NMAP; i++) {
        want[i] = (in->buttons & s_map[i].buttons) || (s_map[i].stick && stick[s_map[i].stick]);
        fresh |= want[i] && !held[i];
    }
    /* Only look for a run when something is newly pressed. */
    if (fresh)
        state = run_state();
    for (i = 0; i < NMAP; i++) {
        if (want[i] && !held[i] && state != ELSEWHERE) {
            const action *a = state == QUIT ? &s_map[i].quit : state == PAUSED ? &s_map[i].pause : &s_map[i].run;
            if (a->kind == KEY) {
                send_key(a->a, 1);
                sent[i] = a->a;
            } else if (a->kind == TAP) {
                LOGV("button %d: tap %d,%d%s", i, a->a, a->b, state == QUIT ? " (quit?)" : state == PAUSED ? " (paused)" : "");
                tap(a->a, a->b);
            }
        } else if (!want[i] && sent[i]) {
            send_key(sent[i], 0);
            sent[i] = 0;
        }
        held[i] = want[i];
    }
}

void vec_input_poll(void)
{
    vec_input in;
    int i;

    memset(&in, 0, sizeof(in));
    vec_plat_input(&in);
    tap_poll(&in);
    renumber(&in);
    poll_buttons(&in);

    /* Touches the Options dialog's Controls page swallows (controls.c):
     * dropped from their start to their release. */
    {
        static uint32_t blocked;   /* by Android index */
        int k;
        for (i = 0; i < in.touch_count; i++) {
            int id = in.touch[i].id;
            if (id < 0 || id >= 32)
                continue;
            if (find_touch(&s_prev, id) < 0 && vec_controls_blocks_touch(in.touch[i].x, in.touch[i].y))
                blocked |= 1u << id;
        }
        for (k = 0; k < 32; k++)
            if ((blocked & (1u << k)) && find_touch(&in, k) < 0)
                blocked &= ~(1u << k);   /* released */
        for (i = 0; i < in.touch_count;)
            if (in.touch[i].id >= 0 && in.touch[i].id < 32 && (blocked & (1u << in.touch[i].id)))
                in.touch[i] = in.touch[--in.touch_count];
            else
                i++;
    }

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
