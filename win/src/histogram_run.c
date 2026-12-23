#include <windows.h>

#include "histogram_run.h"

struct job {
    const struct image *img;
    struct hist_part *total;
    int bands;
    volatile LONG next_band;
    volatile LONG failed;
    SRWLOCK lock; // protects total
};

// Runs on several threads at once, each taking bands until there are no more.
static void CALLBACK count_bands(PTP_CALLBACK_INSTANCE inst, void *arg,
                                 PTP_WORK work)
{
    (void)inst;
    (void)work;
    struct job *job = arg;
    struct hist_part *part = hist_part_create(job->img);
    if (!part) {
        InterlockedExchange(&job->failed, 1);
        return;
    }

    while (1) {
        int band = InterlockedIncrement(&job->next_band) - 1;
        if (band >= job->bands)
            break;
        hist_part_count(part, job->img, band);
    }

    AcquireSRWLockExclusive(&job->lock);
    hist_part_merge(job->total, part);
    ReleaseSRWLockExclusive(&job->lock);
    hist_part_free(part);
}

bool histogram_compute(struct histogram *hist, const struct image *img)
{
    struct job job = {
        .img = img,
        .total = hist_part_create(img),
        .bands = hist_bands(img),
        .lock = SRWLOCK_INIT,
    };
    if (!job.total)
        return false;

    PTP_WORK work = CreateThreadpoolWork(count_bands, &job, NULL);
    int threads = min((int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
                      job.bands);
    for (int n = 1; n < threads && work; n++)
        SubmitThreadpoolWork(work);
    count_bands(NULL, &job, NULL);
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        CloseThreadpoolWork(work);
    }

    hist_part_finish(job.total, img, hist);
    hist_part_free(job.total);
    return !job.failed;
}
