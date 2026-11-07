/* s3eVideo: not implemented yet, reported as unavailable so the game
 * skips its two videos.
 *
 * Vector 1.2.0 plays Video/intro.mp4 (link 0x4a02f334) and
 * Video/end_video.mp4 (0x4a0a3ba4) the same way:
 *     s3eVideoRegister(2, on_stop, ud);
 *     s3eVideoPlay(name, 1, 0, 0, 0, 0);
 *     if (s3eVideoGetError() == 0) return;   -- wait for on_stop
 *     ... otherwise go straight on to the next scene after 0.5 s
 * so a non-zero s3eVideoGetError is a clean skip. 0x4a0092b8 also calls
 * s3eVideoIsPlaying and stops a video that is playing.
 *
 * Real playback (sceAvPlayer on the Vita) can replace this later.
 */
#include "s3e/s3e_internal.h"

/* s3eVideoError: 0 is S3E_VIDEO_ERR_NONE; the game only tests for
 * non-zero. 5 is S3E_VIDEO_ERR_UNAVAIL in Marmalade's numbering, as for
 * the other subsystems' error enums (PARAM 1, TOO_MANY 2, ALREADY_REG 3,
 * NOT_FOUND 4, UNAVAIL 5). */
#define S3E_VIDEO_ERR_UNAVAIL 5

static int32_t vec_s3eVideoPlay(const char *name, uint32_t repeat, int32_t x, int32_t y,
                                int32_t w, int32_t h)
{
    LOGI("s3eVideoPlay(%s): no video playback, skipped", name ? name : "(null)");
    return S3E_RESULT_ERROR;
}

static int32_t vec_s3eVideoGetError(void) { return S3E_VIDEO_ERR_UNAVAIL; }
static int32_t vec_s3eVideoIsPlaying(void) { return 0; }
static void vec_s3eVideoStop(void) {}
static int32_t vec_s3eVideoRegister(uint32_t id, s3eCallback fn, void *ud) { return S3E_RESULT_SUCCESS; }
static int32_t vec_s3eVideoUnRegister(uint32_t id, s3eCallback fn) { return S3E_RESULT_SUCCESS; }

const vec_export vec_exports_video[] = {
    { "s3eVideoPlay", (void *)vec_s3eVideoPlay },
    { "s3eVideoGetError", (void *)vec_s3eVideoGetError },
    { "s3eVideoIsPlaying", (void *)vec_s3eVideoIsPlaying },
    { "s3eVideoStop", (void *)vec_s3eVideoStop },
    { "s3eVideoRegister", (void *)vec_s3eVideoRegister },
    { "s3eVideoUnRegister", (void *)vec_s3eVideoUnRegister },
    { NULL, NULL }
};
