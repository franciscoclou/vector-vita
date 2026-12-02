/* The main menu, adjusted for an offline Vita port.
 *
 * MainScene init (0x4a079de0, reached through its vtable slot 0x4a3f5204,
 * docs/RE_NOTES.md "Main menu buttons") builds the menu. patches.c keeps
 * the FOLLOW US label out of it; here init is wrapped to hide buttons:
 * Get Free (the scene keeps it at +0x15c), More Games (a child of the same
 * menu) and Facebook and Twitter (in the scene's button list, +0x130,
 * which they leave), recognised by their handlers. Hiding a CCMenuItemSprite also hides its
 * images, which live in a shared sprite batch. And the
 * s3eOSExec extension handles links: the cross-promotion banner (Shadow
 * Fight 2 on Google Play; assets.c draws the Vita port over it) opens
 * nothing.
 */
#include "s3e/s3e_internal.h"
#include "s3e/game.h"
#include "platform/platform.h"

#include <string.h>

#define MAINSCENE_INIT      0x4a079de0
#define MAINSCENE_INIT_SLOT 0x4a3f5204   /* MainScene vtable entry */
#define MAINSCENE_GET_FREE  0x15c
#define NODE_SET_VISIBLE    0x6c         /* as the builder hides the connect sprite */
#define MAINSCENE_BUTTONS   0x130        /* std::vector<CCMenuItem *>: begin, end */
#define NODE_CHILDREN       0xa8         /* CCArray *, its ccArray at +0x14 */
#define NODE_PARENT         0xac         /* CCNode::setParent 0x4a1bf80c */
#define MORE_GAMES_HANDLER  0x4a076e80
#define FACEBOOK_HANDLER    0x4a076e58
#define TWITTER_HANDLER     0x4a076e6c

#define AUTHOR_URL   "https://github.com/franciscoclou"

typedef int (*init_fn)(void *self);
typedef void (*set_visible_fn)(void *node, int visible);

static void hide(void *node)
{
    ((set_visible_fn)VT(node, NODE_SET_VISIBLE))(node, 0);
}

/* A CCMenuItem keeps its selector among its first fields; look for the
 * handler's address rather than rely on one cocos2d-x layout. */
static int has_handler(void *item, uint32_t link)
{
    const uint32_t want = (uint32_t)(uintptr_t)G(link);
    const uint32_t *w = item;
    int i;
    for (i = 0; i < 0x180 / 4; i++)
        if (w[i] == want)
            return 1;
    return 0;
}

static int mainscene_init(void *self)
{
    int r = ((init_fn)G(MAINSCENE_INIT))(self);
    void *get_free = *(void **)((uint8_t *)self + MAINSCENE_GET_FREE);
    void **it = *(void ***)((uint8_t *)self + MAINSCENE_BUTTONS);
    void **end = *(void ***)((uint8_t *)self + MAINSCENE_BUTTONS + 4);
    int hidden = 0;

    if (get_free) {
        uint8_t *menu = *(uint8_t **)((uint8_t *)get_free + NODE_PARENT);
        uint8_t *children = menu ? *(uint8_t **)(menu + NODE_CHILDREN) : NULL;
        uint32_t *ca = children ? *(uint32_t **)(children + 0x14) : NULL;
        uint32_t i;
        hide(get_free);
        hidden++;
        for (i = 0; ca && i < ca[0]; i++) {
            void *item = ((void **)(uintptr_t)ca[2])[i];
            if (item && has_handler(item, MORE_GAMES_HANDLER)) {
                hide(item);
                hidden++;
            }
        }
    }
    /* Facebook and Twitter also leave the list: the gamepad handler
     * (menupad.c) walks it, and unselecting a hidden CCMenuItemSprite
     * shows its image again. The list's other user (0x4a076bbc) only
     * enables and disables its buttons. */
    {
        void **out = it;
        for (; it && it < end; it++)
            if (*it && (has_handler(*it, FACEBOOK_HANDLER) || has_handler(*it, TWITTER_HANDLER))) {
                hide(*it);
                hidden++;
            } else
                *out++ = *it;
        if (out)
            *(void ***)((uint8_t *)self + MAINSCENE_BUTTONS + 4) = out;
    }
    LOGI("menu: built, %d of 4 buttons hidden (Get Free, More Games, Facebook, Twitter)", hidden);
    return r;
}

void vec_menu_install(void)
{
    void **slot = (void **)G(MAINSCENE_INIT_SLOT);
    if (*slot != G(MAINSCENE_INIT)) {
        LOGW("menu: MainScene init slot holds %p, not %p; left alone", *slot, G(MAINSCENE_INIT));
        return;
    }
    *slot = (void *)mainscene_init;
}

/* --- s3eOSExec (hash 0xc121bcf7, two slots) ------------------------------
 * Wrapper 0x4a3458ac calls slot 0 as Execute(url, exit), the game's "open
 * a link"; slot 1 is taken to be Available. The
 * Shadow Fight 2 banner's link is dropped (the banner only advertises the
 * Vita port); anything social goes to the port's author. */

static int32_t osexec_available(void) { return 1; }

static int32_t osexec_execute(const char *url, int32_t exit)
{
    const char *to = url;
    if (!url)
        return S3E_RESULT_ERROR;
    if (strstr(url, "shadowfight") || strstr(url, "appsflyer")) {
        /* The banner stays (it shows the Vita port of Shadow Fight 2), but
         * tapping it opens nothing. */
        LOGI("s3eOSExecExecute(%s): the banner opens nothing", url);
        return S3E_RESULT_SUCCESS;
    } else if (strstr(url, "facebook.com") || strstr(url, "twitter.com"))
        to = AUTHOR_URL;
    LOGI("s3eOSExecExecute(%s)%s%s", url, to != url ? " -> " : "", to != url ? to : "");
    vec_plat_open_url(to);
    return S3E_RESULT_SUCCESS;
}

int vec_osexec_ext(uint32_t hash, void *table, uint32_t size)
{
    /* The wrapper calls slot 0 with (url, exit). */
    void *t[2] = { (void *)osexec_execute, (void *)osexec_available };
    if (hash != 0xc121bcf7u || !table || size != sizeof(t))
        return 0;
    memcpy(table, t, size);
    LOGI("s3eExtGetHash: s3eOSExec provided");
    return 1;
}
