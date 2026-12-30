// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno 840 (SM8850P / iceland): busy-register GPU hang detection state machine.
//
// Ported from juniorWee/y700-gen5-macos (BaldurGpuHang.h, BSD-2-Clause-Patent,
// commit 4bce9d2bb7a8fc760a65a0ba8e460fb9d6468d8b), itself adapted from
// counhopig/xiaomipad-8pro-macos-linux (ffa618c, BSD-2-Clause-Patent, Adreno 830).
//
// Boot arguments:
//   iceland-gpuhang-mode=0  (default / absent): unchanged upstream NativeAdrenoSubmit::hangCheck rule.
//   iceland-gpuhang-mode=2  busy-register rule: while RBBM_STATUS bit 22 (GPU_BUSY_IGN_AHB_CP) is set,
//                           a job gets 30 s (or iceland-gpuhang-long); when idle, two looks in a row
//                           (>= 400 ms apart at 500 ms polling) mark a hang. After recovery, queued
//                           jobs belonging to the same guilty non-WindowServer client VM are dropped.
//   iceland-gpuhang-long=<s>  working-job timeout cap in seconds (1..600, default 30).
//
// Header only and free of IOKit: host tests (package/adreno840/tests/test_gpu_hang.cpp) compile this directly.
#ifndef ICELAND_GPU_HANG_H
#define ICELAND_GPU_HANG_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    IGH_MODE_OLD = 0,
    IGH_MODE_BUSY = 2,
    // A8XX RBBM_STATUS (dword 0x012) bit 22: GPU_BUSY_IGN_AHB_CP (busy, excluding AHB and CP).
    IGH_STATUS_WORKING = 1u << 22,
    IGH_CP_WORDS = 11,             // NativeAdrenoRing::progressState (6) + bvProgressState (5)
    IGH_PROGRESS_RETRIES = 3,      // matches msm DRM_MSM_HANGCHECK_PROGRESS_RETRIES
    IGH_WORKING_US = 30000000,     // default cap for continuously working job (30 s)
    IGH_IDLE_US = 400000,          // two 500 ms polls less lock-wait jitter
    IGH_PERIOD_US = 500000,
    IGH_ASK_US = 60000000          // keep shared status asking kernel after jobs were dropped
};

enum igh_verdict {
    IGH_GO_ON = 0,
    IGH_HUNG_IDLE = 1,
    IGH_HUNG_WORKING = 2
};

struct igh_state {
    int armed;                     // work is pending and was observed at least once
    int idle;                      // last look saw nothing working; idle_us is first such look in a row
    uint32_t fence;                // last finished fence when armed
    unsigned retries;              // looks that saw CP move, up to IGH_PROGRESS_RETRIES
    uint32_t cp[IGH_CP_WORDS];
    uint64_t now_us, armed_us, progress_us, idle_us;
    uint64_t working_us;           // working cap in us; 0 means IGH_WORKING_US
    // Telemetry / logging only:
    unsigned looks, working, old_retries;
    int old_rule;                  // nonzero if upstream rule would already have fired
    uint32_t status;               // last sampled RBBM_STATUS
};

static inline void igh_rest(struct igh_state *s) { s->armed = 0; }

static inline uint64_t igh_working_us(const struct igh_state *s) {
    return s->working_us ? s->working_us : (uint64_t)IGH_WORKING_US;
}

static inline enum igh_verdict igh_look(struct igh_state *s, uint64_t now_us, uint32_t fence,
                                        const uint32_t cp[IGH_CP_WORDS], uint32_t status) {
    const int working = (status & IGH_STATUS_WORKING) != 0;
    int moved = 0;
    unsigned i;
    if (!now_us) now_us = s->now_us + IGH_PERIOD_US;
    s->now_us = now_us;
    if (!s->armed || fence != s->fence) {
        s->armed = 1;
        s->fence = fence;
        s->retries = 0;
        s->armed_us = s->progress_us = now_us;
        s->looks = s->working = 0;
        s->old_retries = 0;
        s->old_rule = 0;
        s->idle = 0;
        moved = 1;                 // saved CP words belonged to a previous job
    }
    for (i = 0; i < IGH_CP_WORDS; ++i) {
        if (cp[i] != s->cp[i]) moved = 1;
        s->cp[i] = cp[i];
    }
    s->status = status;
    ++s->looks;
    if (s->looks == 2) s->old_retries = 1;
    else if (s->looks > 2) {
        if (!moved || s->old_retries >= IGH_PROGRESS_RETRIES) s->old_rule = 1;
        else ++s->old_retries;
    }
    if (working) {
        ++s->working;
        s->idle = 0;
    } else if (!s->idle) {
        s->idle = 1;
        s->idle_us = now_us;
    }
    if (s->looks == 1) return IGH_GO_ON;
    if (moved && s->retries < IGH_PROGRESS_RETRIES) {
        ++s->retries;
        s->progress_us = now_us;
        if (s->idle) s->idle_us = now_us;
        return IGH_GO_ON;
    }
    if (s->idle && now_us - s->idle_us >= IGH_IDLE_US) return IGH_HUNG_IDLE;
    if (now_us - s->progress_us >= igh_working_us(s)) return IGH_HUNG_WORKING;
    return IGH_GO_ON;
}

#ifdef __cplusplus
}
#endif
#endif
