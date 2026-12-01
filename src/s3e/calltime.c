/* VEC_CALLTIME builds (./scripts/build.sh calltime): time spent in each
 * s3e shim, per frame.
 *
 * vec_import_resolve puts every s3e export the game imports behind a
 * thunk (calltime.S) that adds the call's wall time to that export's
 * total. A slow frame then names the shims it spent its time in
 * (vec_calltime_frame_report, from prof.c), next to the GL calls
 * (gl.c). Times are inclusive: a shim that runs game callbacks
 * (s3eDeviceYield) counts them too. Only the main thread's calls count.
 */
#include <stdio.h>
#include <string.h>

#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#if VEC_CALLTIME

#define CT_MAX 512
void *vec_calltime_real[CT_MAX];
extern const uint8_t vec_calltime_thunks[];
static const char *s_name[CT_MAX];
static uint64_t s_us[CT_MAX];
static uint32_t s_calls[CT_MAX];
static int s_n;

void *vec_calltime_wrap(const char *name, void *fn)
{
    if (s_n >= CT_MAX)
        return fn;
    s_name[s_n] = name;   /* the export tables' names are static */
    vec_calltime_real[s_n] = fn;
    return (void *)(vec_calltime_thunks + 8 * s_n++);
}

uint64_t vec_calltime_now(void)
{
    return vec_plat_time_us();
}

void vec_calltime_done(int i, uint64_t t0)
{
    if (!vec_thread_is_main())
        return;
    s_us[i] += vec_plat_time_us() - t0;
    s_calls[i]++;
}

void vec_calltime_frame_report(int slow)
{
    int i, k, n = 0;
    char line[480];
    if (slow) {
        int len = snprintf(line, sizeof(line), "  s3e:");
        for (k = 0; k < 8; k++) {
            int best = -1;
            for (i = 0; i < s_n; i++)
                if (s_us[i] >= 2000 && (best < 0 || s_us[i] > s_us[best]))
                    best = i;
            if (best < 0)
                break;
            len += snprintf(line + len, sizeof(line) - (size_t)len, " %s %ux %u ms", s_name[best],
                            (unsigned)s_calls[best], (unsigned)(s_us[best] / 1000));
            s_us[best] = 0;
            n++;
            if (len >= (int)sizeof(line) - 1)
                break;
        }
        if (n)
            LOGI("%s", line);
    }
    memset(s_us, 0, sizeof(s_us));
    memset(s_calls, 0, sizeof(s_calls));
}

#endif
