/* s3eCompression: streaming decompression with the input pulled through a
 * game callback (ported from Shadow Fight 2). Contract, from
 * libs3e_android.so (SF2 docs/RE_NOTES.md):
 *
 *   Init(type, read_cb, ud) -> handle 1..4, or 0 on failure
 *       type 0 AUTO, 1 NONE (stored), 2 ZLIB, 3 GZIP, 4 LZMA
 *       read_cb(&{buf, len}, ud) -> bytes supplied; fewer than len = end
 *   Read(handle, buf, &len) -> 0 with *len bytes produced, 1 at end/error
 *   Final(handle) -> 0
 *
 * AUTO sniffs the first bytes like the original: gzip magic, then a valid
 * zlib header, then an LZMA-alone header, else stored.
 *
 * Vector's Derbh archives (.dz) are LZMA, which SF2's never were: every
 * chunk is an LZMA-alone stream (5 property bytes, 8-byte length), decoded
 * with liblzma's alone decoder. Like the .s3e itself, a stream may end
 * without an end marker, so running out of input after some output is
 * the end, not an error.
 *
 * LZMA cache. On the Vita, liblzma decodes ~2.7 MB/s (a 444 MHz A9), and
 * boot decodes ~11 MB of animations.dz in one 4 s frame. So at Init the
 * first KEY_WIN bytes of an LZMA stream's input are read and hashed
 * (64 bits of key_hash + the window's length + the output size from the
 * header); the first time a stream is decoded its output is appended to
 * <data>/port_cache/lzma3.pack (and its key to lzma3.idx) on file.c's
 * writer thread, and from then on a stream with that key is served from
 * the pack without decoding. Derbh's input callback is not bounded by the
 * stream: it hands out the rest of the archive (megabytes), so the key
 * cannot be "the whole input". 256 KB holds the entire compressed stream
 * for every stream the game has (outputs are at most ~570 KB), and the
 * key is the content, so the cache cannot go stale; deleting port_cache/
 * just rebuilds it.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>
#include <lzma.h>

enum { T_AUTO, T_NONE, T_ZLIB, T_GZIP, T_LZMA };
#define MAX_STREAMS 4
#define IN_SIZE (64 * 1024)

typedef struct {
    void *buf;
    int32_t len;
} vec_read_req;

typedef struct {
    int used, type, in_eof, done;
    s3eCallback read_cb;
    void *ud;
    z_stream z;        /* also holds the input window for zlib and stored */
    lzma_stream lz;
    /* LZMA: the first KEY_WIN bytes of input, read at Init (the key) */
    uint8_t *src;
    uint32_t src_len;
    uint32_t h1, h2, expect;   /* key; expect = output size from the header */
    /* LZMA, cache hit: the output, served from memory */
    uint8_t *hit;
    uint32_t hit_len, hit_pos;
    /* LZMA, cache miss: the output so far, recorded for the pack */
    uint8_t *rec;
    uint32_t rec_len;
    uint8_t in[IN_SIZE];
} vec_stream;

/* --- LZMA cache ---------------------------------------------------------- */

typedef struct {
    uint32_t h1, h2, in_len, out_len, off;
} cache_ent;

#define CACHE_MAX_OUT (32u * 1024 * 1024)
#define KEY_WIN (256u * 1024)

static pthread_mutex_t s_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_cache_state;          /* 0 not loaded, 1 usable, -1 off */
static cache_ent *s_idx;
static int s_nidx, s_cap_idx;
static uint32_t s_pack_end;        /* where the next queued append lands */
static FILE *s_pack;               /* for reading hits */
static char s_pack_path[300], s_idx_path[300];
static unsigned s_hits, s_misses, s_stored;

static void cache_load_locked(void)
{
    struct stat st;
    FILE *fp;
    long n = 0;

    s_cache_state = -1;
    snprintf(s_pack_path, sizeof(s_pack_path), "%s/port_cache/lzma.pack", vec_data_dir);
    remove(s_pack_path);   /* version 1, keyed on the whole input: never matches */
    snprintf(s_pack_path, sizeof(s_pack_path), "%s/port_cache/lzma.idx", vec_data_dir);
    remove(s_pack_path);
    /* version 2, keyed on CRC-32 + Adler-32 of the window: never matches */
    snprintf(s_pack_path, sizeof(s_pack_path), "%s/port_cache/lzma2.pack", vec_data_dir);
    remove(s_pack_path);
    snprintf(s_pack_path, sizeof(s_pack_path), "%s/port_cache/lzma2.idx", vec_data_dir);
    remove(s_pack_path);
    snprintf(s_pack_path, sizeof(s_pack_path), "%s/port_cache/lzma3.pack", vec_data_dir);
    snprintf(s_idx_path, sizeof(s_idx_path), "%s/port_cache/lzma3.idx", vec_data_dir);
    if ((fp = fopen(s_idx_path, "rb"))) {
        fseek(fp, 0, SEEK_END);
        n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (n > 0 && n % (long)sizeof(cache_ent) == 0 && (s_idx = malloc((size_t)n)) &&
            fread(s_idx, 1, (size_t)n, fp) == (size_t)n) {
            s_nidx = s_cap_idx = (int)(n / (long)sizeof(cache_ent));
        } else if (n > 0) {
            LOGW("lzma cache: %s is damaged (%ld bytes), starting over", s_idx_path, n);
            free(s_idx);
            s_idx = NULL;
            n = -1;
        }
        fclose(fp);
    }
    s_pack_end = stat(s_pack_path, &st) == 0 ? (uint32_t)st.st_size : 0;
    if (n < 0) {
        remove(s_idx_path);
        remove(s_pack_path);
        s_pack_end = 0;
    }
    /* An index entry past the end of the pack (a crash between the two
     * appends) is dropped; pack bytes without an entry are only waste. */
    {
        int i, k = 0;
        for (i = 0; i < s_nidx; i++)
            if ((uint64_t)s_idx[i].off + s_idx[i].out_len <= s_pack_end)
                s_idx[k++] = s_idx[i];
        s_nidx = k;
    }
    if (s_nidx && (s_pack = fopen(s_pack_path, "rb")))
        setvbuf(s_pack, NULL, _IONBF, 0);
    LOGI("lzma cache: %d entries, %u KB in %s", s_nidx, (unsigned)(s_pack_end >> 10), s_pack_path);
    s_cache_state = 1;
}

/* The key's hash: xxHash32's four-lane core over the window, finished two
 * ways for 64 bits. CRC-32 + Adler-32 (the version 2 key) cost ~600 ms of
 * a 7.4 s level load on the Vita: 173 streams, 40 MB of windows. */
static uint32_t rotl(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }

static void key_hash(const uint8_t *p, uint32_t len, uint32_t *h1, uint32_t *h2)
{
    enum { P1 = 2654435761u, P2 = 2246822519u, P3 = 3266489917u, P4 = 668265263u, P5 = 374761393u };
    uint32_t v1 = P1 + P2, v2 = P2, v3 = 0, v4 = 0u - P1, a, b, w;
    uint32_t i = 0, n = len & ~15u;
    for (; i < n; i += 16) {
        memcpy(&w, p + i, 4);      v1 = rotl(v1 + w * P2, 13) * P1;
        memcpy(&w, p + i + 4, 4);  v2 = rotl(v2 + w * P2, 13) * P1;
        memcpy(&w, p + i + 8, 4);  v3 = rotl(v3 + w * P2, 13) * P1;
        memcpy(&w, p + i + 12, 4); v4 = rotl(v4 + w * P2, 13) * P1;
    }
    a = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18) + len;
    b = (v1 ^ rotl(v2, 5)) * P3 + (v3 ^ rotl(v4, 11)) * P4 + len * P5;
    for (; i < len; i++) {
        a = rotl(a + p[i] * P5, 11) * P1;
        b = rotl(b ^ (p[i] * P1), 7) * P2;
    }
    a ^= a >> 15; a *= P2; a ^= a >> 13; a *= P3; a ^= a >> 16;
    b ^= b >> 16; b *= P3; b ^= b >> 13; b *= P2; b ^= b >> 15;
    *h1 = a;
    *h2 = b;
}

/* The cached output for a key, malloc'd, or NULL. */
static uint8_t *cache_get(uint32_t h1, uint32_t h2, uint32_t in_len, uint32_t out_len)
{
    uint8_t *out = NULL;
    int i;
    pthread_mutex_lock(&s_cache_lock);
    if (!s_cache_state)
        cache_load_locked();
    for (i = 0; s_pack && i < s_nidx; i++) {
        const cache_ent *e = &s_idx[i];
        if (e->h1 != h1 || e->h2 != h2 || e->in_len != in_len || e->out_len != out_len)
            continue;
        if ((out = malloc(out_len ? out_len : 1)) &&
            (fseek(s_pack, (long)e->off, SEEK_SET) != 0 || fread(out, 1, out_len, s_pack) != out_len)) {
            LOGW("lzma cache: cannot read %u bytes at %u", (unsigned)out_len, (unsigned)e->off);
            free(out);
            out = NULL;
        }
        break;
    }
    if (out)
        s_hits++;
    else
        s_misses++;
    pthread_mutex_unlock(&s_cache_lock);
    return out;
}

/* Queue a decoded stream for the pack; takes ownership of out. */
/* Streams decoded but not yet queued for the disk. One append job per
 * stream (two file opens on the memory card each) backed the writer
 * thread up by ~500 jobs on a first boot, and the game's own save waited
 * behind them: a 10 s frame. They are collected here and queued once per
 * frame by vec_compress_frame. */
static uint8_t *s_pend_pack, *s_pend_idx;
static uint32_t s_pend_pack_len, s_pend_pack_cap, s_pend_idx_len, s_pend_idx_cap;

static int grow(uint8_t **buf, uint32_t *cap, uint32_t need)
{
    uint32_t n = *cap ? *cap : 256 * 1024;
    uint8_t *p;
    while (n < need)
        n *= 2;
    if (n == *cap)
        return 0;
    if (!(p = realloc(*buf, n)))
        return -1;
    *buf = p;
    *cap = n;
    return 0;
}

/* Record a decoded stream for the pack; takes ownership of out. */
static void cache_put(uint32_t h1, uint32_t h2, uint32_t in_len, uint8_t *out, uint32_t out_len)
{
    cache_ent e;
    pthread_mutex_lock(&s_cache_lock);
    if (s_cache_state != 1 || (uint64_t)s_pack_end + out_len > 0x7fffffffu ||
        grow(&s_pend_pack, &s_pend_pack_cap, s_pend_pack_len + out_len) < 0 ||
        grow(&s_pend_idx, &s_pend_idx_cap, s_pend_idx_len + (uint32_t)sizeof(e)) < 0) {
        pthread_mutex_unlock(&s_cache_lock);
        free(out);
        return;
    }
    e.h1 = h1;
    e.h2 = h2;
    e.in_len = in_len;
    e.out_len = out_len;
    e.off = s_pack_end;
    memcpy(s_pend_pack + s_pend_pack_len, out, out_len);
    memcpy(s_pend_idx + s_pend_idx_len, &e, sizeof(e));
    s_pend_pack_len += out_len;
    s_pend_idx_len += (uint32_t)sizeof(e);
    s_pack_end += out_len;
    s_stored++;
    if (s_stored == 1 || s_stored % 100 == 0)
        LOGI("lzma cache: storing stream %u (%u KB; %u hits, %u misses so far)", s_stored,
             (unsigned)(out_len >> 10), s_hits, s_misses);
    pthread_mutex_unlock(&s_cache_lock);
    free(out);
}

/* Once per frame (prof.c): queue what was decoded since the last frame. */
void vec_compress_frame(void)
{
    uint8_t *pack, *idx;
    uint32_t pack_len, idx_len;
    if (!s_pend_idx_len)
        return;   /* unlocked peek: a stream recorded meanwhile goes next frame */
    pthread_mutex_lock(&s_cache_lock);
    pack = s_pend_pack;
    pack_len = s_pend_pack_len;
    idx = s_pend_idx;
    idx_len = s_pend_idx_len;
    s_pend_pack = s_pend_idx = NULL;
    s_pend_pack_len = s_pend_pack_cap = s_pend_idx_len = s_pend_idx_cap = 0;
    pthread_mutex_unlock(&s_cache_lock);
    LOGI("lzma cache: writing %u streams (%u KB)", (unsigned)(idx_len / sizeof(cache_ent)),
         (unsigned)(pack_len >> 10));
    /* Pack first: the writer thread runs jobs in order, so an index entry
     * never reaches the disk before its data. */
    vec_file_queue_append(s_pack_path, pack, pack_len);
    vec_file_queue_append(s_idx_path, idx, idx_len);
}

/* Read up to KEY_WIN bytes of an LZMA stream's input (the first window
 * is already in s->in); the rest, if any, is pulled later by lzma_input. */
static int read_window(vec_stream *s)
{
    if (!(s->src = malloc(KEY_WIN)))
        return -1;
    s->src_len = s->z.avail_in < KEY_WIN ? s->z.avail_in : KEY_WIN;
    memcpy(s->src, s->z.next_in, s->src_len);
    s->z.avail_in = 0;
    while (!s->in_eof && s->src_len < KEY_WIN) {
        vec_read_req req;
        int32_t n, want = (int32_t)(KEY_WIN - s->src_len);
        req.buf = s->src + s->src_len;
        req.len = want;
        n = s->read_cb(&req, s->ud);
        if (n < 0)
            n = 0;
        if (n < want)
            s->in_eof = 1;
        s->src_len += (uint32_t)n;
    }
    return 0;
}

/* Input for the decoder once the window is used up: the usual 64 KB reads. */
static void lzma_input(vec_stream *s)
{
    if (s->lz.avail_in || s->in_eof)
        return;
    {
        vec_read_req req = { s->in, IN_SIZE };
        int32_t n = s->read_cb(&req, s->ud);
        if (n < 0)
            n = 0;
        if (n < IN_SIZE)
            s->in_eof = 1;
        s->lz.next_in = s->in;
        s->lz.avail_in = (size_t)n;
    }
}

/* LZMA Init after the sniff: take the input, then a hit or a decoder. */
static int lzma_start(vec_stream *s)
{
    lzma_stream init = LZMA_STREAM_INIT;
    lzma_ret r;
    uint64_t size = 0;
    int i;

    if (read_window(s) < 0) {
        LOGE("s3eCompressionDecompInit: no memory for an LZMA stream's input");
        return -1;
    }
    if (s->src_len >= 13) {
        for (i = 0; i < 8; i++)
            size |= (uint64_t)s->src[5 + i] << (8 * i);
        if (size && size <= CACHE_MAX_OUT) {
            s->expect = (uint32_t)size;
            key_hash(s->src, s->src_len, &s->h1, &s->h2);
            if ((s->hit = cache_get(s->h1, s->h2, s->src_len, s->expect))) {
                s->hit_len = s->expect;
                return 0;
            }
            s->rec = malloc(s->expect);   /* NULL: decode without recording */
        }
    }
    s->lz = init;
    if ((r = lzma_alone_decoder(&s->lz, UINT64_MAX)) != LZMA_OK) {
        LOGE("s3eCompressionDecompInit: lzma_alone_decoder failed (%d)", (int)r);
        return -1;
    }
    s->lz.next_in = s->src;
    s->lz.avail_in = s->src_len;
    return 0;
}

static void stream_free(vec_stream *s)
{
    free(s->src);
    free(s->hit);
    free(s->rec);
    free(s);
}

static vec_stream *s_streams[MAX_STREAMS];

/* Top up the input buffer; returns bytes now available. */
static uint32_t fill(vec_stream *s)
{
    if (s->z.avail_in == 0 && !s->in_eof) {
        vec_read_req req = { s->in, IN_SIZE };
        int32_t n = s->read_cb(&req, s->ud);
        if (n < 0)
            n = 0;
        if (n < IN_SIZE)
            s->in_eof = 1;
        s->z.next_in = s->in;
        s->z.avail_in = (uInt)n;
    }
    return s->z.avail_in;
}

static int sniff(const uint8_t *p, uint32_t n)
{
    if (n >= 2 && p[0] == 0x1f && p[1] == 0x8b)
        return T_GZIP;
    if (n >= 2 && p[0] < 0x80 && (p[0] & 0xf) == 8 && !(p[1] & 0x20) &&
        ((p[0] << 8) | p[1]) % 31 == 0)
        return T_ZLIB;
    if (n >= 13 && p[0] <= 0xe1 && !p[9] && !p[10] && !p[11] && !p[12] &&
        (p[1] | p[2] << 8 | p[3] << 16 | (uint32_t)p[4] << 24) <= 0x900000)
        return T_LZMA;
    return T_NONE;
}

static int32_t vec_s3eCompressionDecompInit(uint32_t type, s3eCallback read_cb, void *ud)
{
    vec_prof_add(VEC_PROF_DINIT, 0, 0);
    vec_stream *s;
    int h;

    if (type > T_LZMA || !read_cb)
        return 0;
    for (h = 0; h < MAX_STREAMS && s_streams[h]; h++) {}
    if (h == MAX_STREAMS) {
        LOGE("s3eCompressionDecompInit: all %d streams in use", MAX_STREAMS);
        return 0;
    }
    s = calloc(1, sizeof(*s));
    if (!s)
        return 0;
    s->read_cb = read_cb;
    s->ud = ud;
    fill(s);
    if (type == T_AUTO)
        type = (uint32_t)sniff(s->z.next_in, s->z.avail_in);
    s->type = (int)type;

    if (type == T_ZLIB || type == T_GZIP) {
        if (inflateInit2(&s->z, type == T_GZIP ? 16 + MAX_WBITS : MAX_WBITS) != Z_OK) {
            free(s);
            return 0;
        }
    } else if (type == T_LZMA) {
        if (lzma_start(s) < 0) {
            if (!s->hit)
                lzma_end(&s->lz);
            stream_free(s);
            return 0;
        }
    }
    s_streams[h] = s;
    LOGV("s3eCompressionDecompInit -> %d (type %d)", h + 1, s->type);
    return h + 1;
}

static int32_t decomp_read(int32_t h, void *buf, int32_t *len);

/* Decompression time (prof.c "decomp"). */
static int32_t vec_s3eCompressionDecompRead(int32_t h, void *buf, int32_t *len)
{
    uint64_t t0 = vec_plat_time_us();
    int32_t r = decomp_read(h, buf, len);
    vec_prof_add(VEC_PROF_DECOMP, vec_plat_time_us() - t0, r == 0 && len ? (uint32_t)*len : 0);
    return r;
}

static int32_t decomp_read(int32_t h, void *buf, int32_t *len)
{
    vec_stream *s = h >= 1 && h <= MAX_STREAMS ? s_streams[h - 1] : NULL;
    int32_t want, got = 0;

    if (!s || !buf || !len || *len <= 0)
        return S3E_RESULT_ERROR;
    want = *len;

    if (s->type == T_NONE) {
        while (got < want && fill(s)) {
            uint32_t n = s->z.avail_in < (uint32_t)(want - got) ? s->z.avail_in : (uint32_t)(want - got);
            memcpy((uint8_t *)buf + got, s->z.next_in, n);
            s->z.next_in += n;
            s->z.avail_in -= n;
            got += (int32_t)n;
        }
    } else if (s->type == T_LZMA && s->hit) {
        uint32_t n = s->hit_len - s->hit_pos;
        if (n > (uint32_t)want)
            n = (uint32_t)want;
        memcpy(buf, s->hit + s->hit_pos, n);
        s->hit_pos += n;
        got = (int32_t)n;
    } else if (s->type == T_LZMA) {
        s->lz.next_out = buf;
        s->lz.avail_out = (size_t)want;
        while (!s->done && s->lz.avail_out) {
            lzma_ret r;
            size_t before_in = s->lz.avail_in, before_out = s->lz.avail_out;
            /* No progress with no input left means the end: a stream
             * without an end marker just runs out of input. (The call is
             * still made then: the decoder may hold output that did not
             * fit last time.) */
            lzma_input(s);
            before_in = s->lz.avail_in;
            r = lzma_code(&s->lz, LZMA_RUN);
            if (r == LZMA_STREAM_END) {
                s->done = 1;
            } else if (r == LZMA_BUF_ERROR ||
                       (r == LZMA_OK && before_in == s->lz.avail_in && before_out == s->lz.avail_out)) {
                s->done = 1;   /* no progress possible: the input ends mid-stream */
            } else if (r != LZMA_OK) {
                LOGW("s3eCompression %d: LZMA error %d", h, (int)r);
                s->done = 1;
            }
        }
        got = want - (int32_t)s->lz.avail_out;
        if (s->rec) {
            if (s->rec_len + (uint32_t)got <= s->expect) {
                memcpy(s->rec + s->rec_len, buf, (size_t)got);
                s->rec_len += (uint32_t)got;
            } else {
                free(s->rec);   /* more output than the header said: do not cache */
                s->rec = NULL;
            }
        }
    } else {
        s->z.next_out = buf;
        s->z.avail_out = (uInt)want;
        while (!s->done && s->z.avail_out) {
            int r;
            if (!fill(s) && s->in_eof) {
                /* Input exhausted: let zlib flush what it still holds. */
                r = inflate(&s->z, Z_FINISH);
                if (r != Z_STREAM_END && r != Z_BUF_ERROR && r != Z_OK)
                    LOGW("s3eCompression %d: truncated stream (%d)", h, r);
                s->done = 1;
                break;
            }
            r = inflate(&s->z, Z_NO_FLUSH);
            /* The game's zlib and gzip data carries trailers that do not
             * match (Adler-32 / CRC-32 / length), and Marmalade does not
             * check them. zlib verifies the trailer only after producing
             * all the output, so a check failure is simply the end. */
            if (r == Z_DATA_ERROR && s->z.msg && strstr(s->z.msg, "check"))
                r = Z_STREAM_END;
            if (r == Z_STREAM_END)
                s->done = 1;
            else if (r != Z_OK && r != Z_BUF_ERROR) {
                LOGW("s3eCompression %d: inflate error %d (%s)", h, r, s->z.msg ? s->z.msg : "");
                s->done = 1;
            }
        }
        got = want - (int32_t)s->z.avail_out;
    }
    *len = got;
    return got ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
}

static int32_t vec_s3eCompressionDecompFinal(int32_t h)
{
    vec_stream *s = h >= 1 && h <= MAX_STREAMS ? s_streams[h - 1] : NULL;
    if (!s)
        return S3E_RESULT_ERROR;
    if (s->type == T_ZLIB || s->type == T_GZIP) {
        inflateEnd(&s->z);
    } else if (s->type == T_LZMA && !s->hit) {
        lzma_end(&s->lz);
        /* Only a stream decoded to the size its header gives is stored. */
        if (s->rec && s->rec_len == s->expect) {
            cache_put(s->h1, s->h2, s->src_len, s->rec, s->rec_len);
            s->rec = NULL;
        }
    }
    stream_free(s);
    s_streams[h - 1] = NULL;
    return S3E_RESULT_SUCCESS;
}

const vec_export vec_exports_compress[] = {
    { "s3eCompressionDecompInit", (void *)vec_s3eCompressionDecompInit },
    { "s3eCompressionDecompRead", (void *)vec_s3eCompressionDecompRead },
    { "s3eCompressionDecompFinal", (void *)vec_s3eCompressionDecompFinal },
    { NULL, NULL }
};
