// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>
#include <unistd.h>
#include <dispatch/dispatch.h>

typedef struct {
    int64_t orientation;
    int32_t deviceOrientation;
    int32_t hingeState;
    int32_t tabletopPose;
} VPDevicePoseOverride;

static void note(const char *fmt, ...) {
    FILE *f = fopen("/private/var/tmp/duo-pose.log", "a");
    if (!f) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(f, "[%ld.%03ld] ", (long)ts.tv_sec, (long)(ts.tv_nsec / 1000000));
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int read_rotation_q(void) {
    FILE *f = fopen("/private/var/tmp/duo-pose-orientation", "r");
    if (!f) return -1;
    char b[32];
    int q = -1;
    if (fgets(b, sizeof b, f)) q = atoi(b);
    fclose(f);
    return (q >= 0 && q <= 3) ? q : -1;
}

static int read_hinge(void) {
    FILE *f = fopen("/private/var/tmp/duo-pose-hinge", "r");
    if (!f) return 3;
    char b[16];
    int h = -1;
    if (fgets(b, sizeof b, f)) h = atoi(b);
    fclose(f);
    return h == 1 ? 1 : 3;
}

/* Android rotation + posture -> the pose override that gives that panel its interface. */
static int64_t pose_orientation(int q, int hinge) {
    if (hinge == 1) {  /* folded: cover panel (vphone cover map) */
        switch (q & 3) {
            case 1: return 4;
            case 2: return 2;
            case 3: return 3;
            default: return 1;
        }
    }
    switch (q & 3) {   /* unfolded: inner panel */
        case 1: return 2;
        case 2: return 4;
        case 3: return 1;
        default: return 3;
    }
}

/* SBSDisplayToolService swapDisplayWithSettings:completion: (iOS 27.1), the swap Apple's
 * Duo tooling runs: SpringBoard sweeps its own hinge pose to the target and resolves the
 * displays' content modes as for a real fold.  targetHingePosition: 0 closed, 1 open flat. */
typedef struct {
    int64_t state;
    double duration;
    int64_t deviceOrientation;
    int64_t profileOverride;
    bool waitForCompletion;
    int64_t targetMode;
    double targetHingePosition;
    double reserved;
} VPDisplaySwapSettings;

static int display_swap(double position, double duration, int64_t orientation) {
    static Class service;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices",
               RTLD_NOW | RTLD_GLOBAL);
        service = (Class)objc_getClass("SBSDisplayToolService");
    });
    if (!service) return -3;
    SEL sel = sel_registerName("swapDisplayWithSettings:completion:");
    Method m = class_getInstanceMethod(service, sel);
    if (!m) return -2;
    VPDisplaySwapSettings s = {0};
    s.duration = duration;
    s.deviceOrientation = orientation;
    s.waitForCompletion = true;
    s.targetMode = 1;
    s.targetHingePosition = position;
    dispatch_semaphore_t replied = dispatch_semaphore_create(0);
    id client = ((id (*)(Class, SEL))objc_msgSend)(service, sel_registerName("new"));
    ((void (*)(id, SEL, VPDisplaySwapSettings, void (^)(void)))objc_msgSend)(client, sel, s, ^{
        dispatch_semaphore_signal(replied);
    });
    long waited = dispatch_semaphore_wait(replied,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(15 * NSEC_PER_SEC)));
    ((void (*)(id, SEL))objc_msgSend)(client, sel_registerName("invalidate"));
    return waited == 0 ? 1 : 0;
}

static const char* kCoverUUID = "1C896A2B-F0D7-405C-8D0F-66E4B80AD044";
static const char* kInnerUUID = "BF0DC480-5EE2-4EC1-B02B-C75E94759832";

static int set_primary(const char* uuid) {
    static Class service;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices",
               RTLD_NOW | RTLD_GLOBAL);
        service = (Class)objc_getClass("SBSDisplayToolService");
    });
    if (!service) return -3;
    SEL sel = sel_registerName("setPrimary:displayUUID:completion:");
    Method m = class_getInstanceMethod(service, sel);
    if (!m) { note("setPrimary unavailable"); return -2; }
    static int logged = 0;
    if (!logged) { logged = 1; note("setPrimary encoding=%s", method_getTypeEncoding(m)); }
    Class nsc = (Class)objc_getClass("NSString");
    id ns = ((id (*)(id, SEL, const char*))objc_msgSend)(nsc, sel_registerName("stringWithUTF8String:"), uuid);
    dispatch_semaphore_t replied = dispatch_semaphore_create(0);
    id client = ((id (*)(Class, SEL))objc_msgSend)(service, sel_registerName("new"));
    ((void (*)(id, SEL, BOOL, id, void (^)(void)))objc_msgSend)(client, sel, YES, ns, ^{
        dispatch_semaphore_signal(replied);
    });
    long waited = dispatch_semaphore_wait(replied,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC)));
    ((void (*)(id, SEL))objc_msgSend)(client, sel_registerName("invalidate"));
    return waited == 0 ? 1 : 0;
}

int main(void) {
    note("duo-pose start pid=%d uid=%d", (int)getpid(), (int)getuid());
    void *h = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices",
                     RTLD_NOW | RTLD_GLOBAL);
    if (!h) note("dlopen failed: %s", dlerror());
    SEL setSel = sel_registerName("setDevicePoseOverride:");
    SEL getSel = sel_registerName("getDevicePose");
    id client = nil;
    for (int i = 0; i < 180; ++i) {
        Class cls = objc_getClass("SBSTestAutomationService");
        if (cls && class_getInstanceMethod(cls, setSel)) {
            if (!client) {
                client = ((id (*)(Class, SEL))objc_msgSend)(cls, sel_registerName("new"));
                note("got SBSTestAutomationService class=%p client=%p", cls, client);
            }
            int q0 = read_rotation_q();
            if (q0 < 0) q0 = 0;
            int64_t ori0 = pose_orientation(q0, 3);
            VPDevicePoseOverride pose = {ori0, (int32_t)ori0, 3, 0};
            ((void (*)(id, SEL, VPDevicePoseOverride))objc_msgSend)(client, setSel, pose);
            if (class_getInstanceMethod(cls, getSel)) {
                VPDevicePoseOverride g = ((VPDevicePoseOverride (*)(id, SEL))objc_msgSend)(client, getSel);
                note("set open: get orientation=%lld dev=%d hinge=%d tabletop=%d",
                     (long long)g.orientation, g.deviceOrientation, g.hingeState, g.tabletopPose);
            } else {
                note("set open (no getDevicePose)");
            }
            break;
        }
        sleep(1);
    }
    if (!client) note("SBSTestAutomationService unavailable after wait");
    int lastQ = -1;
    int ticks = 0;
    for (;;) {
        int q = read_rotation_q();
        if (q < 0) q = 0;
        if (client && (q != lastQ || ticks % 300 == 0)) {
            /* Unified unfolded guest: pose is always the Duo open (hinge 3) state; q is
             * the unfolded portrait/landscape orientation (folded Android forces q=0). */
            int64_t ori = pose_orientation(q, 3);
            VPDevicePoseOverride pose = {ori, (int32_t)ori, 3, 0};
            ((void (*)(id, SEL, VPDevicePoseOverride))objc_msgSend)(client, setSel, pose);
            if (q != lastQ) note("rotation q=%d -> set unfolded ori=%lld", q, (long long)ori);
            lastQ = q;
        }
        ticks++;
        usleep(100000);
    }
    return 0;
}
