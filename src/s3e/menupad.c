/* The menus with the Vita's buttons.
 *
 * In the menus input.c sends the keys the game's own gamepad support
 * takes (it shipped on GameStick and OUYA): arrows, Space (A), "1"/"2",
 * Back. Each screen's keyClicked turns them into gamepad codes for its
 * handler (docs/RE_NOTES.md "Controls"). But those handlers were only
 * run on the console builds (the platform id, settings singleton +0x44,
 * is 0 = phone here), and some follow fields the phone build never sets
 * (Stats scrolls a table it does not have). So each screen lists the
 * keys it takes, checked on the Vita, plus a hook for what needs fixing
 * up; any other screen gets only Back (0x7e), the key phone players
 * press, which every screen's keyBackClicked handles.
 */
#include "s3e/s3e_internal.h"
#include "s3e/game.h"
#include "platform/platform.h"

#include <string.h>

enum { KEY_A = 8, KEY_LEFT = 9, KEY_UP = 10, KEY_RIGHT = 11, KEY_DOWN = 12, KEY_1 = 14, KEY_2 = 15,
       KEY_BACK = 0x7e };
enum { B_LEFT = 1, B_UP = 2, B_RIGHT = 4, B_DOWN = 8, B_A = 16, B_1 = 32, B_2 = 64, B_BACK = 128, B_TABS = 256 };
#define B_ARROWS (B_LEFT | B_UP | B_RIGHT | B_DOWN)

static int key_bit(int32_t key)
{
    switch (key) {
    case KEY_LEFT: return B_LEFT;
    case KEY_UP: return B_UP;
    case KEY_RIGHT: return B_RIGHT;
    case KEY_DOWN: return B_DOWN;
    case KEY_A: return B_A;
    case KEY_1: return B_1;
    case KEY_2: return B_2;
    case KEY_BACK: return B_BACK;
    case VEC_KEY_TAB_L:
    case VEC_KEY_TAB_R: return B_TABS;
    }
    return 0;
}

#define KEYPAD_TO_OBJECT 0xec   /* every keyClicked thunk subtracts it */

/* a two-button dialog's words: right button, left button, selection */
typedef struct { short right, left, sel; } dlg2;

static void *dlg_word(uint8_t *obj, short w)
{
    return w ? ((void **)obj)[w] : NULL;
}

/* CCMenuItem / CCNode vtable offsets (cocos2d-x 2.x as linked) */
#define ITEM_SELECTED    0x160
#define ITEM_UNSELECTED  0x164
#define ITEM_ACTIVATE    0x15c
#define ITEM_IS_SELECTED 0xe4    /* bool, set by selected() (CCMenuItemSprite 0x4a1dcdb8) */
#define NODE_IS_VISIBLE  0x70

static int visible(void *node)
{
    return ((int (*)(void *))VT(node, NODE_IS_VISIBLE))(node);
}

static void item_call(void *item, int off)
{
    ((void (*)(void *))VT(item, off))(item);
}

/* --- MainScene ------------------------------------------------------------
 * Its gamepad handler (0x4a078f4c) moves +0x1d8, the selected item, up
 * and down the button list (+0x130 std::vector<CCMenuItem *>, wrapping),
 * unselecting the old and selecting the new (which shows it pressed);
 * A activates it. Init (0x4a079de0) sets +0x1d8 to the first button only
 * on GameStick, OUYA and Win32; here it is left unset and the first Down
 * jumped through garbage. So the first key only selects the first button.
 * (menu.c takes the hidden Facebook and Twitter out of the list.) */
#define MAINSCENE_KEYPAD_VT 0x4a3f52c4
#define MS_BUTTONS          0x130
#define MS_SELECTED         0x1d8

static int ms_index(uint8_t *ms, void *item)
{
    void **b = *(void ***)(ms + MS_BUTTONS), **e = *(void ***)(ms + MS_BUTTONS + 4);
    int i;
    for (i = 0; b && b + i < e; i++)
        if (b[i] == item)
            return i;
    return -1;
}

static int mainscene_before(uint8_t *ms, int32_t key, const dlg2 *unused)
{
    void **b = *(void ***)(ms + MS_BUTTONS), **e = *(void ***)(ms + MS_BUTTONS + 4);
    int i;
    (void)unused;
    if (ms_index(ms, *(void **)(ms + MS_SELECTED)) >= 0)
        return 0;
    if (key != KEY_UP && key != KEY_DOWN && key != KEY_A)
        return 0;   /* nothing selected: the game would follow garbage */
    for (i = 0; b && b + i < e; i++)
        if (b[i] && visible(b[i])) {
            *(void **)(ms + MS_SELECTED) = b[i];
            item_call(b[i], ITEM_SELECTED);
            LOGI("menupad: MainScene selection set to button %d", i);
            return 1;
        }
    return 1;
}

/* --- OptionDialog ---------------------------------------------------------
 * Its own handler (0x4a09c898): Up/Down pick the music or sound slider
 * (its label turns yellow), Left/Right move it by 10, A cycles the
 * language (0x4a09c718), B closes (0x4a094ac0). The port's Controls page
 * (controls.c) takes Triangle, and every key while it shows. A is left
 * out: Cross pressed out of habit would switch to a language the player
 * may not read (Language and Graphics stay touch). */
static int options_before(uint8_t *dlg, int32_t key, const dlg2 *d)
{
    (void)dlg;
    (void)d;
    return vec_controls_key(key == KEY_2, key == KEY_BACK);
}

/* --- dialogs ----------------------------------------------------------------
 * The dialogs' own gamepad handlers (ModalDialog 0x4a07f6dc and its
 * siblings) keep their buttons and selection in fields the phone build
 * fills differently or not at all (some hold callbacks there). So a
 * dialog's buttons are found the way cocos2d sees them: the visible
 * CCMenuItems (by RTTI name) under the dialog's node. Cross presses the
 * leftmost, the positive one (Ok, Close, Buy); Circle is Back, which every
 * dialog's keyBackClicked takes as cancel. */
#define NODE_CHILDREN 0xa8   /* CCArray *, its ccArray at +0x14: num, max, arr */
#define NODE_POS_X    0x2c   /* float x, y */
#define NODE_PARENT   0xac

static const char *class_name(void *obj)
{
    void **vt = *(void ***)obj;
    return vt && vt[-1] ? *(const char **)((uint8_t *)vt[-1] + 4) : "";
}

static int collect_items(void *node, void **out, int n, int max, int depth)
{
    uint8_t *children = *(uint8_t **)((uint8_t *)node + NODE_CHILDREN);
    uint32_t *ca = children ? *(uint32_t **)(children + 0x14) : NULL, i;
    for (i = 0; ca && i < ca[0] && n < max; i++) {
        void *c = ((void **)(uintptr_t)ca[2])[i];
        if (!c || !visible(c))
            continue;
        if (strstr(class_name(c), "CCMenuItem"))
            out[n++] = c;
        else if (depth < 8)
            n = collect_items(c, out, n, max, depth + 1);
    }
    return n;
}

/* x on the dialog: the positions up to it, scale ignored (enough to tell
 * left from right) */
static float x_in(void *item, void *top)
{
    float x = 0.0f;
    int guard = 0;
    for (void *n = item; n && n != top && guard < 16; n = *(void **)((uint8_t *)n + NODE_PARENT), guard++)
        x += *(float *)((uint8_t *)n + NODE_POS_X);
    return x;
}

static int dialog_before(uint8_t *obj, int32_t key, const dlg2 *unused)
{
    void *items[16], *pick = NULL;
    int n, i;
    (void)unused;
    if (key != KEY_A)
        return 0;
    n = collect_items(obj, items, 0, 16, 0);
    for (i = 0; i < n; i++)
        if (!pick || x_in(items[i], obj) < x_in(pick, obj))
            pick = items[i];
    LOGI("menupad: %s: %d buttons, Cross presses %p", class_name(obj), n, pick);
    if (pick)
        item_call(pick, ITEM_ACTIVATE);
    return 1;
}

/* --- key substitutions ------------------------------------------------------
 * Where a screen takes an action on a key no Vita button sends. */
static int send_instead(int32_t key)
{
    vec_input_send_key(key);
    return 1;
}

/* A key through a path the game opens only in gamepad mode (the settings
 * singleton 0x4a102ee8, byte +0x1e, read by its vtable+0x68; a gamepad
 * connecting set it on the consoles). Set for this one key only, behind
 * the setter's back (vtable+0x6c, 0x4a009dd4, also tells a listener). */
#define SETTINGS        0x4a102ee8
#define SETTINGS_PAD    0x1e

static int send_in_gamepad_mode(int32_t key)
{
    uint8_t *settings = ((uint8_t *(*)(void))G(SETTINGS))();
    uint8_t was;
    if (!settings)
        return 1;
    was = settings[SETTINGS_PAD];
    settings[SETTINGS_PAD] = 1;
    vec_input_send_key(key);
    settings[SETTINGS_PAD] = was;
    return 1;
}

/* A screen whose selection (the word d->sel) the game sets but does not
 * show until a key moves it: the store's departments, rebuilt at Gadgets
 * each time. The first key only shows it. */
static int prime_before(uint8_t *obj, int32_t key, const dlg2 *d)
{
    uint8_t *sel = dlg_word(obj, d->sel);
    if (!sel || sel[ITEM_IS_SELECTED] || !(key_bit(key) & (B_ARROWS | B_A)))
        return 0;
    item_call(sel, ITEM_SELECTED);
    return 1;
}

/* Shop: its handler (0x4a0c399c) walks the departments as one list
 * (Right and Down next, Left and Up previous, wrapping), but they are
 * drawn two by two: Gadgets Tricks / Gear Coins. So Up and Down go two
 * steps, a row. */
static int shop_before(uint8_t *obj, int32_t key, const dlg2 *d)
{
    if (prime_before(obj, key, d))
        return 1;
    if (key == KEY_UP || key == KEY_DOWN)
        vec_input_send_key(key);   /* and the game's own step after it */
    return 0;
}

/* ShopBasket (Gadgets, Tricks, Gear): Left/Right scroll the items, A
 * presses Buy (+0x134), and "1" (as 99) equips or unequips the centred
 * item (0x4a0533e8), gamepad mode only: Square. */
static int basket_before(uint8_t *obj, int32_t key, const dlg2 *d)
{
    (void)obj;
    (void)d;
    return key == KEY_1 ? send_in_gamepad_mode(KEY_1) : 0;
}

/* Select_trackScene, the level list: Left/Right scroll it (0x4a0ddf6c), A
 * plays. Its STORY and BONUS tabs have no key: L and R tap them. */
static int levels_before(uint8_t *obj, int32_t key, const dlg2 *d)
{
    (void)obj;
    (void)d;
    if (key == VEC_KEY_TAB_L)
        vec_input_tap(124, 54);
    else if (key == VEC_KEY_TAB_R)
        vec_input_tap(296, 54);
    else
        return 0;
    return 1;
}

/* EndGameScene (the results): A next (0x4a028ef8), B the level list, and
 * X (99, from key 0x28) restarts: Triangle, as in a run. */
static int endgame_before(uint8_t *obj, int32_t key, const dlg2 *d)
{
    (void)obj;
    (void)d;
    return key == KEY_2 ? send_instead(0x28) : 0;
}

/* --- the screens -----------------------------------------------------------
 * By their CCKeypadDelegate vtable (the object is 0xec before it), most
 * specific first: a dialog's delegate sits beside its screen's. */
typedef int (*hook_fn)(uint8_t *obj, int32_t key, const dlg2 *d);   /* 1 = handled */
#define DIALOG       { 0, 0, 0 }, dialog_before
#define NODLG        { 0, 0, 0 }
static const struct { uint32_t vt; int keys; dlg2 d; hook_fn before; const char *name; } s_screens[] = {
    { 0x4a3f69f4, B_ARROWS | B_2 | B_BACK, NODLG, options_before, "OptionDialog" },
    { 0x4a3f5bd0, B_A | B_BACK, DIALOG, "ModalDialog" },
    { 0x4a3f59a8, B_A | B_BACK, DIALOG, "DialogEndGame" },
    { 0x4a3f5780, B_A | B_BACK, DIALOG, "GetFreeDialog" },
    { 0x4a3f5558, B_A | B_BACK, DIALOG, "PopupBoostDialog" },
    { 0x4a3f88e0, B_A | B_BACK, DIALOG, "ShopModalDialog" },
    { 0x4a3f757c, B_BACK, NODLG, NULL, "ProfileTab" },          /* Stats: no table to scroll */
    { 0x4a3f3460, B_UP | B_DOWN | B_BACK, NODLG, NULL, "Credits" },   /* scroll speed */
    { 0x4a3f36d4, B_A | B_2 | B_BACK, NODLG, endgame_before, "EndGameScene" },
    { 0x4a3f83dc, B_LEFT | B_RIGHT | B_A | B_1 | B_BACK, NODLG, basket_before, "ShopBasket" },
    { 0x4a3f863c, B_ARROWS | B_A | B_BACK, { 0, 0, 0x57 }, shop_before, "Shop" },  /* the departments */
    { 0x4a3f8150, B_LEFT | B_RIGHT | B_A | B_BACK, NODLG, NULL, "SelectModeScene" },   /* Classic / Hunter */
    /* "You will need these tricks": A plays (0x4a0e333c, while +0x1b8 is 0:
     * Up would move to the tricks row, so it stays off) */
    { 0x4a3f94a0, B_A | B_BACK, NODLG, NULL, "TricksWindow" },
    { 0x4a3f8b28, B_LEFT | B_RIGHT | B_A | B_TABS | B_BACK, NODLG, levels_before, "Select_trackScene" },
    /* Select Location: LocationScroller's Left/Right press its arrows
     * (0x4a06c7c8), TrackScene's A its Continue (0x4a0d5380); every
     * delegate gets every key, so the scroller's entry covers both. */
    { 0x4a3f4e28, B_LEFT | B_RIGHT | B_A | B_BACK, NODLG, NULL, "LocationScroller" },
    { 0x4a3f8d8c, B_A | B_BACK, NODLG, NULL, "TrackScene" },
    { MAINSCENE_KEYPAD_VT, B_UP | B_DOWN | B_A | B_BACK, NODLG, mainscene_before, "MainScene" },
};
#define NSCREENS (int)(sizeof(s_screens) / sizeof(s_screens[0]))

int vec_menupad_before(int32_t key)
{
    int i;
    for (i = 0; i < NSCREENS; i++) {
        uint8_t *d = vec_keypad_find(s_screens[i].vt);
        if (!d)
            continue;
        if (!(s_screens[i].keys & key_bit(key)))
            return 1;
        return s_screens[i].before && s_screens[i].before(d - KEYPAD_TO_OBJECT, key, &s_screens[i].d);
    }
    return key != KEY_BACK;   /* a screen not checked yet: Back only (and never a pseudo-key) */
}
