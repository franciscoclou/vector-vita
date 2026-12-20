/* The Options dialog's Controls page.
 *
 * OptionDialog init (0x4a0967fc, vtable slot 0x4a3f693c) is wrapped. After
 * it has built the dialog, a "Controls" button is added at the bottom
 * right (the dialog's own back button, mirrored, as "Continue" is drawn on
 * other screens). It swaps the dialog's rows for a page of the Vita's
 * buttons and what they do (input.c), and back. Everything is made with
 * the game's own cocos2d-x calls, as the dialog makes its rows: labels in
 * its font, sizes and colours, its sprite frames; only the button glyphs
 * are the port's (src/assets/controls, scripts/make_controls_icons.py,
 * served by assets.c). docs/RE_NOTES.md "Options dialog" has the layout.
 */
#include "s3e/s3e_internal.h"
#include "s3e/game.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

#define OPTIONS_INIT      0x4a0967fc
#define OPTIONS_INIT_SLOT 0x4a3f693c
#define OPTIONS_DTOR      0x4a095cf0   /* vtable 0x4a3f67e0 slot 1 */
#define OPTIONS_DTOR_SLOT 0x4a3f67e4
#define OPTIONS_DEL       0x4a095d98   /* slot 2, deleting */
#define OPTIONS_DEL_SLOT  0x4a3f67e8

#define PAUSE_TOGGLE_X 290.0f   /* the pause menu's Controls button (y 490) */

/* OptionDialog fields (words) */
#define DLG_WIDTH   0x12c   /* float, the design size: 960 x 544 */
#define DLG_HEIGHT  0x130
#define DLG_SCALE   0x194   /* float content scale; labels get 1/scale */
#define DLG_CONTENT 0x118   /* the layer everything is in */
#define DLG_TITLE   0x134   /* "Options" */
#define DLG_SUFFIX  0x198   /* std::string: the sprite frames' suffix, as in "backButton" + it + ".png" */

/* cocos2d-x 2.x, as linked in 1.2.0 */
#define LABEL_CREATE      0x4a1d57c8   /* CCLabelTTF::create(text, font, size) */
#define SPRITE_FILE       0x4a2b4adc   /* CCSprite::create(file) */
#define SPRITE_FRAME      0x4a2b4c5c   /* CCSprite::createWithSpriteFrameName(name) */
#define ITEM_CREATE       0x4a1de714   /* CCMenuItemSprite::create(normal, selected, target, sel) */
#define MENU_CREATE       0x4a1db7e0   /* CCMenu::create(item, ..., NULL) */
#define LOCALIZATION      0x4a06c290   /* the game's localization */
#define LOC_FONT          0x4a068d30   /* its font for the language: std::string {begin, end, cap} */
#define OPERATOR_DELETE   0x4a34282c
#define VT_MENU           0x4a4015d8   /* CCMenu vtable */
#define VT_BATCH          0x4a403650   /* CCSpriteBatchNode vtable */

#define NODE_SET_SCALE_X  0x28
#define NODE_SET_SCALE    0x38
#define NODE_SET_POSITION 0x40
#define NODE_SET_ANCHOR   0x58
#define NODE_SET_VISIBLE  0x6c
#define NODE_IS_VISIBLE   0x70
#define NODE_ADD_CHILD    0xa8         /* (child, z) */
#define LABEL_SET_COLOR   0x188
#define NODE_CHILDREN     0xa8         /* field: CCArray *, its ccArray at +0x14: num, max, arr */
#define NODE_POS_X        0x2c         /* field: position */
#define NODE_SCALE_X      0x20         /* field */

typedef struct { float x, y; } point;
typedef struct { uint8_t r, g, b; } color3;

typedef int (*init_fn)(void *self);
typedef void *(SOFTFP *label_create_fn)(const char *text, const char *font, float size);
typedef void *(*sprite_fn)(const char *name);
typedef void *(*item_fn)(void *normal, void *selected, void *target, void *sel, int adj);
typedef void (SOFTFP *set_float_fn)(void *node, float v);
typedef void (*set_point_fn)(void *node, const point *p);
typedef void (*set_bool_fn)(void *node, int v);
typedef int (*get_bool_fn)(void *node);
typedef void (*add_child_fn)(void *parent, void *child, int z);
typedef void (*set_color_fn)(void *node, const color3 *c);

static const color3 WHITE = { 0xff, 0xff, 0xff };
static const color3 BLUE = { 0xb4, 0xd9, 0xf0 };   /* the dialog's row labels */
static const color3 GOLD = { 0xf4, 0xc4, 0x4a };   /* the port's credit */

/* Where a page is drawn: the Options dialog's content layer, or the
 * port's own layer in the pause menu. Helpers work on H, the host being
 * built or shown. */
#define MAX_NODES 64
typedef struct {
    void *dialog, *layer;          /* dialog: the OptionDialog, or the PauseLayer */
    float cx, cy, k, s;            /* layer centre, layer scale, content scale */
    char font[96];
    void *page[MAX_NODES];         /* the Controls page's nodes */
    int npage;
    void *rows[MAX_NODES];         /* the dialog's own nodes the page replaces */
    int rows_visible[MAX_NODES];
    int nrows;
    void *own[MAX_NODES];          /* every node the port added */
    int nown;
    void *label_controls, *label_options;
    void *backdrop;                /* pause: the dark layer behind the page */
    int showing;
} page_host;
static page_host s_opt, s_pause, *H = &s_opt;

static void set_visible(void *node, int v) { ((set_bool_fn)VT(node, NODE_SET_VISIBLE))(node, v); }
static int is_visible(void *node) { return ((get_bool_fn)VT(node, NODE_IS_VISIBLE))(node); }

/* Screen pixels (y from the top, 960 x 544) to the content layer, which
 * is scaled by k about the screen's centre. */
static void place(void *node, float sx, float sy_top)
{
    point p;
    p.x = H->cx + (sx - H->cx) / H->k;
    p.y = H->cy + ((544.0f - sy_top) - H->cy) / H->k;
    ((set_point_fn)VT(node, NODE_SET_POSITION))(node, &p);
}

static void anchor(void *node, float x, float y)
{
    point p = { x, y };
    ((set_point_fn)VT(node, NODE_SET_ANCHOR))(node, &p);
}

static void add(void *node, int z, int on_page)
{
    ((add_child_fn)VT(H->layer, NODE_ADD_CHILD))(H->layer, node, z);
    if (H->nown < MAX_NODES)
        H->own[H->nown++] = node;
    if (on_page && H->npage < MAX_NODES) {
        H->page[H->npage++] = node;
        set_visible(node, 0);
    }
}

/* A label as the dialog makes them: size 70 (100 for titles), 1/scale. */
static void *label(const char *text, float size, const color3 *c, float ax, float sx, float sy, int on_page)
{
    void *l = ((label_create_fn)G(LABEL_CREATE))(text, H->font, size);
    if (!l)
        return NULL;
    ((set_color_fn)VT(l, LABEL_SET_COLOR))(l, c);
    anchor(l, ax, 0.5f);
    place(l, sx, sy);
    ((set_float_fn)VT(l, NODE_SET_SCALE))(l, 1.0f / H->s);
    add(l, 3, on_page);
    return l;
}

/* A button glyph, h pixels high on the screen; returns its width there. */
static float glyph(const char *name, float sx, float sy, float h, float aspect, int on_page)
{
    char file[64];
    void *sp;
    snprintf(file, sizeof(file), "vecport_btn_%s.png", name);
    if (!(sp = ((sprite_fn)G(SPRITE_FILE))(file))) {
        LOGW("controls: no sprite for %s", file);
        return h * aspect;
    }
    anchor(sp, 0.0f, 0.5f);
    place(sp, sx, sy);
    /* the glyphs are 96 px high */
    ((set_float_fn)VT(sp, NODE_SET_SCALE))(sp, h / 96.0f / H->k);
    add(sp, 3, on_page);
    return h * aspect;
}

/* A glyph's drawn width per height: round buttons 1; the START/SELECT and
 * L/R pills (176 and 112 wide) are drawn at the round ones' scale (96). */
static float aspect_of(const char *g)
{
    if (!strcmp(g, "start") || !strcmp(g, "select"))
        return 176.0f / 96.0f;
    if (!strcmp(g, "l") || !strcmp(g, "r"))
        return 112.0f / 96.0f;
    return 1.0f;
}

#define GLYPH_H 34.0f

/* A row: its glyphs right-aligned to the column's axis, the action just
 * after it, so every label is as near its buttons and the labels share
 * one left edge. */
#define GLYPH_GAP  6.0f
#define LABEL_GAP 14.0f

static void row(float axis, float y, const char *const *glyphs, const char *action)
{
    float w = 0.0f, x;
    int i;
    for (i = 0; glyphs[i]; i++)
        w += GLYPH_H * aspect_of(glyphs[i]) + (i ? GLYPH_GAP : 0.0f);
    x = axis - w;
    for (i = 0; glyphs[i]; i++)
        x += glyph(glyphs[i], x, y, GLYPH_H, aspect_of(glyphs[i]), 1) + GLYPH_GAP;
    label(action, 70.0f, &BLUE, 0.0f, axis + LABEL_GAP, y, 1);
}

static void build_page(void)
{
    static const char *const jump[] = { "cross", "dpad_up", NULL };
    static const char *const slide[] = { "circle", "dpad_down", NULL };
    static const char *const triangle[] = { "triangle", NULL };
    static const char *const square[] = { "square", NULL };
    static const char *const start[] = { "start", NULL };
    static const char *const resume[] = { "cross", "circle", "start", NULL };
    static const char *const select[] = { "select", NULL };
    static const char *const move[] = { "dpad_left", "dpad_right", NULL };
    static const char *const cross[] = { "cross", NULL };
    static const char *const circle[] = { "circle", NULL };
    static const char *const tabs[] = { "l", "r", NULL };
    /* three columns of equal rank, centred: header x, glyph axis */
    static const float run_x = 78.0f, run_axis = 152.0f;
    static const float pause_x = 330.0f, pause_axis = 472.0f;
    static const float menu_x = 693.0f, menu_axis = 778.0f;
    static const float hy = 178.0f, r0 = 224.0f, pitch = 42.0f;
    void *title = H == &s_opt ? *(void **)((uint8_t *)H->dialog + DLG_TITLE) : NULL;
    float ty = 128.0f;

    if (title) {   /* where the dialog put "Options" */
        const float *p = (const float *)((uint8_t *)title + NODE_POS_X);
        ty = 544.0f - (H->cy + (p[1] - H->cy) * H->k);
    }
    label("Controls", 100.0f, &WHITE, 0.5f, 480.0f, ty, 1);
    label("by franciscoclou", 56.0f, &GOLD, 1.0f, 882.0f, ty + 4.0f, 1);   /* a byline */

    label("In a run", 78.0f, &WHITE, 0.0f, run_x, hy, 1);
    row(run_axis, r0, jump, "Jump");
    row(run_axis, r0 + pitch, slide, "Slide");
    row(run_axis, r0 + 2 * pitch, square, "Gadget");
    row(run_axis, r0 + 3 * pitch, triangle, "Restart");
    row(run_axis, r0 + 4 * pitch, start, "Pause");

    label("Paused", 78.0f, &WHITE, 0.0f, pause_x, hy, 1);
    row(pause_axis, r0, resume, "Resume");
    row(pause_axis, r0 + pitch, triangle, "Restart");
    row(pause_axis, r0 + 2 * pitch, select, "Leave level");
    row(pause_axis, r0 + 3 * pitch, square, "Controls");

    /* the D-pad and the left stick move; up/down are in the run's column */
    label("Menus", 78.0f, &WHITE, 0.0f, menu_x, hy, 1);
    row(menu_axis, r0, move, "Move");
    row(menu_axis, r0 + pitch, cross, "Choose");
    row(menu_axis, r0 + 2 * pitch, circle, "Back");
    row(menu_axis, r0 + 3 * pitch, tabs, "Tabs");
}

static int is_back_menu(void *node);

static int ours(void *n)
{
    int i;
    for (i = 0; i < H->nown; i++)
        if (H->own[i] == n)
            return 1;
    return 0;
}

/* What the page replaces: the rows, and the title it renames. Not the
 * back button's menu, not the port's own nodes, and not what the sprite
 * batches hold outside the rows' band (the bars, the title's underline,
 * the back button's images): only the batches' sprites inside it. Taken
 * when the page opens, as the dialog adds some (its sliders' ends) after
 * init. */
static int in_band(void *sp)
{
    float y;
    if (!sp)
        return 0;
    y = ((const float *)((uint8_t *)sp + NODE_POS_X))[1];
    return y > 60.0f && y < 440.0f;
}

static void collect_rows(void)
{
    uint8_t *children = *(uint8_t **)((uint8_t *)H->layer + NODE_CHILDREN);
    uint32_t *ca = children ? *(uint32_t **)(children + 0x14) : NULL, i;
    H->nrows = 0;
    for (i = 0; ca && i < ca[0]; i++) {
        void *n = ((void **)(uintptr_t)ca[2])[i];
        if (!n || ours(n) || is_back_menu(n))
            continue;
        if (*(void **)n == G(VT_BATCH)) {
            uint8_t *bc = *(uint8_t **)((uint8_t *)n + NODE_CHILDREN);
            uint32_t *bca = bc ? *(uint32_t **)(bc + 0x14) : NULL, j, inside = 0;
            for (j = 0; bca && j < bca[0]; j++)
                inside += in_band(((void **)(uintptr_t)bca[2])[j]);
            if (bca && inside == bca[0]) {   /* the rows' own batch: all of it */
                if (H->nrows < MAX_NODES)
                    H->rows[H->nrows++] = n;
                continue;
            }
            for (j = 0; bca && j < bca[0]; j++) {
                void *sp = ((void **)(uintptr_t)bca[2])[j];
                if (in_band(sp) && H->nrows < MAX_NODES)
                    H->rows[H->nrows++] = sp;
            }
        } else if (H->nrows < MAX_NODES)
            H->rows[H->nrows++] = n;
    }
}

static void show_page(int on)
{
    int i;
    if (on == H->showing)
        return;
    if (on && H == &s_opt)
        collect_rows();
    for (i = 0; i < H->nrows; i++) {
        if (on) {
            H->rows_visible[i] = is_visible(H->rows[i]);
            set_visible(H->rows[i], 0);
        } else
            set_visible(H->rows[i], H->rows_visible[i]);
    }
    for (i = 0; i < H->npage; i++)
        set_visible(H->page[i], on);
    if (H->label_controls)
        set_visible(H->label_controls, !on);
    if (H->label_options)
        set_visible(H->label_options, on);
    if (H->backdrop)
        set_visible(H->backdrop, on);
    H->showing = on;
    LOGI("controls: %s page %s (%d of the dialog's nodes %s)", H == &s_opt ? "Options" : "pause",
         on ? "shown" : "closed", H->nrows, on ? "hidden" : "back");
}

/* The button's selector: (target->*sel)(sender), target = the dialog or
 * the pause layer. */
static void on_toggle(void *target, void *sender)
{
    (void)sender;
    if (target && target == s_opt.dialog)
        H = &s_opt;
    else if (target && target == s_pause.dialog)
        H = &s_pause;
    else
        return;
    show_page(!H->showing);
}

/* The back button's menu: a CCMenu whose item sits below the panel. */
static int is_back_menu(void *node)
{
    uint8_t *children;
    uint32_t *ca;
    if (*(void **)node != G(VT_MENU))
        return 0;
    children = *(uint8_t **)((uint8_t *)node + NODE_CHILDREN);
    ca = children ? *(uint32_t **)(children + 0x14) : NULL;
    if (!ca || !ca[0])
        return 0;
    return ((const float *)((uint8_t *)((void **)(uintptr_t)ca[2])[0] + NODE_POS_X))[1] < 0.0f;
}

/* the language's font, as the dialog's own labels */
static void load_font(void)
{
    uint32_t str[4] = { 0 };
    ((void (*)(uint32_t *, void *))G(LOC_FONT))(str, ((void *(*)(void))G(LOCALIZATION))());
    if (str[0]) {
        snprintf(H->font, sizeof(H->font), "%s", (const char *)(uintptr_t)str[0]);
        ((void (*)(void *))G(OPERATOR_DELETE))((void *)(uintptr_t)str[0]);
    }
}

/* The sprite frames' suffix of the Options dialog (std::string +0x198) */
static const char *suffix_of(void *dialog)
{
    static char suffix[32];
    const char *const *sfx = (const char *const *)((uint8_t *)dialog + DLG_SUFFIX);
    suffix[0] = 0;
    if (sfx[0] && sfx[1] > sfx[0] && (size_t)(sfx[1] - sfx[0]) < sizeof(suffix)) {
        memcpy(suffix, sfx[0], (size_t)(sfx[1] - sfx[0]));
        suffix[sfx[1] - sfx[0]] = 0;
    }
    return suffix;
}

/* The toggle: the dialog's back button mirrored, at bx (y 490), the word
 * "Controls" right-aligned 42 px left of it (the other word, "back", in
 * its place while the page shows), and the Vita button that does the
 * same at gx, gy. The target is the dialog, as for its own buttons. */
static int add_toggle(void *target, const char *suffix, float bx, const char *gname, float gx, float gy,
                      const char *back)
{
    char name[80];
    void *normal, *pressed, *item, *menu;
    snprintf(name, sizeof(name), "backButton%s.png", suffix);
    normal = ((sprite_fn)G(SPRITE_FRAME))(name);
    snprintf(name, sizeof(name), "backButton_pressed%s.png", suffix);
    pressed = ((sprite_fn)G(SPRITE_FRAME))(name);
    if (!normal || !pressed) {
        LOGW("controls: no back button frames (suffix \"%s\"); no page", suffix);
        return 0;
    }
    item = ((item_fn)G(ITEM_CREATE))(normal, pressed, target, (void *)on_toggle, 0);
    menu = item ? ((void *(*)(void *, ...))G(MENU_CREATE))(item, NULL) : NULL;
    if (!menu)
        return 0;
    {
        point zero = { 0.0f, 0.0f };
        ((set_point_fn)VT(menu, NODE_SET_POSITION))(menu, &zero);
    }
    /* This CCMenuItemSprite does not add its images as children: the
     * dialog puts its back button's two sprites in a batch at the item's
     * place, and the item only shows one or the other. So the images go
     * in the layer here, at the item's place, mirrored. */
    place(item, bx, 490.0f);
    place(normal, bx, 490.0f);
    place(pressed, bx, 490.0f);
    ((set_float_fn)VT(normal, NODE_SET_SCALE_X))(normal, -1.0f);
    ((set_float_fn)VT(pressed, NODE_SET_SCALE_X))(pressed, -1.0f);
    add(normal, 3, 0);
    add(pressed, 3, 0);
    add(menu, 3, 0);
    glyph(gname, gx, gy, 32.0f, 1.0f, 0);
    H->label_controls = label("Controls", 70.0f, &WHITE, 1.0f, bx - 42.0f, 490.0f, 0);
    H->label_options = label(back, 70.0f, &WHITE, 1.0f, bx - 42.0f, 490.0f, 0);
    if (H->label_options)
        set_visible(H->label_options, 0);
    return 1;
}

static void build(void *dialog)
{
    H = &s_opt;
    memset(H, 0, sizeof(*H));
    H->dialog = dialog;
    H->layer = *(void **)((uint8_t *)dialog + DLG_CONTENT);
    if (!H->layer)
        return;
    H->cx = *(float *)((uint8_t *)dialog + DLG_WIDTH) * 0.5f;
    H->cy = *(float *)((uint8_t *)dialog + DLG_HEIGHT) * 0.5f;
    H->k = *(float *)((uint8_t *)H->layer + NODE_SCALE_X);
    H->s = *(float *)((uint8_t *)dialog + DLG_SCALE);
    if (!(H->k > 0.1f && H->k < 10.0f) || !(H->s > 0.1f && H->s < 10.0f) || H->cx < 100.0f) {
        LOGW("controls: unexpected dialog layout (centre %.0f,%.0f, scale %.3f, content %.3f); no page",
             (double)H->cx, (double)H->cy, (double)H->k, (double)H->s);
        return;
    }
    load_font();

    build_page();

    if (!add_toggle(dialog, suffix_of(dialog), 880.0f, "triangle", 676.0f, 490.0f, "Options"))
        return;
    LOGI("controls: page added to OptionDialog %p (%d nodes on the page, font %s)", dialog, H->npage,
         H->font);
}

/* The Vita's buttons in the dialog (menupad.c calls this for each key
 * press while OptionDialog is up): Triangle opens and closes the page;
 * while it shows, Circle closes it and nothing else reaches the dialog,
 * whose arrows would move the hidden sliders and Cross change the
 * language. 1 = the key is handled here. */
int vec_controls_key(int toggle, int back)
{
    H = &s_opt;
    if (!H->dialog || !H->npage)
        return 0;
    if (toggle) {
        show_page(!H->showing);
        return 1;
    }
    if (!H->showing)
        return 0;
    if (back)
        show_page(0);
    return 1;
}

/* The same in the pause menu (input.c, for each button press while
 * paused): Square opens and closes the page; while it shows, Circle and
 * Start close it and every other button does nothing (the pause menu's
 * buttons are under it). 1 = the press is handled here. */
int vec_controls_pause_key(int toggle, int back)
{
    H = &s_pause;
    if (!H->dialog || !H->npage)
        return 0;
    if (toggle) {
        show_page(!H->showing);
        return 1;
    }
    if (!H->showing)
        return 0;
    if (back)
        show_page(0);
    return 1;
}

/* While a page shows, touches that start on it go nowhere (input.c). In
 * the Options dialog, those on the panel: its sliders take them by
 * position, visible or not. In the pause menu, all but those on the
 * toggle, as the menu's own buttons are under the page. */
int vec_controls_blocks_touch(int x, int y)
{
    if (s_opt.showing && y > 95 && y < 432 && x >= 0 && x < 960)
        return 1;
    if (s_pause.showing)
        return !(y > 440 && x > PAUSE_TOGGLE_X - 200 && x < PAUSE_TOGGLE_X + 40);
    return 0;
}

typedef void *(*dtor_fn)(void *self);

static void forget(void *self)
{
    vec_menupad_options_closed(self);
    if (self == s_opt.dialog)
        memset(&s_opt, 0, sizeof(s_opt));
}

static void *options_dtor(void *self)
{
    forget(self);
    return ((dtor_fn)G(OPTIONS_DTOR))(self);
}

static void *options_del(void *self)
{
    forget(self);
    return ((dtor_fn)G(OPTIONS_DEL))(self);
}

static int options_init(void *self)
{
    int r = ((init_fn)G(OPTIONS_INIT))(self);
    build(self);
    return r;
}

/* --- the pause menu ----------------------------------------------------------
 * PauseLayer (vtable 0x4a3f6a48, also the fail screen) is built by init
 * 0x4a0a012c (slot 0x4a3f6ba4) when the run first pauses; the layer sits
 * at 0,0, scale 1, so screen pixels place. After it, a glyph
 * goes above each of its buttons the Vita's buttons press (input.c): the
 * menu button Select, restart Triangle, play Cross. As the layer's
 * children they show and hide with it.
 *
 * And the Controls page: a toggle in the bottom row, between the menu
 * button and the sound toggle, as in the Options dialog (the back button
 * mirrored, "Controls", Square above it as the other hints). The page
 * goes in a layer of the port's own, scaled as the Options dialog scales
 * its content (RE_NOTES "Options rows"), over a dark CCLayerColor that
 * covers the pause menu, as the pause layer covers the run (its own is
 * 0x000000c9 at scale 5, z -2). The layer's destructor (slots 1 and 2)
 * forgets it. */
#define PAUSE_INIT       0x4a0a012c
#define PAUSE_INIT_SLOT  0x4a3f6ba4
#define PAUSE_DTOR       0x4a09ce4c   /* vtable 0x4a3f6a48 slot 1 */
#define PAUSE_DTOR_SLOT  0x4a3f6a4c
#define PAUSE_DEL        0x4a09d328   /* slot 2, deleting */
#define PAUSE_DEL_SLOT   0x4a3f6a50
#define LAYER_CREATE     0x4a1d7330   /* CCLayer::create() */
#define LAYER_COLOR      0x4a1d7434   /* CCLayerColor::create(const ccColor4B &) */
#define SETTINGS         0x4a102ee8   /* MySettings */
#define SETTINGS_SCALE   0x24         /* float: the content scale (vtbl+8) */
#define SETTINGS_SUFFIX  0x4          /* vtbl: std::string (out, this): the art's suffix */
#define FRAME_CACHE      0x4a2b6ed8   /* CCSpriteFrameCache::sharedSpriteFrameCache() */
#define FRAME_CACHE_ADD  0x4a2b9438   /* ->addSpriteFramesWithFile(plist) */

/* The back button's frames, which the run does not load: from the plist
 * the Options dialog loads them from, named as it names it (base +
 * suffix + ".plist"). The cache skips a plist it holds. */
static const char *pause_frames(uint8_t *settings)
{
    static char suffix[32];
    static const char *const plists[] = { "common_content1", "option_dialog_content" };
    uint32_t str[4] = { 0 };
    char name[96];
    unsigned i;

    suffix[0] = 0;
    ((void (*)(uint32_t *, void *))VT(settings, SETTINGS_SUFFIX))(str, settings);
    if (str[0]) {
        snprintf(suffix, sizeof(suffix), "%.*s", (int)(str[1] - str[0]), (const char *)(uintptr_t)str[0]);
        ((void (*)(void *))G(OPERATOR_DELETE))((void *)(uintptr_t)str[0]);
    }
    snprintf(name, sizeof(name), "backButton%s.png", suffix);
    for (i = 0; i < sizeof(plists) / sizeof(plists[0]) && !((sprite_fn)G(SPRITE_FRAME))(name); i++) {
        char plist[96];
        snprintf(plist, sizeof(plist), "%s%s.plist", plists[i], suffix);
        LOGI("controls: loading %s for the back button", plist);
        ((void (*)(void *, const char *))G(FRAME_CACHE_ADD))(((void *(*)(void))G(FRAME_CACHE))(), plist);
    }
    return suffix;
}

static void pause_glyph(void *layer, const char *name, float sx)
{
    char file[64];
    const float h = 26.0f, sy = 452.0f;   /* above the buttons (centres at y 490) */
    void *sp;
    point p;
    snprintf(file, sizeof(file), "vecport_btn_%s.png", name);
    if (!(sp = ((sprite_fn)G(SPRITE_FILE))(file)))
        return;
    anchor(sp, 0.5f, 0.5f);
    p.x = sx;
    p.y = 544.0f - sy;
    ((set_point_fn)VT(sp, NODE_SET_POSITION))(sp, &p);
    ((set_float_fn)VT(sp, NODE_SET_SCALE))(sp, h / 96.0f);
    ((add_child_fn)VT(layer, NODE_ADD_CHILD))(layer, sp, 10);
}

static void pause_page(void *pause)
{
    static const uint8_t dark[4] = { 0, 0, 0, 0xf8 };
    uint8_t *settings = ((uint8_t *(*)(void))G(SETTINGS))();
    void *layer, *backdrop;

    H = &s_pause;
    memset(H, 0, sizeof(*H));
    if (!settings)
        return;
    H->s = *(float *)(settings + SETTINGS_SCALE);
    H->cx = 480.0f;
    H->cy = 272.0f;
    H->k = H->s * 544.0f / 1536.0f;
    if (960.0f * H->s / 2048.0f < H->k)
        H->k = 960.0f * H->s / 2048.0f;
    if (!(H->k > 0.1f && H->k < 10.0f) || !(H->s > 0.1f && H->s < 10.0f)) {
        LOGW("controls: content scale %.3f; no page in the pause menu", (double)H->s);
        return;
    }
    if (!(backdrop = ((void *(*)(const uint8_t *))G(LAYER_COLOR))(dark)) ||
        !(layer = ((void *(*)(void))G(LAYER_CREATE))()))
        return;
    ((set_float_fn)VT(backdrop, NODE_SET_SCALE))(backdrop, 5.0f);
    set_visible(backdrop, 0);
    ((add_child_fn)VT(pause, NODE_ADD_CHILD))(pause, backdrop, 50);
    ((set_float_fn)VT(layer, NODE_SET_SCALE))(layer, H->k);
    ((add_child_fn)VT(pause, NODE_ADD_CHILD))(pause, layer, 51);
    H->dialog = pause;
    H->layer = layer;
    H->backdrop = backdrop;
    load_font();
    build_page();
    if (!add_toggle(pause, pause_frames(settings), PAUSE_TOGGLE_X, "square", PAUSE_TOGGLE_X - 16.0f, 452.0f, "Back")) {
        H->npage = 0;   /* no way to close it by touch: no page */
        return;
    }
    LOGI("controls: page added to PauseLayer %p (%d nodes, scale %.3f, content %.3f, font %s)", pause,
         H->npage, (double)H->k, (double)H->s, H->font);
}

static int pause_init(void *self)
{
    int r = ((init_fn)G(PAUSE_INIT))(self);
    pause_glyph(self, "select", 80.0f);
    pause_glyph(self, "triangle", 797.0f);
    pause_glyph(self, "cross", 878.0f);
    pause_page(self);
    return r;
}

static void *pause_dtor(void *self)
{
    if (self == s_pause.dialog)
        memset(&s_pause, 0, sizeof(s_pause));
    return ((dtor_fn)G(PAUSE_DTOR))(self);
}

static void *pause_del(void *self)
{
    if (self == s_pause.dialog)
        memset(&s_pause, 0, sizeof(s_pause));
    return ((dtor_fn)G(PAUSE_DEL))(self);
}

/* --- the tutorial's prompts --------------------------------------------------
 * SceneMobile's virtual 0x4a0ae794 (slot 0x4a3f7c58) shows "Swipe Up:
 * Jump" and the like: a label (+0x14c, help_*_txt + help_*1 from
 * localization_all.xml) and a sliding hand, in a node (+0x148). The
 * direction is the event's +0x1ac -> int: 0 up, 1 down, 2 left, 3 right.
 * After it, the button that does the same goes left of the label, as its
 * child: Cross for up (jump), Circle for down (slide), the D-pad for the
 * sides. Any language, as the glyph is not text. */
#define HELP_SHOW        0x4a0ae794
#define HELP_SHOW_SLOT   0x4a3f7c58
#define SCENE_HELP_LABEL 0x14c
#define NODE_CONTENT_SIZE 0x68   /* CCNode::getContentSize, const CCSize & */

typedef void (*help_fn)(void *self, void *event);

static void help_show(void *self, void *event)
{
    static const char *const glyphs[] = { "cross", "circle", "dpad_left", "dpad_right" };
    void *label, *sp;
    const float *size;
    int dir;
    char file[64];
    point p;

    ((help_fn)G(HELP_SHOW))(self, event);
    label = *(void **)((uint8_t *)self + SCENE_HELP_LABEL);
    dir = event ? **(int **)((uint8_t *)event + 0x1ac) : -1;
    if (!label || dir < 0 || dir > 3)
        return;
    size = ((const float *(*)(void *))VT(label, NODE_CONTENT_SIZE))(label);
    snprintf(file, sizeof(file), "vecport_btn_%s.png", glyphs[dir]);
    if (!size || !(sp = ((sprite_fn)G(SPRITE_FILE))(file)))
        return;
    anchor(sp, 1.0f, 0.5f);
    p.x = -size[1] * 0.12f;
    p.y = size[1] * 0.5f;
    ((set_point_fn)VT(sp, NODE_SET_POSITION))(sp, &p);
    ((set_float_fn)VT(sp, NODE_SET_SCALE))(sp, size[1] * 0.5f / 96.0f);
    ((add_child_fn)VT(label, NODE_ADD_CHILD))(label, sp, 1);
}

void vec_controls_install(void)
{
    void **hslot = (void **)G(HELP_SHOW_SLOT);
    if (*hslot == G(HELP_SHOW))
        *hslot = (void *)help_show;
    else
        LOGW("controls: SceneMobile help slot holds %p, not %p; left alone", *hslot, G(HELP_SHOW));

    void **pslot = (void **)G(PAUSE_INIT_SLOT);
    void **d1 = (void **)G(PAUSE_DTOR_SLOT), **d2 = (void **)G(PAUSE_DEL_SLOT);
    if (*pslot == G(PAUSE_INIT) && *d1 == G(PAUSE_DTOR) && *d2 == G(PAUSE_DEL)) {
        *pslot = (void *)pause_init;
        *d1 = (void *)pause_dtor;
        *d2 = (void *)pause_del;
    } else
        LOGW("controls: PauseLayer slots hold %p %p %p; left alone", *pslot, *d1, *d2);

    void **slot = (void **)G(OPTIONS_INIT_SLOT);
    if (*slot != G(OPTIONS_INIT)) {
        LOGW("controls: OptionDialog init slot holds %p, not %p; left alone", *slot, G(OPTIONS_INIT));
        return;
    }
    *slot = (void *)options_init;
    slot = (void **)G(OPTIONS_DTOR_SLOT);
    if (*slot == G(OPTIONS_DTOR))
        *slot = (void *)options_dtor;
    slot = (void **)G(OPTIONS_DEL_SLOT);
    if (*slot == G(OPTIONS_DEL))
        *slot = (void *)options_del;
}
