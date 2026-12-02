/* s3eFile: stdio-backed, with Marmalade's drive prefixes and user
 * filesystems. Ported from Shadow Fight 2 without its game hooks (quest
 * edits, port UI images, HUD, whole-file MD5 cache).
 *
 *   rom://x   -> <data>/x        (read-only game data, the APK's assets/)
 *   ram://x   -> <data>/ram/x    (writable: saves)
 *   cache://x -> <data>/cache/x  (writable: Vector's downloads, new here)
 *   raw://x   -> x               (host path)
 *   x         -> ram first, then rom (Marmalade's default search order)
 *
 * s3eFileAddUserFileSys is how Derbh (the .dz archive layer the game links
 * statically) makes archive members openable: every s3eFileOpen offers the
 * name to each registered user filesystem before touching the disk.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <dirent.h>
#include <pthread.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* Error codes (s3eFileError): the subset the game can observe. */
enum {
    S3E_FILE_ERR_NONE = 0, S3E_FILE_ERR_PARAM = 1, S3E_FILE_ERR_TOO_MANY = 2,
    S3E_FILE_ERR_NOT_FOUND = 4, S3E_FILE_ERR_GENERIC = 8, S3E_FILE_ERR_EOF = 1004,
};
static int32_t s_err;

/* s3eFileUserFileSys, as SF2's game built it (SF2 docs/RE_NOTES.md):
 * 9 callbacks the runtime requires to be non-NULL, then 2 optional words. */
typedef struct vec_userfs {
    void    *(*open)(const char *name, const char *mode);
    uint32_t (*read)(void *buf, uint32_t size, uint32_t count, void *fh);
    int32_t  (*eof)(void *fh);
    int32_t  (*seek)(void *fh, int32_t off, int32_t origin);
    int32_t  (*tell)(void *fh);
    int32_t  (*close)(void *fh);
    void     *fn6, *fn7, *fn8;
    void     *opt9, *opt10;
} vec_userfs;

#define MAX_USERFS 4
static vec_userfs s_userfs[MAX_USERFS];
static int s_nuserfs;

/* Derbh keeps one decoder state per archive (the file being decoded and
 * its buffer); in SF2 two threads reading the same archive clobbered each
 * other's reads. Every user filesystem call holds this lock (recursive: a
 * size query is several calls). */
static pthread_mutex_t s_ufs_lock;
static pthread_once_t s_ufs_once = PTHREAD_ONCE_INIT;

static void ufs_lock_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_ufs_lock, &a);
    pthread_mutexattr_destroy(&a);
}

static void ufs_lock(void)
{
    pthread_once(&s_ufs_once, ufs_lock_init);
    pthread_mutex_lock(&s_ufs_lock);
}

static void ufs_unlock(void)
{
    pthread_mutex_unlock(&s_ufs_lock);
}

/* Read-only disk files (kind 4) get our own buffer instead of stdio's.
 * Derbh seeks before nearly every read of its archives and the XML parser
 * reads a byte at a time: through stdio each seek threw the buffer away
 * (so a few bytes cost a whole refill from the memory card) and each tiny
 * read paid newlib's full call path. Here a seek only moves pos, and a
 * read inside the buffered window is a memcpy. */
#define RBUF_SIZE (16 * 1024)

/* Derbh reads its archives in 64 KB windows from each chunk's start and
 * uses only the chunk: in SF2 that read a 14 MB archive two and a half
 * times over at boot.
 * A read-only .dz of at most ARCHIVE_WHOLE_MAX bytes is read whole into
 * memory at its first open and kept for the rest of the session (s_held),
 * shared by every later open. Holding only after 1 MB had come off the
 * disk through one open (SF2's rule) never held the small archives the
 * shop reopens per item: it read 18 MB of 64 KB windows from them.
 * Vector reopens fonts.dz (13 MB) for new screens: dropping the copy on
 * close, as SF2 did, read it whole again each time, a 16 s freeze on the
 * Vita when the Tricks shop opened. The three held at boot (fonts,
 * animations, GUI_1024_768) take ~25 MB.
 * Fonts up to FONT_WHOLE_MAX are held the same way: FreeType reads them
 * through stdio, opening the file for every face and seeking to each glyph,
 * and each seek outside the 16 KB window went back to the disk (984 reads
 * of Play-Bold.ttf per Tricks shop visit). The CJK fonts (14, 3.5 and 2 MB,
 * used only in those languages) stay on the disk. */
#define ARCHIVE_WHOLE_MAX   (16 * 1024 * 1024)
#define ARCHIVE_WHOLE_AFTER (1024 * 1024)
#define FONT_WHOLE_MAX      (4 * 1024 * 1024)
#define MAX_HELD 24

/* Big reads are logged on close: which files a slow screen loads. */
#define BIG_READ (512 * 1024)

static struct { char *path; uint8_t *data; int64_t size; } s_held[MAX_HELD];
static int s_nheld;
static pthread_mutex_t s_held_lock = PTHREAD_MUTEX_INITIALIZER;

static uint8_t *held_find(const char *path, int64_t size)
{
    uint8_t *data = NULL;
    int i;
    pthread_mutex_lock(&s_held_lock);
    for (i = 0; i < s_nheld && !data; i++)
        if (s_held[i].size == size && !strcmp(s_held[i].path, path))
            data = s_held[i].data;
    pthread_mutex_unlock(&s_held_lock);
    return data;
}

/* Keep data for the session; returns the copy to use (another thread may
 * have held the same archive first), or NULL when the table is full. */
static uint8_t *held_add(const char *path, uint8_t *data, int64_t size)
{
    uint8_t *kept = NULL;
    int i;
    pthread_mutex_lock(&s_held_lock);
    for (i = 0; i < s_nheld && !kept; i++)
        if (s_held[i].size == size && !strcmp(s_held[i].path, path))
            kept = s_held[i].data;
    if (!kept && s_nheld < MAX_HELD && (s_held[s_nheld].path = strdup(path))) {
        s_held[s_nheld].data = data;
        s_held[s_nheld].size = size;
        s_nheld++;
        kept = data;
    }
    pthread_mutex_unlock(&s_held_lock);
    return kept;
}

typedef struct vec_file {
    int kind;                 /* 1 = stdio (writable), 2 = user fs, 3 = memory, 4 = buffered read,
                                 5 = deferred write */
    int mem_owned;            /* kind 3: mem is ours to free */
    FILE *fp;
    uint8_t *rb;              /* kind 4: buffer holding file bytes [rb_off, rb_off + rb_len) */
    int64_t rb_off, pos, size, fpos;
    uint32_t rb_len;
    const vec_userfs *ufs;
    void *uh;
    const uint8_t *mem;
    uint32_t mem_size, mem_pos;
    int eof;
    int writing;
    char *wpath;              /* kind 5: the file's disk path */
    uint8_t *wb;              /* kind 5: everything written, [0, wb_len) */
    uint32_t wb_len, wb_cap, wb_pos;
    int append;
    int64_t base;             /* kind 5, append: size on disk before, -1 until asked */
    char *archive;            /* kind 4: a small .dz or a font (its path), which may be held whole */
    char *name;               /* as the game opened it, for diagnostics */
    uint8_t *whole;           /* kind 4: the whole file, once held */
    uint64_t served;          /* bytes handed to the game, for the close log */
    int whole_shared;         /* kind 4: whole is s_held's, not ours to free */
    uint64_t disk_bytes;      /* kind 4: read from the disk so far */
} vec_file;

static void make_parents(const char *path);

/* --- stat cache ----------------------------------------------------------
 * A stat on the memory card takes ~0.7 ms on the Vita. Vector's font code
 * asks s3eFileGetFileInt whether Fonts/Play-Bold.ttf is a file and when it
 * was modified before drawing each label: 9036 calls, 6.5 s of the 7.9 s
 * the Store's Tricks list took to open (each call also stats ram/ first,
 * where a bare name is looked up before the data dir). So every stat the
 * shims make goes through cstat, which remembers results, misses included.
 * Anything that changes the filesystem (a queued or finished write job, a
 * write-mode open, a mkdir) forgets what it can have changed; a rename or a
 * directory removal drops the whole cache. A stat that ran across any such
 * change is not kept (the generation check). */
#define SC_SIZE 1024
typedef struct { char *path; int rc; struct stat st; } sc_entry;
static sc_entry s_sc[SC_SIZE];
static pthread_mutex_t s_sc_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t s_sc_gen;

static uint32_t sc_hash(const char *p)
{
    uint32_t h = 2166136261u;
    while (*p)
        h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}

/* Directory listings, for misses: most names the game checks are archive
 * members that are not on the disk at all (a level load checks ~630, each
 * a stat in ram/ and one in the data dir). The first lookup in a directory
 * reads its listing once; a name not in it is missing without a stat. The
 * memory card's filesystem ignores case, so the listing does too. */
#define DL_MAX 64
typedef struct { char *dir; char *names; uint32_t len; } dl_entry;   /* names: NUL-separated */
static dl_entry s_dl[DL_MAX];
static int s_ndl;

static void stat_cache_drop(void)
{
    int i;
    pthread_mutex_lock(&s_sc_lock);
    s_sc_gen++;
    for (i = 0; i < SC_SIZE; i++) {
        free(s_sc[i].path);
        s_sc[i].path = NULL;
    }
    for (i = 0; i < s_ndl; i++) {
        free(s_dl[i].dir);
        free(s_dl[i].names);
    }
    s_ndl = 0;
    pthread_mutex_unlock(&s_sc_lock);
}

/* What a write to path can change: path itself, ancestors that were
 * missing (a write makes its parent directories), and the listings above
 * it, which gain names. Directories known to exist stay known: a file
 * written below one cannot remove it. A listing only ever proves a name
 * absent, so names are added to the ones held instead of dropping them,
 * and one left over after a delete is harmless (that name gets a real
 * stat). A level load writes ~15 files; dropping the whole cache on each
 * made the next stats queue behind the writer thread (15 stats, 550 ms).
 * Case is ignored, as the filesystem does. */
static int is_self_or_ancestor(const char *a, const char *path)
{
    size_t n = strlen(a);
    return !strncasecmp(a, path, n) && (path[n] == 0 || path[n] == '/');
}

static void listing_add_locked(const char *dir, size_t dir_len, const char *name, size_t name_len)
{
    int i;
    for (i = 0; i < s_ndl; i++) {
        dl_entry *e = &s_dl[i];
        uint32_t at = 0;
        char *more;
        if (strlen(e->dir) != dir_len || strncasecmp(e->dir, dir, dir_len))
            continue;
        while (at < e->len) {
            if (strlen(e->names + at) == name_len && !strncasecmp(e->names + at, name, name_len))
                return;
            at += (uint32_t)strlen(e->names + at) + 1;
        }
        if (!(more = realloc(e->names, e->len + name_len + 1))) {   /* cannot add: forget it */
            free(e->dir);
            free(e->names);
            s_dl[i] = s_dl[--s_ndl];
            return;
        }
        e->names = more;
        memcpy(e->names + e->len, name, name_len);
        e->names[e->len + name_len] = 0;
        e->len += (uint32_t)name_len + 1;
        return;
    }
}

static void stat_cache_forget(const char *path)
{
    const char *p;
    int i;
    pthread_mutex_lock(&s_sc_lock);
    s_sc_gen++;
    for (i = 0; i < SC_SIZE; i++)
        if (s_sc[i].path && is_self_or_ancestor(s_sc[i].path, path) &&
            (s_sc[i].rc != 0 || !strcasecmp(s_sc[i].path, path))) {
            free(s_sc[i].path);
            s_sc[i].path = NULL;
        }
    /* every component of path, in its parent's listing */
    for (p = strchr(path, '/'); p; p = strchr(p + 1, '/')) {
        const char *name = p + 1, *end = strchr(name, '/');
        size_t n = end ? (size_t)(end - name) : strlen(name);
        if (n)
            listing_add_locked(path, (size_t)(p - path), name, n);
    }
    pthread_mutex_unlock(&s_sc_lock);
}

static int cstat(const char *path, struct stat *st);

/* 1 if dir's listing says name is not there; 0 if it is, or no listing. */
static int listing_lacks(const char *dir, const char *name, uint32_t gen)
{
    dl_entry *e = NULL;
    int i, lacks = 0;
    pthread_mutex_lock(&s_sc_lock);
    for (i = 0; i < s_ndl; i++)
        if (!strcmp(s_dl[i].dir, dir)) {
            e = &s_dl[i];
            break;
        }
    if (!e) {
        DIR *d;
        struct dirent *de;
        char *names = NULL;
        uint32_t len = 0, cap = 0;
        pthread_mutex_unlock(&s_sc_lock);
        if (!(d = opendir(dir)))
            return 0;
        while ((de = readdir(d))) {
            uint32_t n = (uint32_t)strlen(de->d_name) + 1;
            if (len + n > cap) {
                char *more = realloc(names, cap = (len + n) * 2 + 256);
                if (!more) {
                    free(names);
                    closedir(d);
                    return 0;
                }
                names = more;
            }
            memcpy(names + len, de->d_name, n);
            len += n;
        }
        closedir(d);
        pthread_mutex_lock(&s_sc_lock);
        if (gen != s_sc_gen || s_ndl == DL_MAX) {   /* changed meanwhile, or full */
            pthread_mutex_unlock(&s_sc_lock);
            free(names);
            return 0;
        }
        e = &s_dl[s_ndl];
        if (!(e->dir = strdup(dir))) {
            pthread_mutex_unlock(&s_sc_lock);
            free(names);
            return 0;
        }
        e->names = names;
        e->len = len;
        s_ndl++;
    }
    {
        uint32_t at = 0;
        lacks = 1;
        while (at < e->len) {
            if (!strcasecmp(e->names + at, name)) {
                lacks = 0;
                break;
            }
            at += (uint32_t)strlen(e->names + at) + 1;
        }
    }
    pthread_mutex_unlock(&s_sc_lock);
    return lacks;
}

/* Whether path can be ruled out without a stat: its directory is missing
 * (asked through cstat, so that is cached too) or its listing lacks it. */
static int known_missing(const char *path, uint32_t gen)
{
    char dir[512];
    const char *slash = strrchr(path, '/'), *base;
    struct stat dst;
    size_t n;
    if (!slash || slash == path)
        return 0;
    base = slash + 1;
    if (!*base || !strcmp(base, ".") || !strcmp(base, ".."))
        return 0;
    n = (size_t)(slash - path);
    if (n >= sizeof(dir) || !memchr(path, '/', n))   /* "ux0:data": stat it */
        return 0;
    memcpy(dir, path, n);
    dir[n] = 0;
    if (cstat(dir, &dst) != 0)
        return 1;
    if (!S_ISDIR(dst.st_mode))
        return 1;
    return listing_lacks(dir, base, gen);
}

static int cstat(const char *path, struct stat *st)
{
    uint32_t i = sc_hash(path) % SC_SIZE, gen;
    int rc;
    pthread_mutex_lock(&s_sc_lock);
    if (s_sc[i].path && !strcmp(s_sc[i].path, path)) {
        rc = s_sc[i].rc;
        *st = s_sc[i].st;
        pthread_mutex_unlock(&s_sc_lock);
        return rc;
    }
    gen = s_sc_gen;
    pthread_mutex_unlock(&s_sc_lock);
    if (known_missing(path, gen)) {
        memset(st, 0, sizeof(*st));
        rc = -1;
    } else
        rc = stat(path, st) == 0 ? 0 : -1;
    pthread_mutex_lock(&s_sc_lock);
    if (gen == s_sc_gen) {
        char *copy = strdup(path);
        if (copy) {
            free(s_sc[i].path);
            s_sc[i].path = copy;
            s_sc[i].rc = rc;
            s_sc[i].st = *st;
        }
    }
    pthread_mutex_unlock(&s_sc_lock);
    return rc;
}

/* --- write-behind ------------------------------------------------------ */

/* SF2 saved its profile on nearly every click, and on the memory card
 * creating or truncating a file and closing it again took ~200 ms, all
 * inside one frame. A file opened only
 * to write ("w" or "a", no '+') is now kept in memory (kind 5) and handed
 * on close to a writer thread, which runs the queued jobs in order. Before
 * anything looks at a path that still has a job queued (an open for
 * reading, a stat, a listing, a rename) it waits for that job, so the game
 * never sees the disk behind its own writes. */

enum { JOB_WRITE, JOB_APPEND, JOB_DELETE, JOB_MKDIR, JOB_RMDIR };

/* rm -r */
static void remove_tree(const char *path)
{
    char sub[512];
    DIR *d = opendir(path);
    struct dirent *e;
    struct stat st;
    if (d) {
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
            if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode))
                remove_tree(sub);
            else
                remove(sub);
        }
        closedir(d);
    }
    rmdir(path);
}

typedef struct vec_job {
    struct vec_job *next;
    int type;
    char *path;
    uint8_t *data;
    uint32_t len;
} vec_job;

static pthread_mutex_t s_wq_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wq_cond = PTHREAD_COND_INITIALIZER;   /* a job queued or finished */
static vec_job *s_wq_head, *s_wq_tail, *s_wq_busy;
static int s_wq_started;

static void run_job(const vec_job *j)
{
    FILE *fp;
    switch (j->type) {
    case JOB_WRITE:
    case JOB_APPEND:
        make_parents(j->path);
        if (!(fp = fopen(j->path, j->type == JOB_APPEND ? "ab" : "wb"))) {
            LOGW("file: cannot write %s", j->path);
            break;
        }
        if (j->len && fwrite(j->data, 1, j->len, fp) != j->len)
            LOGW("file: short write to %s", j->path);
        fclose(fp);
        break;
    case JOB_DELETE:
        remove(j->path);
        break;
    case JOB_MKDIR:
        make_parents(j->path);
        mkdir(j->path, 0777);
        break;
    case JOB_RMDIR:
        remove_tree(j->path);
        break;
    }
    if (j->type == JOB_RMDIR)
        stat_cache_drop();   /* everything below it went too */
    else
        stat_cache_forget(j->path);
}

static void free_job(vec_job *j)
{
    free(j->path);
    free(j->data);
    free(j);
}

static void *writer_thread(void *arg)
{
    vec_plat_worker_thread();
    pthread_mutex_lock(&s_wq_lock);
    for (;;) {
        vec_job *j;
        while (!s_wq_head)
            pthread_cond_wait(&s_wq_cond, &s_wq_lock);
        j = s_wq_head;
        if (!(s_wq_head = j->next))
            s_wq_tail = NULL;
        s_wq_busy = j;
        pthread_mutex_unlock(&s_wq_lock);
        LOGV("file: writing %s (%u bytes)", j->path, (unsigned)j->len);
        run_job(j);
        pthread_mutex_lock(&s_wq_lock);
        s_wq_busy = NULL;
        free_job(j);
        pthread_cond_broadcast(&s_wq_cond);
    }
    return NULL;
}

/* Takes ownership of data. Without a writer thread the job runs here. */
static void wq_push(int type, const char *path, uint8_t *data, uint32_t len)
{
    vec_job *j = calloc(1, sizeof(*j));
    if (type == JOB_RMDIR)
        stat_cache_drop();
    else
        stat_cache_forget(path);
    if (!j || !(j->path = strdup(path))) {
        vec_job tmp = { NULL, type, (char *)path, data, len };
        run_job(&tmp);
        free(data);
        free(j);
        return;
    }
    j->type = type;
    j->data = data;
    j->len = len;
    pthread_mutex_lock(&s_wq_lock);
    if (!s_wq_started) {
        pthread_attr_t a;
        pthread_t t;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 64 * 1024);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        s_wq_started = pthread_create(&t, &a, writer_thread, NULL) == 0 ? 1 : -1;
        pthread_attr_destroy(&a);
        if (s_wq_started < 0)
            LOGW("file: no writer thread, writing synchronously");
    }
    if (s_wq_started < 0) {
        pthread_mutex_unlock(&s_wq_lock);
        run_job(j);
        free_job(j);
        return;
    }
    if (s_wq_tail)
        s_wq_tail->next = j;
    else
        s_wq_head = j;
    s_wq_tail = j;
    pthread_cond_broadcast(&s_wq_cond);
    pthread_mutex_unlock(&s_wq_lock);
}

/* Append data (ownership taken) to a disk path on the writer thread, for
 * the port's own caches (compress.c). Bypasses the s3e drives. */
void vec_file_queue_append(const char *path, uint8_t *data, uint32_t len)
{
    wq_push(JOB_APPEND, path, data, len);
}

/* path itself, or a file under the directory path. */
static int path_covers(const char *query, const char *job)
{
    size_t n = strlen(query);
    return !strncmp(job, query, n) && (job[n] == 0 || job[n] == '/');
}

static int wq_pending_locked(const char *path)
{
    const vec_job *j;
    if (s_wq_busy && (!path || path_covers(path, s_wq_busy->path)))
        return 1;
    for (j = s_wq_head; j; j = j->next)
        if (!path || path_covers(path, j->path))
            return 1;
    return 0;
}

static int wq_pending(const char *path)
{
    int r;
    if (s_wq_started <= 0)
        return 0;
    pthread_mutex_lock(&s_wq_lock);
    r = wq_pending_locked(path);
    pthread_mutex_unlock(&s_wq_lock);
    return r;
}

/* Wait until no queued job touches path (NULL: until the queue is empty). */
static void wq_wait(const char *path)
{
    uint64_t t0 = 0, us;
    if (s_wq_started <= 0)
        return;
    pthread_mutex_lock(&s_wq_lock);
    while (wq_pending_locked(path)) {
        if (!t0)
            t0 = vec_plat_time_us();
        pthread_cond_wait(&s_wq_cond, &s_wq_lock);
    }
    pthread_mutex_unlock(&s_wq_lock);
    if (!t0)
        return;
    us = vec_plat_time_us() - t0;
    if (us >= 10000)
        LOGI("file: waited %u ms for the pending write of %s", (unsigned)(us / 1000), path ? path : "all");
}

/* Everything written so far is on the disk once this returns. */
void vec_file_sync(void)
{
    wq_wait(NULL);
}

/* --- paths ------------------------------------------------------------- */

static void join(char *out, size_t n, const char *a, const char *b)
{
    while (*b == '/')
        b++;
    snprintf(out, n, "%s/%s", a, b);
}

static int is_writable_mode(const char *mode)
{
    return mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'));
}

/* Resolve a game path. For reads, unprefixed names try ram then rom.
 * Derbh spells paths Windows-style ("rom:\\assets\files.dz"), so a drive
 * is "rom:" followed by any run of '/' or '\', and every '\' is a '/'. */
static void resolve(const char *name, char *out, size_t n, int for_write)
{
    char ram[300], norm[400], *p;
    const char *rest = NULL;
    int drive = 0;   /* 0 none, 1 rom, 2 ram, 3 raw, 4 cache */
    struct stat st;

    snprintf(norm, sizeof(norm), "%s", name);
    for (p = norm; *p; p++)
        if (*p == '\\')
            *p = '/';
    if (!strncmp(norm, "rom:", 4)) drive = 1;
    else if (!strncmp(norm, "ram:", 4)) drive = 2;
    else if (!strncmp(norm, "raw:", 4)) drive = 3;
    else if (!strncmp(norm, "cache:", 6)) drive = 4;
    if (drive) {
        rest = norm + (drive == 4 ? 6 : 4);
        while (*rest == '/' && drive != 3)
            rest++;
        if (drive == 3 && !strncmp(rest, "//", 2))
            rest += 2;
    }

    snprintf(ram, sizeof(ram), "%s/ram", vec_data_dir);
    if (drive == 1)
        join(out, n, vec_data_dir, rest);
    else if (drive == 2)
        join(out, n, ram, rest);
    else if (drive == 3)
        snprintf(out, n, "%s", rest);
    else if (drive == 4) {
        char cache[300];
        snprintf(cache, sizeof(cache), "%s/cache", vec_data_dir);
        join(out, n, cache, rest);
    }
    else {
        join(out, n, ram, norm);
        if (!for_write) {
            wq_wait(out);
            if (cstat(out, &st) != 0)
                join(out, n, vec_data_dir, norm);
        }
    }
    if (!for_write)
        wq_wait(out);
}

static int is_archive(const char *path)
{
    size_t n = strlen(path);
    return n > 3 && path[n - 3] == '.' && (path[n - 2] | 0x20) == 'd' &&
           (path[n - 1] | 0x20) == 'z';
}

static int is_font(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (!strcasecmp(dot, ".ttf") || !strcasecmp(dot, ".otf"));
}

/* mkdir -p for the parent of a ram:// file about to be written. */
static void make_parents(const char *path)
{
    char tmp[512], *p;
    stat_cache_forget(path);
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

/* --- open/close -------------------------------------------------------- */

static vec_file *open_file(const char *name, const char *mode);

static void *load(vec_file *f, uint32_t *size);
static vec_file *vec_s3eFileOpenFromMemory(void *buf, uint32_t size);

#ifdef VEC_HARNESS
static int32_t vec_s3eFileGetSize(vec_file *f);
static uint32_t vec_s3eFileRead(void *buf, uint32_t size, uint32_t count, vec_file *f);
static int32_t vec_s3eFileSeek(vec_file *f, int32_t off, int32_t origin);

/* VEC_DUMP=<basename>: copy that file to $VEC_OUT the first time the game
 * reads it (archive members included), to look at the game's own data. */
static void dump_if_asked(vec_file *f, const char *name)
{
    const char *want = getenv("VEC_DUMP"), *base = strrchr(name, '/');
    char path[512];
    FILE *out;
    uint8_t *buf;
    int32_t n;
    base = base ? base + 1 : name;
    if (!want || strcmp(want, base))
        return;
    n = vec_s3eFileGetSize(f);
    snprintf(path, sizeof(path), "%s/%s", getenv("VEC_OUT") ? getenv("VEC_OUT") : ".", base);
    if (n <= 0 || !(buf = malloc((size_t)n)) || !(out = fopen(path, "wb")))
        return;
    vec_s3eFileRead(buf, 1, (uint32_t)n, f);
    fwrite(buf, 1, (size_t)n, out);
    fclose(out);
    free(buf);
    vec_s3eFileSeek(f, 0, 0);
    LOGI("dumped %s (%d bytes) to %s", name, (int)n, path);
}
#endif

static void hold_whole(vec_file *f);

static vec_file *vec_s3eFileOpen(const char *name, const char *mode)
{
    vec_file *f = NULL;
    uint32_t own_size;
    const uint8_t *own = mode && !is_writable_mode(mode) ? vec_asset_own(name, &own_size) : NULL;
    /* The port's own files (assets.c), from memory. */
    if (own && (f = vec_s3eFileOpenFromMemory((void *)own, own_size)))
        f->name = strdup(name);
    if (f)
        return f;
    /* Game images the port changes (assets.c): read the original whole,
     * hand it over, and serve what comes back from memory. */
    if (name && mode && !is_writable_mode(mode) && vec_asset_wants(name)) {
        uint32_t size = 0, out_size = 0;
        uint8_t *orig = load(open_file(name, mode), &size), *data;
        if (orig && (data = vec_asset_patch(name, orig, size, &out_size)) && (f = calloc(1, sizeof(*f)))) {
            free(orig);
            f->kind = 3;
            f->mem = data;
            f->mem_size = out_size;
            f->mem_owned = 1;
        } else if (orig) {
            f = vec_s3eFileOpenFromMemory(orig, size);   /* unchanged */
            if (f)
                f->mem_owned = 1;
        }
    }
    if (!f) {
        uint64_t t0 = vec_plat_time_us(), dt;
        static int slow_logged;
        f = open_file(name, mode);
        dt = vec_plat_time_us() - t0;
        vec_prof_add(VEC_PROF_FOPEN, dt, 0);
        if (dt > 4000 && slow_logged < 60) {
            slow_logged++;
            LOGI("file: open %s took %u ms (%s)", name, (unsigned)(dt / 1000),
                 !f ? "not found" : f->kind == 2 ? "archive member" : "disk");
        }
    }
    if (f)
        f->name = strdup(name);
#ifdef VEC_HARNESS
    if (f && name)
        dump_if_asked(f, name);
#endif
    return f;
}

static vec_file *open_file(const char *name, const char *mode)
{
    char path[512];
    vec_file *f;
    int i;

    if (!name || !mode) {
        s_err = S3E_FILE_ERR_PARAM;
        return NULL;
    }
    /* User filesystems first, read-only opens only (Derbh is read-only).
     * They get the mode as "rb": SF2's Derbh accepted exactly "r" or "rb",
     * and cocos2d's plist parser opens with "rt", which then missed every
     * file in an archive. Marmalade hands user filesystems a plain mode too. */
    if (!is_writable_mode(mode)) {
        for (i = s_nuserfs - 1; i >= 0; i--) {
            void *h;
            ufs_lock();
            h = s_userfs[i].open(name, "rb");
            ufs_unlock();
            if (h) {
                f = calloc(1, sizeof(*f));
                f->kind = 2;
                f->ufs = &s_userfs[i];
                f->uh = h;
                LOGV("s3eFileOpen(%s) -> userfs %d", name, i);
                return f;
            }
        }
    }

    resolve(name, path, sizeof(path), is_writable_mode(mode));
    if (is_writable_mode(mode) && !strchr(mode, '+') && !strchr(mode, 'r')) {
        f = calloc(1, sizeof(*f));
        if (f && (f->wpath = strdup(path))) {
            f->kind = 5;
            f->append = strchr(mode, 'a') != NULL;
            f->base = -1;
            LOGV("s3eFileOpen(%s, %s) -> %s (deferred)", name, mode, path);
            return f;
        }
        free(f);
    }
    if (is_writable_mode(mode)) {
        wq_wait(path);   /* read-write: the disk copy must be current */
        make_parents(path);
    }
    {
        char m[8];
        FILE *fp;
        struct stat st;
        /* A directory is not a file. glibc's fopen opens one for reading
         * (and ftell then says -1), the Vita's does not: refuse it on both,
         * so the harness sees what the Vita sees. */
        if (cstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            s_err = S3E_FILE_ERR_NOT_FOUND;
            LOGI("s3eFileOpen(%s, %s): %s is a directory", name, mode, path);
            return NULL;
        }
        snprintf(m, sizeof(m), "%s%s", mode, strchr(mode, 'b') ? "" : "b");
        fp = fopen(path, m);
        if (is_writable_mode(mode))
            stat_cache_forget(path);   /* "w", "a" and "+" can create the file */
        if (!fp) {
            s_err = S3E_FILE_ERR_NOT_FOUND;
            LOGV("s3eFileOpen(%s, %s) -> not found (%s)", name, mode, path);
            return NULL;
        }
        f = calloc(1, sizeof(*f));
        f->fp = fp;
        if (is_writable_mode(mode)) {
            /* newlib's default buffer is tiny and the game writes its saves
             * a few bytes at a time: one I/O call per piece otherwise. */
            setvbuf(fp, NULL, _IOFBF, 64 * 1024);
            f->kind = 1;
            f->writing = 1;
        } else {
            setvbuf(fp, NULL, _IONBF, 0);
            f->kind = 4;
            f->rb = malloc(RBUF_SIZE);
            fseek(fp, 0, SEEK_END);
            f->size = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (!is_archive(path) && f->size >= 1024 * 1024)
                LOGI("file: open %s (%lld KB)", name, (long long)(f->size / 1024));
            if (is_archive(path)) {
                static char seen[16][64];
                int i;
                for (i = 0; i < 16 && seen[i][0] && strcmp(seen[i], name); i++) {}
                if (i < 16 && !seen[i][0]) {
                    snprintf(seen[i], sizeof(seen[i]), "%s", name);
                    LOGI("file: archive %s first opened (%lld KB)", name, (long long)(f->size / 1024));
                }
            }
            if (f->size > 0 && ((f->size <= ARCHIVE_WHOLE_MAX && is_archive(path)) ||
                                (f->size <= FONT_WHOLE_MAX && is_font(path)))) {
                f->archive = strdup(path);
                if ((f->whole = held_find(path, f->size)))
                    f->whole_shared = 1;
                else
                    hold_whole(f);   /* every archive, at its first open */
            }
        }
    }
    LOGV("s3eFileOpen(%s, %s) -> %s", name, mode, path);
    return f;
}

static vec_file *vec_s3eFileOpenFromMemory(void *buf, uint32_t size)
{
    vec_file *f;
    if (!buf) {
        s_err = S3E_FILE_ERR_PARAM;
        return NULL;
    }
    f = calloc(1, sizeof(*f));
    f->kind = 3;
    f->mem = buf;
    f->mem_size = size;
    return f;
}

static int32_t vec_s3eFileClose(vec_file *f)
{
    if (f && f->served >= BIG_READ)
        LOGI("file: %s: %u KB read", f->name ? f->name : "?", (unsigned)(f->served / 1024));
    if (!f) {
        s_err = S3E_FILE_ERR_PARAM;
        return S3E_RESULT_ERROR;
    }
    if (f->kind == 5) {
        wq_push(f->append ? JOB_APPEND : JOB_WRITE, f->wpath, f->wb, f->wb_len);
        free(f->wpath);
    } else if (f->kind == 1 && f->writing) {
        fclose(f->fp);
    } else if (f->kind == 1 || f->kind == 4) {
        fclose(f->fp);
        free(f->rb);
        if (!f->whole_shared)
            free(f->whole);
        free(f->archive);
    } else if (f->kind == 2) {
        ufs_lock();
        f->ufs->close(f->uh);
        ufs_unlock();
    } else if (f->kind == 3 && f->mem_owned) {
        free((void *)f->mem);
    }
    free(f->name);
    free(f);
    return S3E_RESULT_SUCCESS;
}

/* --- io ---------------------------------------------------------------- */

/* Read the whole of a small archive into memory. On any failure the file
 * stays on the disk, read as before. */
static void hold_whole(vec_file *f)
{
    uint8_t *buf = malloc((size_t)f->size), *kept;
    int64_t at = 0;
    uint64_t t0 = vec_plat_time_us();

    if (buf && fseek(f->fp, 0, SEEK_SET) == 0) {
        while (at < f->size) {
            size_t want = f->size - at > 1024 * 1024 ? 1024 * 1024 : (size_t)(f->size - at);
            size_t got = fread(buf + at, 1, want, f->fp);
            if (!got)
                break;
            at += (int64_t)got;
        }
    }
    f->fpos = -1;   /* the stream moved: the next disk read seeks */
    vec_prof_add(VEC_PROF_FREAD, vec_plat_time_us() - t0, (uint32_t)at);
    if (!buf || at != f->size) {
        LOGW("file: could not hold %s in memory (%lld of %lld bytes)", f->archive, (long long)at,
             (long long)f->size);
        free(buf);
        free(f->archive);
        f->archive = NULL;
        return;
    }
    kept = held_add(f->archive, buf, f->size);
    if (kept && kept != buf)
        free(buf);   /* another open held it first */
    f->whole = kept ? kept : buf;
    f->whole_shared = kept != NULL;
    LOGI("file: %s held in memory for the session (%lld KB, after %llu KB read in windows, %u ms)",
         f->archive, (long long)(f->size / 1024), (unsigned long long)(f->disk_bytes / 1024),
         (unsigned)((vec_plat_time_us() - t0) / 1000));
}

/* --- what a frame reads from the disk -------------------------------------
 * Per file name, for prof.c's slow-frame lines: which files a slow screen
 * actually reads, and how long that takes. */
#define FRAME_READS 32
static struct { char name[64]; uint32_t reads, bytes, us; } s_fr[FRAME_READS];
static int s_nfr, s_fr_dropped;
static pthread_mutex_t s_fr_lock = PTHREAD_MUTEX_INITIALIZER;

static void frame_read(const char *name, uint32_t bytes, uint32_t us)
{
    const char *base = name ? strrchr(name, '/') : NULL;
    int i;
    base = base ? base + 1 : name ? name : "?";
    pthread_mutex_lock(&s_fr_lock);
    for (i = 0; i < s_nfr && strcmp(s_fr[i].name, base); i++) {}
    if (i == s_nfr) {
        if (s_nfr == FRAME_READS) {
            s_fr_dropped++;
            pthread_mutex_unlock(&s_fr_lock);
            return;
        }
        snprintf(s_fr[s_nfr++].name, sizeof(s_fr[0].name), "%s", base);
        s_fr[i].reads = s_fr[i].bytes = s_fr[i].us = 0;
    }
    s_fr[i].reads++;
    s_fr[i].bytes += bytes;
    s_fr[i].us += us;
    pthread_mutex_unlock(&s_fr_lock);
}

/* Called once per frame; logs the top readers when the frame was slow. */
void vec_file_frame_report(int slow)
{
    pthread_mutex_lock(&s_fr_lock);
    if (slow && s_nfr) {
        char line[512];
        int n = snprintf(line, sizeof(line), "  reads: %d files%s", s_nfr + s_fr_dropped,
                         s_fr_dropped ? " (some not listed)" : ""), k, i;
        for (k = 0; k < 6 && n < (int)sizeof(line); k++) {
            int best = -1;
            for (i = 0; i < s_nfr; i++)
                if (s_fr[i].reads && (best < 0 || s_fr[i].us > s_fr[best].us))
                    best = i;
            if (best < 0)
                break;
            n += snprintf(line + n, sizeof(line) - (size_t)n, " | %s %ux %u KB %u ms", s_fr[best].name,
                          (unsigned)s_fr[best].reads, (unsigned)(s_fr[best].bytes / 1024),
                          (unsigned)(s_fr[best].us / 1000));
            s_fr[best].reads = 0;   /* listed */
        }
        LOGI("%s", line);
    }
    s_nfr = 0;
    s_fr_dropped = 0;
    pthread_mutex_unlock(&s_fr_lock);
}

/* Read len bytes at f->pos through the buffer; returns bytes read. */
static uint32_t buffered_read(vec_file *f, uint8_t *dst, uint32_t len)
{
    uint32_t done = 0;
    if (f->archive && !f->whole && f->disk_bytes >= ARCHIVE_WHOLE_AFTER)
        hold_whole(f);
    while (done < len && f->pos < f->size) {
        if (f->whole) {
            uint32_t n = len - done;
            if ((int64_t)n > f->size - f->pos)
                n = (uint32_t)(f->size - f->pos);
            memcpy(dst + done, f->whole + f->pos, n);
            done += n;
            f->pos += n;
            continue;
        }
        if (f->pos >= f->rb_off && f->pos < f->rb_off + f->rb_len) {
            uint32_t at = (uint32_t)(f->pos - f->rb_off), n = f->rb_len - at;
            if (n > len - done)
                n = len - done;
            memcpy(dst + done, f->rb + at, n);
            done += n;
            f->pos += n;
            continue;
        }
        {
            /* Large reads go straight to the destination. */
            int direct = len - done >= RBUF_SIZE || !f->rb;
            uint8_t *into = direct ? dst + done : f->rb;
            uint32_t want = direct ? len - done : RBUF_SIZE;
            size_t got;
            if (f->fpos != f->pos && fseek(f->fp, (long)f->pos, SEEK_SET) != 0)
                break;
            {
                uint64_t t0 = vec_plat_time_us(), us;
                got = fread(into, 1, want, f->fp);
                us = vec_plat_time_us() - t0;
                vec_prof_add(VEC_PROF_FREAD, us, (uint32_t)got);
                frame_read(f->name, (uint32_t)got, (uint32_t)us);
            }
            f->fpos = f->pos + (int64_t)got;
            f->disk_bytes += got;
            if (!got)
                break;
            if (direct) {
                done += (uint32_t)got;
                f->pos += (int64_t)got;
            } else {
                f->rb_off = f->pos;
                f->rb_len = (uint32_t)got;
            }
        }
    }
    return done;
}

static uint32_t read_(void *buf, uint32_t size, uint32_t count, vec_file *f);

static uint32_t vec_s3eFileRead(void *buf, uint32_t size, uint32_t count, vec_file *f)
{
    uint32_t n = read_(buf, size, count, f);
    if (f)
        f->served += (uint64_t)n * size;
    return n;
}

static uint32_t read_(void *buf, uint32_t size, uint32_t count, vec_file *f)
{
    uint32_t n;
    if (!f || !buf || !size)
        return 0;
    switch (f->kind) {
    case 1:
        n = (uint32_t)fread(buf, size, count, f->fp);
        f->eof = n < count;
        return n;
    case 4: {
        int64_t start = f->pos;
        uint32_t got = buffered_read(f, buf, size * count);
        /* fread semantics: whole items only, a partial one is not consumed. */
        n = got / size;
        f->pos = start + (int64_t)n * size;
        f->eof = n < count;
        return n;
    }
    case 2:
        ufs_lock();
        n = f->ufs->read(buf, size, count, f->uh);
        ufs_unlock();
        return n;
    default: {
        uint32_t avail = (f->mem_size - f->mem_pos) / size;
        n = count < avail ? count : avail;
        memcpy(buf, f->mem + f->mem_pos, n * size);
        f->mem_pos += n * size;
        f->eof = n < count;
        return n;
    }
    }
}

static uint32_t deferred_write(vec_file *f, const void *buf, uint32_t size, uint32_t count)
{
    uint32_t len = size * count, at = f->append ? f->wb_len : f->wb_pos;
    if (!size || count > UINT32_MAX / size || at > UINT32_MAX - len)
        return 0;
    if (at + len > f->wb_cap) {
        uint32_t cap = f->wb_cap ? f->wb_cap : 16 * 1024;
        uint8_t *nb;
        while (cap < at + len)
            cap *= 2;
        if (!(nb = realloc(f->wb, cap)))
            return 0;
        f->wb = nb;
        f->wb_cap = cap;
    }
    if (at > f->wb_len)
        memset(f->wb + f->wb_len, 0, at - f->wb_len);   /* seeked past the end */
    memcpy(f->wb + at, buf, len);
    at += len;
    if (at > f->wb_len)
        f->wb_len = at;
    if (!f->append)
        f->wb_pos = at;
    return count;
}

/* Size of an append file's disk copy before this open, once all queued
 * writes to it have landed. */
static int64_t append_base(vec_file *f)
{
    struct stat st;
    if (f->base < 0) {
        wq_wait(f->wpath);
        f->base = stat(f->wpath, &st) == 0 ? (int64_t)st.st_size : 0;
    }
    return f->base;
}

static uint32_t vec_s3eFileWrite(const void *buf, uint32_t size, uint32_t count, vec_file *f)
{
    if (f && f->kind == 5 && buf)
        return deferred_write(f, buf, size, count);
    if (!f || f->kind != 1)
        return 0;
    return (uint32_t)fwrite(buf, size, count, f->fp);
}

static int32_t vec_s3eFileSeek(vec_file *f, int32_t off, int32_t origin)
{
    int whence = origin == 1 ? SEEK_CUR : origin == 2 ? SEEK_END : SEEK_SET;
    if (!f)
        return S3E_RESULT_ERROR;
    f->eof = 0;
    switch (f->kind) {
    case 1:
        return fseek(f->fp, off, whence) == 0 ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
    case 5: {
        /* Appends always go to the end, as with stdio. */
        int64_t pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? (int64_t)f->wb_pos + off
                                                                    : (int64_t)f->wb_len + off;
        if (pos < 0 || pos > UINT32_MAX)
            return S3E_RESULT_ERROR;
        f->wb_pos = (uint32_t)pos;
        return S3E_RESULT_SUCCESS;
    }
    case 4: {
        int64_t pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? f->pos + off : f->size + off;
        if (pos < 0)
            return S3E_RESULT_ERROR;
        f->pos = pos;
        return S3E_RESULT_SUCCESS;
    }
    case 2: {
        int32_t r;
        ufs_lock();
        r = f->ufs->seek(f->uh, off, origin);
        ufs_unlock();
        return r;
    }
    default: {
        int64_t pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? (int64_t)f->mem_pos + off
                                                                    : (int64_t)f->mem_size + off;
        if (pos < 0 || pos > f->mem_size)
            return S3E_RESULT_ERROR;
        f->mem_pos = (uint32_t)pos;
        return S3E_RESULT_SUCCESS;
    }
    }
}

static int32_t vec_s3eFileTell(vec_file *f)
{
    if (!f)
        return -1;
    switch (f->kind) {
    case 1: return (int32_t)ftell(f->fp);
    case 4: return (int32_t)f->pos;
    case 5: return (int32_t)(f->append ? append_base(f) + f->wb_len : f->wb_pos);
    case 2: {
        int32_t r;
        ufs_lock();
        r = f->ufs->tell(f->uh);
        ufs_unlock();
        return r;
    }
    default: return (int32_t)f->mem_pos;
    }
}

static int32_t vec_s3eFileGetSize(vec_file *f)
{
    int32_t cur, size;
    if (!f)
        return -1;
    if (f->kind == 3)
        return (int32_t)f->mem_size;
    if (f->kind == 4)
        return (int32_t)f->size;
    if (f->kind == 5)
        return (int32_t)((f->append ? append_base(f) : 0) + f->wb_len);
    ufs_lock();   /* one atomic query, for the user filesystems' sake */
    cur = vec_s3eFileTell(f);
    vec_s3eFileSeek(f, 0, 2);
    size = vec_s3eFileTell(f);
    vec_s3eFileSeek(f, cur, 0);
    ufs_unlock();
    if (size < 0)
        LOGW("s3eFileGetSize(%s): kind %d, tell %d, size %d", f->name ? f->name : "?", f->kind,
             (int)cur, (int)size);
    return size;
}

static int32_t vec_s3eFileEOF(vec_file *f)
{
    if (!f)
        return 1;
    if (f->kind == 2) {
        int32_t r;
        ufs_lock();
        r = f->ufs->eof(f->uh);
        ufs_unlock();
        return r;
    }
    if (f->kind == 1)
        return f->eof || feof(f->fp);
    if (f->kind == 4)
        return f->eof || f->pos >= f->size;
    if (f->kind == 5)
        return f->wb_pos >= f->wb_len;
    return f->mem_pos >= f->mem_size;
}

static int32_t vec_s3eFileGetChar(vec_file *f)
{
    uint8_t c;
    return vec_s3eFileRead(&c, 1, 1, f) == 1 ? c : -1;
}

static char *vec_s3eFileReadString(char *buf, uint32_t max, vec_file *f)
{
    uint32_t i = 0;
    int c = -1;
    if (!buf || !max || !f)
        return NULL;
    while (i + 1 < max && (c = vec_s3eFileGetChar(f)) >= 0) {
        buf[i++] = (char)c;
        if (c == '\n')
            break;
    }
    buf[i] = 0;
    return i ? buf : NULL;
}

/* --- names ------------------------------------------------------------- */

static int32_t vec_s3eFileCheckExists(const char *name)
{
    char path[512];
    struct stat st;

    uint32_t own_size;

    if (!name)
        return 0;
    if (vec_asset_own(name, &own_size))
        return 1;
    resolve(name, path, sizeof(path), 0);
    if (cstat(path, &st) == 0)
        return 1;
    /* Not on the disk: ask the user filesystems (Derbh) directly. A full
     * s3eFileOpen would also try the disk again with an fopen, a slow miss
     * on the memory card, for every name no archive has. */
    {
    int i, yes = 0;
    for (i = s_nuserfs - 1; i >= 0 && !yes; i--) {
        void *h;
        ufs_lock();
        h = s_userfs[i].open(name, "rb");
        if (h) {
            s_userfs[i].close(h);
            yes = 1;
        }
        ufs_unlock();
    }
    return yes;
    }
}

/* s3eFileGetFileInt(path, prop): from libs3e_android.so --
 * 0 is-directory, 1 is-file, 2 writable, 3 user-dir?, 4 size,
 * 5 last-modified (ms), 6/8 user-fs queries. Returns int64. */
static int64_t vec_s3eFileGetFileInt(const char *name, int32_t prop)
{
    char path[512];
    struct stat st;
    uint32_t own_size;

    if (!name)
        return -1;
    if (vec_asset_own(name, &own_size))   /* the port's own file */
        return prop == 1 ? 1 : prop == 4 ? (int64_t)own_size : prop == 0 || prop == 2 ? 0 : -1;
    /* A file inside an archive exists only in the user filesystems
     * (Derbh), which answer first, as they do for opens. In SF2 the game
     * otherwise sized every archive member at nothing. */
    if (prop == 0 || prop == 1 || prop == 2 || prop == 4) {
        int i;
        for (i = s_nuserfs - 1; i >= 0; i--) {
            void *h;
            ufs_lock();
            h = s_userfs[i].open(name, "rb");
            if (h) {
                int64_t r = 0;
                if (prop == 1)
                    r = 1;
                else if (prop == 4) {
                    s_userfs[i].seek(h, 0, 2);
                    r = s_userfs[i].tell(h);
                }
                s_userfs[i].close(h);
                ufs_unlock();
                return r;
            }
            ufs_unlock();
        }
    }
    resolve(name, path, sizeof(path), 0);
    if (cstat(path, &st) != 0) {
        if (prop == 0 || prop == 1 || prop == 2)
            return 0;
        return -1;
    }
    switch (prop) {
    case 0: return S_ISDIR(st.st_mode) ? 1 : 0;
    case 1: return S_ISREG(st.st_mode) ? 1 : 0;
    case 2: return strncmp(name, "rom:", 4) != 0;
    case 3: return 0;
    case 4: return (int64_t)st.st_size;
    case 5: return (int64_t)st.st_mtime * 1000;
    default:
        LOGW("s3eFileGetFileInt(%s, %d) unknown", name, (int)prop);
        return -1;
    }
}

static int32_t vec_s3eFileGetError(void) { return s_err; }

/* Queued like a write; only whether there is anything to delete is
 * answered now. */
static int32_t vec_s3eFileDelete(const char *name)
{
    char path[512];
    struct stat st;
    resolve(name, path, sizeof(path), 1);
    LOGV("s3eFileDelete(%s) -> %s", name, path);
    if (!wq_pending(path) && stat(path, &st) != 0)
        return S3E_RESULT_ERROR;
    wq_push(JOB_DELETE, path, NULL, 0);
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eFileRename(const char *from, const char *to)
{
    char a[512], b[512];
    resolve(from, a, sizeof(a), 0);
    resolve(to, b, sizeof(b), 1);
    wq_wait(b);
    remove(b);
    {
    int r = rename(a, b) == 0 ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
    stat_cache_drop();
    return r;
    }
}

/* Like a delete: queued, answered from whether the directory exists.
 * libs3e_android.so returns 1 (error) for NULL, too-long or missing. */
static int32_t vec_s3eFileDeleteDirectory(const char *name)
{
    char path[512];
    struct stat st;
    if (!name) {
        s_err = S3E_FILE_ERR_PARAM;
        return S3E_RESULT_ERROR;
    }
    resolve(name, path, sizeof(path), 1);
    LOGI("s3eFileDeleteDirectory(%s) -> %s", name, path);
    if (!wq_pending(path) && (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))) {
        s_err = S3E_FILE_ERR_NOT_FOUND;
        return S3E_RESULT_ERROR;
    }
    wq_push(JOB_RMDIR, path, NULL, 0);
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eFileMakeDirectory(const char *name)
{
    char path[512];
    resolve(name, path, sizeof(path), 1);
    wq_push(JOB_MKDIR, path, NULL, 0);
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eFileAddUserFileSys(const vec_userfs *fs)
{
    if (!fs || s_nuserfs >= MAX_USERFS) {
        s_err = fs ? S3E_FILE_ERR_TOO_MANY : S3E_FILE_ERR_PARAM;
        return S3E_RESULT_ERROR;
    }
    s_userfs[s_nuserfs++] = *fs;
    LOGI("s3eFileAddUserFileSys #%d (open=%p)", s_nuserfs, (void *)fs->open);
    return S3E_RESULT_SUCCESS;
}

/* --- directory listing ------------------------------------------------- */

typedef struct vec_list {
    char *names;      /* NUL-separated, double-NUL terminated */
    char *next;
} vec_list;

static vec_list *vec_s3eFileListDirectory(const char *name)
{
    char path[512];
    DIR *d;
    struct dirent *e;
    size_t cap = 4096, len = 0;
    vec_list *l;

    resolve(name && *name ? name : ".", path, sizeof(path), 0);
    d = opendir(path);
    if (!d) {
        s_err = S3E_FILE_ERR_NOT_FOUND;
        return NULL;
    }
    l = calloc(1, sizeof(*l));
    l->names = malloc(cap);
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name) + 1;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (len + n + 1 > cap)
            l->names = realloc(l->names, cap *= 2);
        memcpy(l->names + len, e->d_name, n);
        len += n;
    }
    closedir(d);
    l->names[len] = 0;
    l->next = l->names;
    return l;
}

static int32_t vec_s3eFileListNext(vec_list *l, char *out)
{
    if (!l || !out || !*l->next)
        return S3E_RESULT_ERROR;
    strcpy(out, l->next);
    l->next += strlen(l->next) + 1;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eFileListClose(vec_list *l)
{
    if (l) {
        free(l->names);
        free(l);
    }
    return S3E_RESULT_SUCCESS;
}

static void *load(vec_file *f, uint32_t *size);

/* Read a whole game file (any drive or user filesystem) into a malloc'd
 * buffer, for shims that take a file name, like s3eAudioPlay. */
/* The disk path a game name resolves to, if a regular file is there. */
int vec_file_disk_path(const char *name, char *out, size_t n)
{
    struct stat st;
    if (!name || !*name)
        return -1;
    resolve(name, out, n, 0);
    return cstat(out, &st) == 0 && S_ISREG(st.st_mode) ? 0 : -1;
}

void *vec_file_load(const char *name, uint32_t *size)
{
    return load(vec_s3eFileOpen(name, "rt"), size);   /* as CCSAXParser opens */
}

static void *load(vec_file *f, uint32_t *size)
{
    int32_t n;
    void *buf = NULL;

    if (!f)
        return NULL;
    n = vec_s3eFileGetSize(f);
    if (n > 0 && (buf = malloc((size_t)n)) != NULL &&
        vec_s3eFileRead(buf, 1, (uint32_t)n, f) != (uint32_t)n) {
        free(buf);
        buf = NULL;
    }
    vec_s3eFileClose(f);
    if (buf && size)
        *size = (uint32_t)n;
    return buf;
}

const vec_export vec_exports_file[] = {
    { "s3eFileOpen", (void *)vec_s3eFileOpen },
    { "s3eFileOpenFromMemory", (void *)vec_s3eFileOpenFromMemory },
    { "s3eFileClose", (void *)vec_s3eFileClose },
    { "s3eFileRead", (void *)vec_s3eFileRead },
    { "s3eFileWrite", (void *)vec_s3eFileWrite },
    { "s3eFileSeek", (void *)vec_s3eFileSeek },
    { "s3eFileTell", (void *)vec_s3eFileTell },
    { "s3eFileGetSize", (void *)vec_s3eFileGetSize },
    { "s3eFileEOF", (void *)vec_s3eFileEOF },
    { "s3eFileGetChar", (void *)vec_s3eFileGetChar },
    { "s3eFileReadString", (void *)vec_s3eFileReadString },
    { "s3eFileCheckExists", (void *)vec_s3eFileCheckExists },
    { "s3eFileGetFileInt", (void *)vec_s3eFileGetFileInt },
    { "s3eFileGetError", (void *)vec_s3eFileGetError },
    { "s3eFileDelete", (void *)vec_s3eFileDelete },
    { "s3eFileRename", (void *)vec_s3eFileRename },
    { "s3eFileMakeDirectory", (void *)vec_s3eFileMakeDirectory },
    { "s3eFileDeleteDirectory", (void *)vec_s3eFileDeleteDirectory },
    { "s3eFileAddUserFileSys", (void *)vec_s3eFileAddUserFileSys },
    { "s3eFileListDirectory", (void *)vec_s3eFileListDirectory },
    { "s3eFileListNext", (void *)vec_s3eFileListNext },
    { "s3eFileListClose", (void *)vec_s3eFileListClose },
    { NULL, NULL }
};
