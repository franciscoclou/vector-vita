/* s3eVideo: full-screen playback through the platform (sceAvPlayer on the
 * Vita, none on the harness), which plays the whole file inside
 * s3eVideoPlay. Without it the video is reported unavailable and the game
 * skips it.
 *
 * Vector 1.2.0 plays Video/intro.mp4 (0x4a0a3ba4, as "./video/intro.mp4")
 * and Video/end_video.mp4 (0x4a02f334, as plain "end_video.mp4") the same
 * way:
 *     s3eVideoRegister(2, on_stop, ud);
 *     s3eVideoPlay(name, 1, 0, 0, 0, 0);
 *     if (s3eVideoGetError() == 0) return;   -- wait for on_stop
 *     ... otherwise go straight on to the next scene after 0.5 s
 * So after a played video the registered callback is called (from the
 * main thread's next yield), and a failure is a clean skip.
 *
 * Both are looked for in Video/ first: end_video.mp4 is not at the asset
 * root, where its name points, and the intro's "video/" is spelled with a
 * capital V on the disk, which matters to sceAvPlayer.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

/* s3eVideoError: 0 is S3E_VIDEO_ERR_NONE; the game only tests for
 * non-zero. 5 is UNAVAIL in Marmalade's numbering, as for the other
 * subsystems' error enums (PARAM 1, TOO_MANY 2, ALREADY_REG 3,
 * NOT_FOUND 4, UNAVAIL 5). */
#define S3E_VIDEO_ERR_NONE    0
#define S3E_VIDEO_ERR_NOT_FOUND 4
#define S3E_VIDEO_ERR_UNAVAIL 5

#define NCB 4
static struct { s3eCallback fn; void *ud; } s_cb[NCB];
static int32_t s_error;
static int s_stopped;   /* a video finished: call the callbacks */

/* Video/<name> first, spelled as on the disk: the Vita's file functions
 * ignore case, but sceAvPlayer does not, and stopped at once (event 1, no
 * frame) on the game's "./video/intro.mp4". */
static int find_video(const char *name, char *path, size_t n)
{
    char alt[300];
    const char *base = strrchr(name, '/');
    snprintf(alt, sizeof(alt), "Video/%s", base ? base + 1 : name);
    if (vec_file_disk_path(alt, path, n) == 0)
        return 0;
    return vec_file_disk_path(name, path, n);
}

static int32_t vec_s3eVideoPlay(const char *name, uint32_t repeat, int32_t x, int32_t y,
                                int32_t w, int32_t h)
{
    char path[512];
    if (!name || find_video(name, path, sizeof(path)) != 0) {
        LOGI("s3eVideoPlay(%s): not found, skipped", name ? name : "(null)");
        s_error = S3E_VIDEO_ERR_NOT_FOUND;
        return S3E_RESULT_ERROR;
    }
    vec_file_sync();
    if (vec_plat_video_play(path) != 0) {
        LOGI("s3eVideoPlay(%s): no video playback, skipped", name);
        s_error = S3E_VIDEO_ERR_UNAVAIL;
        return S3E_RESULT_ERROR;
    }
    s_error = S3E_VIDEO_ERR_NONE;
    s_stopped = 1;
    return S3E_RESULT_SUCCESS;
}

void vec_video_poll(void)
{
    int i;
    if (!s_stopped)
        return;
    s_stopped = 0;
    for (i = 0; i < NCB; i++)
        if (s_cb[i].fn) {
            int32_t data[4] = { 0 };
            LOGI("video: stop callback %d", i);
            s_cb[i].fn(data, s_cb[i].ud);
        }
}

static int32_t vec_s3eVideoGetError(void) { return s_error; }
static int32_t vec_s3eVideoIsPlaying(void) { return 0; }
static void vec_s3eVideoStop(void) {}

static int32_t vec_s3eVideoRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id >= NCB)
        return S3E_RESULT_ERROR;
    s_cb[id].fn = fn;
    s_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t vec_s3eVideoUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < NCB && s_cb[id].fn == fn)
        s_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

const vec_export vec_exports_video[] = {
    { "s3eVideoPlay", (void *)vec_s3eVideoPlay },
    { "s3eVideoGetError", (void *)vec_s3eVideoGetError },
    { "s3eVideoIsPlaying", (void *)vec_s3eVideoIsPlaying },
    { "s3eVideoStop", (void *)vec_s3eVideoStop },
    { "s3eVideoRegister", (void *)vec_s3eVideoRegister },
    { "s3eVideoUnRegister", (void *)vec_s3eVideoUnRegister },
    { NULL, NULL }
};
