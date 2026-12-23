#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "exr.h"

#include "histogram.h"

#define BAND_ROWS 64

struct job {
    const struct image *img;
    struct histogram *out;
    int codes; // number of possible values, 0 for 32-bit float
    uint32_t *counts; // [codes][4]
    volatile LONG next_band;
    volatile LONG failed;
    SRWLOCK lock; // protects out and counts
};

static void add_value(struct histogram *h, int c, float v, uint32_t count)
{
    if (isnan(v))
        return;
    h->min[c] = fminf(h->min[c], v);
    h->max[c] = fmaxf(h->max[c], v);
    if (v < 0)
        h->below[c] += count;
    else if (v > 1)
        h->above[c] += count;
    else
        h->bins[c][(int)(v * (HIST_BINS - 1) + 0.5f)] += count;
}

static void init(struct histogram *h)
{
    memset(h, 0, sizeof(*h));
    for (int c = 0; c < 4; c++) {
        h->min[c] = INFINITY;
        h->max[c] = -INFINITY;
    }
}

static void merge(struct histogram *dst, const struct histogram *src)
{
    for (int c = 0; c < 4; c++) {
        for (int n = 0; n < HIST_BINS; n++)
            dst->bins[c][n] += src->bins[c][n];
        dst->below[c] += src->below[c];
        dst->above[c] += src->above[c];
        dst->min[c] = fminf(dst->min[c], src->min[c]);
        dst->max[c] = fmaxf(dst->max[c], src->max[c]);
    }
}

// Runs on several threads at once, each taking bands until there are no more.
static void CALLBACK count_bands(PTP_CALLBACK_INSTANCE inst, void *arg,
                                 PTP_WORK work)
{
    (void)inst;
    (void)work;
    struct job *job = arg;
    const struct image *img = job->img;
    struct histogram h;
    uint32_t *counts = calloc(job->codes + 1, 4 * sizeof(*counts));
    if (!counts) {
        InterlockedExchange(&job->failed, 1);
        return;
    }
    init(&h);

    while (1) {
        int y = (InterlockedIncrement(&job->next_band) - 1) * BAND_ROWS;
        if (y >= img->h)
            break;
        size_t start = (size_t)y * img->w * 4;
        size_t end = (size_t)min(y + BAND_ROWS, img->h) * img->w * 4;

        if (img->depth == DEPTH_U8) {
            const uint8_t *p = img->pixels;
            for (size_t n = start; n < end; n++)
                counts[p[n] * 4 + (n & 3)]++;
        } else if (img->depth == DEPTH_F32) {
            const float *p = img->pixels;
            for (size_t n = start; n < end; n++)
                add_value(&h, n & 3, p[n], 1);
        } else {
            const uint16_t *p = img->pixels;
            for (size_t n = start; n < end; n++)
                counts[p[n] * 4 + (n & 3)]++;
        }
    }

    AcquireSRWLockExclusive(&job->lock);
    merge(job->out, &h);
    for (int n = 0; n < job->codes * 4; n++)
        job->counts[n] += counts[n];
    ReleaseSRWLockExclusive(&job->lock);
    free(counts);
}

bool histogram_compute(struct histogram *hist, const struct image *img)
{
    struct job job = {
        .img = img,
        .out = hist,
        .codes = img->depth == DEPTH_U8 ? 256 :
                 img->depth == DEPTH_F32 ? 0 : 65536,
        .lock = SRWLOCK_INIT,
    };
    init(hist);
    job.counts = calloc(job.codes + 1, 4 * sizeof(*job.counts));
    if (!job.counts)
        return false;

    PTP_WORK work = CreateThreadpoolWork(count_bands, &job, NULL);
    int bands = img->h / BAND_ROWS + 1;
    int threads = min((int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
                      bands);
    for (int n = 1; n < threads && work; n++)
        SubmitThreadpoolWork(work);
    count_bands(NULL, &job, NULL);
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        CloseThreadpoolWork(work);
    }

    for (int n = 0; n < job.codes * 4; n++) {
        if (!job.counts[n])
            continue;
        float v;
        if (img->depth == DEPTH_F16) {
            uint16_t half = (uint16_t)(n / 4);
            exr_half_to_float(&half, &v, 1);
        } else {
            v = n / 4 / (float)(job.codes - 1);
        }
        add_value(hist, n & 3, v, job.counts[n]);
    }
    free(job.counts);
    return !job.failed;
}
