// SPDX-License-Identifier: BSD-2-Clause-Patent
// Header-only, zero-IOKit sleep-blocker diagnostics for OnePlus Pad 3 Pro (OPD2513 / SM8850P).
// Modeled on wuji-macos 0.4.0's `why=` blocker reporting so host tests and XNU kernel builds share
// identical formatting and state-tracking logic.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum IcelandSleepBlocker : uint32_t {
    kSleepBlockNone       = 0u,
    kSleepBlockNotReady   = 1u << 0,
    kSleepBlockSuperVooc  = 1u << 1,
    kSleepBlockDarkCharge = 1u << 2,
    kSleepBlockLidPending = 1u << 3,
    kSleepBlockPowerIrq   = 1u << 4,
    kSleepBlockTlmmOff    = 1u << 5,
    kSleepBlockCpuOffFail = 1u << 6,
    kSleepBlockSpurious   = 1u << 7,
    kSleepBlockAudio      = 1u << 8,
    kSleepBlockCamera     = 1u << 9,
    kSleepBlockUsb        = 1u << 10,
    kSleepBlockGpu        = 1u << 11,
};

struct IcelandSleepDiagState {
    uint32_t blockers;
    uint32_t ready_state;      // 0=init, 1=ready, negative cast from int32_t on error
    uint32_t veto_count;
    uint32_t sleep_entries;
    uint32_t wakes;
    uint32_t will_not_sleep;
    uint32_t cpu_off_failures;
    uint32_t spurious_wakes;
    uint32_t last_wake_reason;
    int32_t  last_wake_source; // 0=none, 1=power, 2=pogo, 3=lid
    uint32_t last_wake_intid;
    uint64_t last_asleep_ms;
    uint64_t total_asleep_ms;
};

static inline void iceland_sleep_diag_set_bit(uint32_t *mask, uint32_t bit, bool active) {
    if (!mask || bit == 0u) return;
    if (active) {
        *mask |= bit;
    } else {
        *mask &= ~bit;
    }
}

static inline const char *iceland_sleep_diag_wake_name(uint32_t reason, int src) {
    if (src == 3) return "iceland cover open";
    if (src == 2) return "pogo input";
    if (src == 1) return "power key";
    if (reason == 1u) return "wake source";
    if (reason == 2u) return "timer";
    if (reason == 3u) return "storm";
    return "none";
}

static inline size_t iceland_sleep_diag_append_str(char *buf, size_t cap, size_t pos, const char *s) {
    if (!buf || cap == 0 || !s) return pos;
    while (*s) {
        if (pos + 1 < cap) {
            buf[pos] = *s;
        }
        ++pos;
        ++s;
    }
    return pos;
}

static inline size_t iceland_sleep_diag_append_char(char *buf, size_t cap, size_t pos, char c) {
    if (!buf || cap == 0) return pos;
    if (pos + 1 < cap) {
        buf[pos] = c;
    }
    return pos + 1;
}

static inline size_t iceland_sleep_diag_append_u64(char *buf, size_t cap, size_t pos, uint64_t v) {
    char tmp[24];
    size_t n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0) {
        pos = iceland_sleep_diag_append_char(buf, cap, pos, tmp[--n]);
    }
    return pos;
}

static inline size_t iceland_sleep_diag_format_why(uint32_t mask, char *buf, size_t cap) {
    if (!buf || cap == 0) return 0;
    static const struct {
        uint32_t bit;
        const char *name;
    } kTokens[] = {
        { kSleepBlockNotReady,   "not-ready" },
        { kSleepBlockSuperVooc,  "supervooc" },
        { kSleepBlockDarkCharge, "dark-charge" },
        { kSleepBlockLidPending, "lid-pending" },
        { kSleepBlockPowerIrq,   "power-irq" },
        { kSleepBlockTlmmOff,    "tlmm-off" },
        { kSleepBlockCpuOffFail, "cpu-off-fail" },
        { kSleepBlockSpurious,   "spurious" },
        { kSleepBlockAudio,      "audio" },
        { kSleepBlockCamera,     "camera" },
        { kSleepBlockUsb,        "usb" },
        { kSleepBlockGpu,        "gpu" },
    };

    size_t pos = 0;
    bool first = true;
    for (size_t i = 0; i < (sizeof(kTokens) / sizeof(kTokens[0])); ++i) {
        if ((mask & kTokens[i].bit) != 0u) {
            if (!first) pos = iceland_sleep_diag_append_char(buf, cap, pos, ',');
            pos = iceland_sleep_diag_append_str(buf, cap, pos, kTokens[i].name);
            first = false;
        }
    }
    if (first) {
        pos = iceland_sleep_diag_append_str(buf, cap, pos, "none");
    }
    const size_t term = (pos < cap) ? pos : (cap - 1);
    buf[term] = '\0';
    return term;
}

static inline size_t iceland_sleep_diag_format_summary(const IcelandSleepDiagState *st, char *buf, size_t cap) {
    if (!buf || cap == 0) return 0;
    if (!st) {
        buf[0] = '\0';
        return 0;
    }
    char why[192];
    iceland_sleep_diag_format_why(st->blockers, why, sizeof(why));

    size_t pos = 0;
    pos = iceland_sleep_diag_append_str(buf, cap, pos, "ready=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->ready_state);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " entries=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->sleep_entries);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " wakes=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->wakes);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " veto=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->veto_count);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " cancel=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->will_not_sleep);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " off_fail=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->cpu_off_failures);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " spurious=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->spurious_wakes);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " last_ms=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->last_asleep_ms);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " total_ms=");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->total_asleep_ms);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, " wake=");
    pos = iceland_sleep_diag_append_str(buf, cap, pos,
                                        iceland_sleep_diag_wake_name(st->last_wake_reason, st->last_wake_source));
    pos = iceland_sleep_diag_append_str(buf, cap, pos, "(r");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->last_wake_reason);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, ",i");
    pos = iceland_sleep_diag_append_u64(buf, cap, pos, st->last_wake_intid);
    pos = iceland_sleep_diag_append_str(buf, cap, pos, ") why=");
    pos = iceland_sleep_diag_append_str(buf, cap, pos, why);

    const size_t term = (pos < cap) ? pos : (cap - 1);
    buf[term] = '\0';
    return term;
}
