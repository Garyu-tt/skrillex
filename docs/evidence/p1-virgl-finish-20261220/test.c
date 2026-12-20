/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error assertions required
#endif
/* Exercise the exact end() path and inspect private diagnostic saturation.
 * Link the real adapter separately with its own scripted clock and sleep. */
#include "source/virtio_gpu.c"
int diagnostic_clock(clockid_t, struct timespec *);
#define clock_gettime diagnostic_clock
#include "tools/linux/replay_gpu.c"
#undef clock_gettime

enum Mode { FIRST, DELAYED, EXPIRED, START_FAIL, POLL_FAIL, BAD_ARG, NO_MEMORY,
            OTHER_ERROR, LATCHED_TIMEOUT, ON_CREATE, WRAP_TIME };
enum Fault { CLEAN, FIRST_FAIL, LAST_FAIL, BACKWARDS, NEGATIVE_SEC, NEGATIVE_NS,
             BIG_NS, BIG_SEC, MAX_OK, ONE_TOO_MANY };
typedef struct {
    enum Mode mode;
    enum Fault fault;
    uint64_t delta;
    SkrVirtioGpuResult result;
    const char *trace;
} Case;
#define SUCCESS SKR_VIRTIO_GPU_OK
#define TIMEOUT SKR_VIRTIO_GPU_TIMEOUT
#define ERROR SKR_VIRTIO_GPU_ERROR
static const Case table[] = {
    {FIRST,CLEAN,500,SUCCESS,"CFPM"},
    {DELAYED,CLEAN,80000,SUCCESS,"CFPWCSPM"},
    {ON_CREATE,CLEAN,600,SUCCESS,"CFMP"},
    {EXPIRED,CLEAN,UINT64_C(5000002000),TIMEOUT,"CFPC"},
    {EXPIRED,LAST_FAIL,0,TIMEOUT,"CFPC"},
    {START_FAIL,CLEAN,7,ERROR,"C"},
    {POLL_FAIL,CLEAN,43,ERROR,"CFPC"},
    {BAD_ARG,CLEAN,50,SKR_VIRTIO_GPU_INVALID,"CF"},
    {NO_MEMORY,CLEAN,20,SKR_VIRTIO_GPU_OUT_OF_MEMORY,"CF"},
    {OTHER_ERROR,BACKWARDS,0,ERROR,"CF"},
    {FIRST,FIRST_FAIL,0,SUCCESS,"CFPM"},
    {FIRST,LAST_FAIL,0,SUCCESS,"CFPM"},
    {FIRST,BACKWARDS,0,SUCCESS,"CFPM"},
    {FIRST,NEGATIVE_SEC,0,SUCCESS,"CFPM"},
    {FIRST,NEGATIVE_NS,0,SUCCESS,"CFPM"},
    {FIRST,BIG_NS,0,SUCCESS,"CFPM"},
    {FIRST,BIG_SEC,0,SUCCESS,"CFPM"},
    {FIRST,MAX_OK,11,SUCCESS,"CFPM"},
    {FIRST,ONE_TOO_MANY,0,SUCCESS,"CFPM"},
    {FIRST,CLEAN,0,SUCCESS,"CFPM"},
    /* The existing absolute deadline wraps here. Record the original
     * timeout decision unchanged, discard the invalid diagnostic interval. */
    {WRAP_TIME,BACKWARDS,0,TIMEOUT,"CFPC"},
    {LATCHED_TIMEOUT,CLEAN,0,TIMEOUT,""}
};
static const Case *test;
static SkrEglDevice *device;
static unsigned clocks, reads, polls, sleeps, diagnostic_reads, resets, row;
static char events[64];
static int fail_init;
static void event(char c) {
    size_t n=strlen(events);
    assert(n+1 < sizeof events);
    events[n]=c; events[n+1]=0;
}
static void stamp(struct timespec *t, uint64_t value) {
    t->tv_sec=(time_t)(value / UINT64_C(1000000000));
    t->tv_nsec=(long)(value % UINT64_C(1000000000));
}
int diagnostic_clock(clockid_t id, struct timespec *t) {
    assert(id==CLOCK_MONOTONIC && test && reads<2);
    int last=(int)reads++;
    ++diagnostic_reads;
    errno=ERANGE; /* A deliberate perturbation that must not reach the caller. */
    if (!last) {
        if (test->fault==FIRST_FAIL) return -1;
        stamp(t,test->fault==MAX_OK ? UINT64_MAX-test->delta : 800);
        return 0;
    }
    stamp(t,800+test->delta);
    switch (test->fault) {
        case LAST_FAIL: return -1;
        case BACKWARDS: stamp(t,799); break;
        case NEGATIVE_SEC: t->tv_sec=-1; break;
        case NEGATIVE_NS: t->tv_nsec=-1; break;
        case BIG_NS: t->tv_nsec=1000000000L; break;
        case BIG_SEC: t->tv_sec=INT64_MAX; break;
        case MAX_OK: stamp(t,UINT64_MAX); break;
        case ONE_TOO_MANY: stamp(t,UINT64_MAX); ++t->tv_nsec; break;
        default: break;
    }
    return 0;
}
int native_clock(clockid_t id, struct timespec *t) {
    assert(id==CLOCK_MONOTONIC && test && clocks<2);
    event('C');
    int last=(int)clocks++;
    if (!last) assert(errno==EDOM);
    if (test->mode==START_FAIL || (last && test->mode==POLL_FAIL)) { errno=EIO; return -1; }
    uint64_t start=test->mode==WRAP_TIME ? UINT64_MAX-1000 : UINT64_C(1000);
    uint64_t advance=test->mode==EXPIRED ? UINT64_C(5000000000) : 1;
    stamp(t,last ? start+advance : start);
    return 0;
}
int fake_sleep(const struct timespec *request, struct timespec *left) {
    assert(test->mode==DELAYED && !left && !request->tv_sec && request->tv_nsec==50000);
    ++sleeps;
    event('S');
    errno=EINTR;
    return -1;
}

int unexpected(int which, ...) { (void)which; abort(); }
int skr_egl_device_init(SkrEglDevice *e,SkrVirglAdapter *a,unsigned idx,int gles,int sw,FILE *log) {
    assert(!idx && !gles && !sw && !device);
    device=e; e->adapter=a; e->log=log;
    return !fail_init;
}
int skr_egl_device_init_on_display(SkrEglDevice *e,SkrVirglAdapter *a,EGLDisplay d,int g,int s,FILE *l) {
    return unexpected(21,e,a,d,g,s,l);
}
SkrVirtioGpuResult skr_egl_device_resume(void *p) { return (SkrVirtioGpuResult)unexpected(22,p); }
struct virgl_renderer_callbacks skr_egl_device_callbacks(void) {
    return (struct virgl_renderer_callbacks){4};
}
int skr_egl_device_close(SkrEglDevice *e) { assert(e==device); device=NULL; return 1; }
int virgl_renderer_init(void *e,int flags,struct virgl_renderer_callbacks *cb) {
    assert(e==device && !flags && cb->version==4); return 0;
}
void virgl_renderer_cleanup(void *e) { assert(e==device); }
void virgl_renderer_reset(void) { ++resets; }
void virgl_renderer_get_cap_set(uint32_t id,uint32_t *v,uint32_t *size) {
    assert(id==1 || id==2); *v=id; *size=16;
}
static void signal_fence(int match) {
    event(match ? 'M':'W');
    ++device->fences;
    uint32_t id=device->adapter->waiting;
    skr_virgl_adapter_fence_completed(device->adapter,match ? id : id+1);
}
int virgl_renderer_create_fence(int id,uint32_t context) {
    event('F');
    assert(id>0 && (uint32_t)id==device->adapter->waiting && context==row+1);
    if (test->mode==BAD_ARG) return -EINVAL;
    if (test->mode==NO_MEMORY) return ENOMEM;
    if (test->mode==OTHER_ERROR) return -ETIMEDOUT;
    if (test->mode==ON_CREATE) signal_fence(1);
    return 0;
}
void virgl_renderer_poll(void) {
    event('P');
    assert(++polls<=2);
    if (test->mode==FIRST) signal_fence(1);
    if (test->mode==DELAYED) signal_fence(polls>1);
}
static void run_case(ReplayGpu *gpu) {
    SkrVirtioGpu *d=&gpu->device;
    SkrVirglAdapter *a=device->adapter;
    test=&table[row];
    events[0]=0;
    clocks=reads=polls=sleeps=0;
    assert(!d->failed && !a->restore_error && a->timeout_ms==5000);
    if (test->mode==LATCHED_TIMEOUT) a->restore_error=TIMEOUT;
    if (!row) a->sequence=INT32_MAX;
    uint32_t seq=a->sequence;
    uint64_t failures=d->stats.backend_failures;
    errno=EDOM;
    uint32_t response=end(d,SUCCESS,row+1);
    int err=errno;
    assert(err==(test->mode==DELAYED ? EINTR :
                test->mode==START_FAIL || test->mode==POLL_FAIL ? EIO : EDOM));
    assert(!strcmp(events,test->trace));
    assert(d->stats.fence_waits==row+1);
    assert(d->stats.backend_failures==failures+(test->result!=SUCCESS));
    assert(!!d->failed==(test->result!=SUCCESS) && d->last_backend_error==test->result);
    assert(response==(test->result==SUCCESS ? OK_NODATA :
            test->result==SKR_VIRTIO_GPU_OUT_OF_MEMORY ? ERR_MEMORY : ERR_UNSPEC));
    assert(a->sequence==(test->mode==LATCHED_TIMEOUT ? seq : seq==INT32_MAX ? 1 : seq+1));
    assert(sleeps==(test->mode==DELAYED));
#ifdef SKR_DIAGNOSTIC_VIRGL_FINISH
    assert(reads==(test->mode==LATCHED_TIMEOUT ? 0u : 2u));
#else
    assert(!reads);
#endif
    printf("case=%u result=%u response=%u sequence=%u waiting=%u completed=%d "
           "errno=%d clocks=%u polls=%u sleeps=%u events=%s\n",
           row,(unsigned)d->last_backend_error,response,a->sequence,a->waiting,
           a->completed,err,clocks,polls,sleeps,events);
    if (d->failed) reset(d);
    test=NULL;
}
#ifdef SKR_DIAGNOSTIC_VIRGL_FINISH
static void saturation(void) {
    FinishStats s={0};
    finish_add(&s,&s.success.ns,UINT64_MAX-1);
    finish_add(&s,&s.success.ns,1);
    finish_add(&s,&s.success.ns,0);
    assert(s.success.ns==UINT64_MAX && !s.overflow);
    finish_add(&s,&s.success.ns,1);
    finish_add(&s,&s.timeout.calls,3);
    assert(s.success.ns==UINT64_MAX && s.overflow==1 && s.timeout.calls==3);
    s=(FinishStats){0};
    s.error.calls=UINT64_MAX;
    finish_add(&s,&s.error.calls,1);
    assert(s.error.calls==UINT64_MAX && s.overflow==1);
}
#endif
int main(void) {
    ReplayGpu g={0};
    SkrMachine m={0};
    SkrX64Pic8259 pic={0};
    ReplayGpuOptions options={.log=stdout};
    fail_init=1;
    assert(!replay_gpu_attach(&g,&m,&pic,options) && !device && !g.backend);
    fail_init=0;
    assert(replay_gpu_attach(&g,&m,&pic,options));
    assert(!replay_gpu_attach(&g,&m,&pic,options));
    /* Failure in the mutating callback precedes finish, and must not count. */
    assert(end(&g.device,ERROR,1)==ERR_UNSPEC && !g.device.stats.fence_waits);
    assert(g.device.failed && g.device.stats.backend_failures==1);
    reset(&g.device);
    for (row=0; row<sizeof(table)/sizeof(table[0]); ++row) run_case(&g);
    assert(!replay_gpu_close(&g)); /* A restore error stays latched across reset. */
    assert(replay_gpu_close(&g) && !device);
    m=(SkrMachine){0}; g=(ReplayGpu){0};
    assert(replay_gpu_attach(&g,&m,&pic,options));
    assert(replay_gpu_close(&g) && replay_gpu_close(&g)); /* Fresh owner, all zero. */
#ifdef SKR_DIAGNOSTIC_VIRGL_FINISH
    saturation();
    assert(diagnostic_reads==2*(row-1));
#else
    assert(!diagnostic_reads);
#endif
    printf("cases=%u resets=%u\n",row,resets);
    return 0;
}
