#define COBJMACROS
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "image_load.h"
#include "loader.h"
#include "render.h"

struct entry {
    wchar_t *path;
    bool done;
    struct loaded res;
    struct entry *next_trash;
};

struct loader {
    HWND hwnd;
    UINT msg;

    SRWLOCK lock;
    CONDITION_VARIABLE wakeup;
    // --- protected by lock
    ID3D11Device *dev;
    struct entry *slots[LOADER_SLOTS]; // by priority
    struct entry *trash;               // freeing is slow, so the thread does it
};

static void entry_free(struct entry *e)
{
    if (e->res.tex)
        ID3D11Texture2D_Release(e->res.tex);
    image_free(e->res.img);
    free(e->path);
    free(e);
}

static struct entry *entry_new(const wchar_t *path)
{
    struct entry *e = calloc(1, sizeof(*e));
    if (e)
        e->path = _wcsdup(path);
    if (e && !e->path) {
        free(e);
        e = NULL;
    }
    return e;
}

static struct entry *find(struct loader *ld, const wchar_t *path)
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (ld->slots[n] && !wcscmp(ld->slots[n]->path, path))
            return ld->slots[n];
    }
    return NULL;
}

static struct entry *next_job(struct loader *ld)
{
    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (ld->slots[n] && !ld->slots[n]->done)
            return ld->slots[n];
    }
    return NULL;
}

static DWORD WINAPI loader_thread(void *arg)
{
    struct loader *ld = arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    AcquireSRWLockExclusive(&ld->lock);
    while (1) {
        struct entry *job = next_job(ld);
        if (!job && ld->trash) {
            struct entry *e = ld->trash;
            ld->trash = e->next_trash;
            ReleaseSRWLockExclusive(&ld->lock);
            entry_free(e);
            AcquireSRWLockExclusive(&ld->lock);
            continue;
        }
        if (!job) {
            SleepConditionVariableSRW(&ld->wakeup, &ld->lock, INFINITE, 0);
            continue;
        }

        // The job can be dropped at any time while unlocked, so work on a copy.
        struct entry *e = entry_new(job->path);
        if (!e) {
            wcscpy(job->res.err, L"out of memory");
            job->done = true;
            PostMessageW(ld->hwnd, ld->msg, 0, 0);
            continue;
        }
        ReleaseSRWLockExclusive(&ld->lock);
        e->res.img = image_load(e->path, e->res.err, ARRAYSIZE(e->res.err));
        AcquireSRWLockExclusive(&ld->lock);

        while (!ld->dev)
            SleepConditionVariableSRW(&ld->wakeup, &ld->lock, INFINITE, 0);
        if (e->res.img && find(ld, e->path)) {
            ReleaseSRWLockExclusive(&ld->lock);
            e->res.tex = render_upload(ld->dev, e->res.img);
            AcquireSRWLockExclusive(&ld->lock);
        }

        job = find(ld, e->path);
        if (job && !job->done) {
            job->res = e->res;
            job->done = true;
            e->res = (struct loaded){0};
            PostMessageW(ld->hwnd, ld->msg, 0, 0);
        }
        e->next_trash = ld->trash;
        ld->trash = e;
    }
}

struct loader *loader_create(HWND hwnd, UINT msg)
{
    struct loader *ld = calloc(1, sizeof(*ld));
    if (!ld)
        return NULL;
    ld->hwnd = hwnd;
    ld->msg = msg;
    InitializeSRWLock(&ld->lock);
    InitializeConditionVariable(&ld->wakeup);

    // Runs until the process exits.
    HANDLE thread = CreateThread(NULL, 0, loader_thread, ld, 0, NULL);
    if (!thread) {
        free(ld);
        return NULL;
    }
    CloseHandle(thread);
    return ld;
}

void loader_set_device(struct loader *ld, ID3D11Device *dev)
{
    AcquireSRWLockExclusive(&ld->lock);
    ld->dev = dev;
    ReleaseSRWLockExclusive(&ld->lock);
    WakeConditionVariable(&ld->wakeup);
}

void loader_want(struct loader *ld, const wchar_t *const paths[LOADER_SLOTS])
{
    struct entry *slots[LOADER_SLOTS] = {0};

    AcquireSRWLockExclusive(&ld->lock);
    for (int n = 0; n < LOADER_SLOTS; n++) {
        bool repeated = false;
        for (int i = 0; i < n && paths[n]; i++)
            repeated |= paths[i] && !wcscmp(paths[i], paths[n]);
        if (!paths[n] || repeated)
            continue;

        for (int i = 0; i < LOADER_SLOTS; i++) {
            if (ld->slots[i] && !wcscmp(ld->slots[i]->path, paths[n])) {
                slots[n] = ld->slots[i];
                ld->slots[i] = NULL;
                break;
            }
        }
        if (!slots[n])
            slots[n] = entry_new(paths[n]);
    }

    for (int n = 0; n < LOADER_SLOTS; n++) {
        if (ld->slots[n]) {
            ld->slots[n]->next_trash = ld->trash;
            ld->trash = ld->slots[n];
        }
        ld->slots[n] = slots[n];
    }
    ReleaseSRWLockExclusive(&ld->lock);
    WakeConditionVariable(&ld->wakeup);
}

const struct loaded *loader_get(struct loader *ld, const wchar_t *path)
{
    AcquireSRWLockExclusive(&ld->lock);
    struct entry *e = find(ld, path);
    const struct loaded *res = e && e->done ? &e->res : NULL;
    ReleaseSRWLockExclusive(&ld->lock);
    return res;
}
