/* Derbh member lookup by hash instead of a linear scan.
 *
 * Derbh (the game's .dz archive layer) opens an archive member with
 * FUN_4a3208ac(archive, name, mode), called by its user filesystem open
 * 0x4a320a54 for each mounted archive, newest first, until one has the
 * name. It strcasecmp()s the name against every member name of the
 * archive in turn, so an open cost ~6 ms on the Vita and boot (~340 opens)
 * spent ~2 s there. This is the same function with a hash index per
 * archive, built the first time the archive is searched; the entry of the
 * original is turned into a jump here (patches.c, vec_derbh_install).
 *
 * Archive fields used (Vector 1.2.0; docs/RE_NOTES.md "Derbh lookup"):
 *   +0x6c u16   member count
 *   +0x74 u8    mounted (searchable)
 *   +0x78 char* member names, NUL-separated, in member order
 *   +0x80 int   when 0, "dir\" with an empty dir means no dir
 *   +0x8c s16*  per member: a list terminated by -1 (dir index first)
 *   +0x94/+0x98 open handles: tail / head (linked through handle +8)
 * Called with Derbh's user filesystem lock held (file.c ufs_lock).
 */
#include "s3e/s3e_internal.h"
#include "s3e/game.h"
#include "platform/platform.h"

#include <stdlib.h>
#include <string.h>

#define DERBH_OPEN_ONE  0x4a3208ac   /* the function replaced */
#define DERBH_DIR_MATCH 0x4a320804   /* (archive, index, dir) -> 1 if the member is in dir */
#define DERBH_ALLOC     0x4a31ff18   /* the game's operator new */

#define A_COUNT   0x6c
#define A_MOUNTED 0x74
#define A_NAMES   0x78
#define A_DIRFLAG 0x80
#define A_LISTS   0x8c
#define A_TAIL    0x94
#define A_HEAD    0x98

typedef int (*dir_match_fn)(void *archive, uint32_t index, const char *dir);
typedef void *(*alloc_fn)(uint32_t size);

typedef struct {
    void *archive;
    const char *names;
    uint32_t count, sig;
    uint32_t mask;
    uint16_t *bucket;   /* member index + 1, 0 = empty */
    uint16_t *next;     /* chain, ascending member order */
    const char **name;  /* member index -> its name */
} vec_index;

#define MAX_INDEX 32
static vec_index s_index[MAX_INDEX];
static int s_nindex;

static inline unsigned char lower(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? c + 0x20 : c;
}

/* The game's strcasecmp (0x4a35fff4) folds A-Z only, as here. */
static int same(const char *a, const char *b)
{
    while (lower((unsigned char)*a) == lower((unsigned char)*b)) {
        if (!*a)
            return 1;
        a++;
        b++;
    }
    return 0;
}

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = (h ^ lower((unsigned char)*s)) * 16777619u;
    return h;
}

/* A cheap check that an archive struct still describes the same names. */
static uint32_t signature(const char *names, uint32_t count)
{
    uint32_t h = count * 2654435761u;
    int i;
    for (i = 0; i < 64 && names[i]; i++)
        h = (h ^ (unsigned char)names[i]) * 16777619u;
    return h;
}

static void index_free(vec_index *x)
{
    free(x->bucket);
    free(x->next);
    free(x->name);
    memset(x, 0, sizeof(*x));
}

static vec_index *index_for(uint8_t *a)
{
    const char *names = *(const char **)(a + A_NAMES);
    uint32_t count = *(uint16_t *)(a + A_COUNT), sig, nb, i;
    vec_index *x = NULL;
    const char *p;
    int k;

    if (!names || !count)
        return NULL;
    sig = signature(names, count);
    for (k = 0; k < s_nindex; k++) {
        if (s_index[k].archive != a)
            continue;
        if (s_index[k].names == names && s_index[k].count == count && s_index[k].sig == sig)
            return &s_index[k];
        x = &s_index[k];   /* the archive was rebuilt: index it again */
        index_free(x);
        break;
    }
    if (!x) {
        if (s_nindex == MAX_INDEX) {
            index_free(&s_index[0]);   /* rare: reuse the oldest slot */
            x = &s_index[0];
        } else {
            x = &s_index[s_nindex++];
        }
    }
    for (nb = 16; nb < count * 2; nb <<= 1) {}
    x->bucket = calloc(nb, sizeof(*x->bucket));
    x->next = calloc(count, sizeof(*x->next));
    x->name = malloc(count * sizeof(*x->name));
    if (!x->bucket || !x->next || !x->name) {
        index_free(x);
        return NULL;
    }
    for (i = 0, p = names; i < count; i++) {
        x->name[i] = p;
        p += strlen(p) + 1;
    }
    /* Insert last to first, so each chain is in ascending member order:
     * the original takes the first member, in order, that matches. */
    for (i = count; i-- > 0;) {
        uint32_t b = hash(x->name[i]) & (nb - 1);
        x->next[i] = x->bucket[b];
        x->bucket[b] = (uint16_t)(i + 1);
    }
    x->archive = a;
    x->names = names;
    x->count = count;
    x->sig = sig;
    x->mask = nb - 1;
    LOGI("derbh: indexed %u members of archive %p", (unsigned)count, (void *)a);
    return x;
}

/* FUN_4a3208ac(archive, name, mode) -> member handle, or NULL. */
static void *derbh_open_one(uint8_t *a, const char *name, const char *mode)
{
    char buf[256];
    char *base = buf, *dir = buf, *slash;
    vec_index *x;
    uint32_t i, n;

    if (!a[A_MOUNTED] || !name || !mode)
        return NULL;
    if (*name == '\\')
        name++;
    if (strcmp(mode, "r") && strcmp(mode, "rb"))
        return NULL;
    for (n = 0; name[n]; n++) {
        if (n == sizeof(buf) - 1)
            return NULL;   /* the original's 256-byte buffer would overflow */
        buf[n] = name[n] == '/' ? '\\' : name[n];
    }
    buf[n] = 0;
    if ((slash = strrchr(buf, '\\'))) {
        *slash = 0;
        base = slash + 1;
    } else {
        dir = NULL;
    }
    if (*(int32_t *)(a + A_DIRFLAG) == 0 && dir && !*dir)
        dir = NULL;
    if (!(x = index_for(a)))
        return NULL;

    for (i = x->bucket[hash(base) & x->mask]; i; i = x->next[i - 1]) {
        uint32_t idx = i - 1, k;
        int16_t *list;
        uint32_t *h;
        if (!same(x->name[idx], base) || !((dir_match_fn)G(DERBH_DIR_MATCH))(a, idx, dir))
            continue;
        /* The member's list: skip the lists of the members before it. */
        list = *(int16_t **)(a + A_LISTS);
        for (k = 0; k < idx; k++)
            while (*list++ != -1) {}
        h = ((alloc_fn)G(DERBH_ALLOC))(0x24);
        if (!h)
            return NULL;
        h[8] = (uint32_t)(uintptr_t)a;
        h[2] = 0;
        h[0] = 0;
        h[3] = (uint32_t)(uintptr_t)(list + 1);
        h[1] = 0;
        *((uint8_t *)h + 0x1c) = 0;
        h[4] = 0;
        h[5] = 0;
        if (!*(uint32_t **)(a + A_HEAD))
            *(uint32_t **)(a + A_HEAD) = h;
        else
            (*(uint32_t **)(a + A_TAIL))[2] = (uint32_t)(uintptr_t)h;
        *(uint32_t **)(a + A_TAIL) = h;
        return h;
    }
    return NULL;
}

/* Turn the original's entry into "ldr pc, [pc, #-4]; .word derbh_open_one".
 * Its first two instructions are checked first, as patches.c does. */
void vec_derbh_install(const struct vec_s3e_module *mod)
{
    uint32_t *at = G(DERBH_OPEN_ONE);
    uint32_t code[2] = { 0xe51ff004u, (uint32_t)(uintptr_t)derbh_open_one };
    (void)mod;
    if (at[0] != 0xe92d41f0u || at[1] != 0xe1a04000u) {
        LOGW("derbh: %#x holds %#x %#x, not the expected entry; lookup left alone",
             (unsigned)DERBH_OPEN_ONE, (unsigned)at[0], (unsigned)at[1]);
        return;
    }
    vec_plat_write_text(at, code, sizeof(code));
    vec_plat_flush(at, sizeof(code));
    LOGI("derbh: member lookup hooked at %#x", (unsigned)DERBH_OPEN_ONE);
}
