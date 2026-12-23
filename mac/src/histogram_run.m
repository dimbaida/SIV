#import <Foundation/Foundation.h>

#include <os/lock.h>
#include <stdatomic.h>

#include "histogram_run.h"

struct job {
    const struct image *img;
    struct hist_part *total;
    int bands;
    atomic_int next_band;
    atomic_bool failed;
    os_unfair_lock lock; // protects total
};

// Runs on several threads at once, each taking bands until there are no more.
static void count_bands(struct job *job)
{
    struct hist_part *part = hist_part_create(job->img);
    if (!part) {
        job->failed = true;
        return;
    }

    while (1) {
        int band = job->next_band++;
        if (band >= job->bands)
            break;
        hist_part_count(part, job->img, band);
    }

    os_unfair_lock_lock(&job->lock);
    hist_part_merge(job->total, part);
    os_unfair_lock_unlock(&job->lock);
    hist_part_free(part);
}

bool histogram_compute(struct histogram *hist, const struct image *img)
{
    struct job job = {
        .img = img,
        .total = hist_part_create(img),
        .bands = hist_bands(img),
        .lock = OS_UNFAIR_LOCK_INIT,
    };
    if (!job.total)
        return false;

    int cores = (int)NSProcessInfo.processInfo.activeProcessorCount;
    // A block would get a copy of the job itself.
    struct job *shared = &job;
    dispatch_apply(MIN(cores, job.bands), DISPATCH_APPLY_AUTO, ^(size_t n) {
        (void)n;
        count_bands(shared);
    });

    hist_part_finish(job.total, img, hist);
    hist_part_free(job.total);
    return !job.failed;
}
