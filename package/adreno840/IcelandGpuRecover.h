// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno 840 (SM8850P / gen8_2_1, OPD2513 / iceland) GPU fault snapshot and warm recovery state machine.
//
// Ported from juniorWee/y700-gen5-macos (BaldurGpuRecover.h, BSD-2-Clause-Patent,
// commit 4bce9d2bb7a8fc760a65a0ba8e460fb9d6468d8b). Reset sequence follows
// mzakamin-hub/UniXNU-iceland hakios_iceland_gpu.c restart_core / core_halt / core_again
// (BSD-2-Clause-Patent; ~21 ms warm restarts on Adreno 840 without SoC reset).
//
// Boot argument:
//   iceland-gpurecover=0  (default / absent): disabled; hang thread behaves identically to upstream.
//   iceland-gpurecover=1  snapshot A8XX/GMU/SMMU registers to kernel log and give up (no reset).
//   iceland-gpurecover=2  snapshot + warm reset (SQE halt, GBIF halt, RBBM_SW_RESET_CMD, hw_init,
//                         ring restart, CP_ME_INIT, secure mode, post/HWCG/IRQs).
//   iceland-gpurecover=3  same as 2, plus one optional GMU restart fallback if ops->gmu_restart is provided.
//
// Header only and free of IOKit: host tests (package/adreno840/tests/test_gpu_recover.cpp) drive this directly.
#ifndef ICELAND_GPU_RECOVER_H
#define ICELAND_GPU_RECOVER_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum igr_mode {
    IGR_RECOVER_OFF = 0,
    IGR_RECOVER_DUMP = 1,
    IGR_RECOVER_WARM = 2,
    IGR_RECOVER_GMU = 3
};

// Pre-reset snapshot of A8XX core, GMU, and SMMU registers. 0xffffffff indicates a failed GX read.
struct igr_dump {
    uint32_t rbbm_status, rbbm_status1, rbbm_gfx_status, rbbm_misc, rbbm_int0;
    uint32_t cp_global, cp_pipe, cp_hw_fault, cp_protect, cp_sqe_status, cp_sqe_cntl;
    uint32_t rptr, wptr, rb_base_lo, rb_base_hi, ib1_lo, ib1_hi, ib1_size, ib2_lo, ib2_hi, ib2_size;
    uint32_t gmu_pwr_clk, gmu_rpmh, gmu_fw_init, gmu_hfi, gmu_ao_status, gmu_cx_busy, gmu_cx_busy2;
    uint32_t gmu_fence_ctrl, gmu_fence_status;
    uint32_t gmu_tick0, gmu_tick1;
    uint32_t smmu_gfsr, smmu_fsr, smmu_far_lo, smmu_far_hi, smmu_fsynr0, smmu_gmu_fsr;
    uint32_t fence_word, bv_fence_word, submitted;
    int gx_on;
};

// A8XX register dwords (Mesa a6xx.xml variants="A8XX-", MIT).
enum {
    IGR_RBBM_STATUS = 0x012, IGR_RBBM_STATUS1 = 0x013, IGR_RBBM_GFX_STATUS = 0x015, IGR_RBBM_MISC_STATUS = 0x01e,
    IGR_RBBM_INT_0_STATUS = 0x06a, IGR_RBBM_SW_RESET_CMD = 0x073,
    IGR_CP_RB_BASE = 0x800, IGR_CP_RB_RPTR = 0x806, IGR_CP_RB_WPTR = 0x807, IGR_CP_SQE_CNTL = 0x815,
    IGR_CP_IB1_BASE = 0x900, IGR_CP_IB1_REM_SIZE = 0x902, IGR_CP_IB2_BASE = 0x903, IGR_CP_IB2_REM_SIZE = 0x905,
    IGR_CP_PROTECT_STATUS_PIPE = 0x84f, IGR_CP_HW_FAULT_STATUS_PIPE = 0x8b3,
    IGR_CP_INTERRUPT_STATUS_GLOBAL = 0x8b5, IGR_CP_INTERRUPT_STATUS_PIPE = 0x8b7, IGR_CP_SQE_STATUS_PIPE = 0x8bb,
    IGR_RBBM_MISC_STALL = 1u << 0,
    IGR_RBBM_INT_HANG = 1u << 23
};

struct igr_io {
    void *cookie;
    int (*gpu_read32)(void *cookie, uint32_t dword, uint32_t *out);
    int (*gmu_read32)(void *cookie, uint32_t dword, uint32_t *out);
    int (*smmu_read32)(void *cookie, uint32_t byte_offset, uint32_t *out);
    int (*smmu_ctx_read32)(void *cookie, unsigned bank, uint32_t byte_offset, uint32_t *out);
    void (*pipe)(void *cookie, unsigned pipe);
    uint32_t (*fence_word)(void *cookie, unsigned which);
};

// Recovery callbacks; each returns 0 on success. Must not acquire NativeAdrenoPublish's lock.
struct igr_ops {
    void *cookie;
    // on=1 quiesce, on=0 resume after success, on=2 resume thermal/DCVS watch with GPU IRQs masked.
    int (*quiesce)(void *cookie, int on);
    int (*gx_hold)(void *cookie);
    int (*halt)(void *cookie);
    int (*sw_reset)(void *cookie);
    int (*hw_init)(void *cookie);
    int (*ring_restart)(void *cookie, uint32_t completed);
    int (*cp_init)(void *cookie);
    int (*secure)(void *cookie);
    int (*post)(void *cookie);
    int (*gmu_restart)(void *cookie);
};

struct igr_limits {
    unsigned min_gap_ms;
    unsigned per_minute;
    unsigned per_boot;
};

static const struct igr_limits igr_limits_default = {1000u, 5u, 32u};

struct igr_state {
    unsigned mode;
    unsigned attempts, done, failed, refused;
    unsigned in_minute;
    uint64_t last_us, minute_us;
    unsigned last_step, last_path;     // 1 = warm, 3 = after GMU restart
    int given_up;
};

static inline int igr_allowed(struct igr_state *st, const struct igr_limits *lim, uint64_t now_us) {
    if (st->given_up || st->mode < IGR_RECOVER_WARM) return 0;
    if (st->attempts >= lim->per_boot) { st->given_up = 1; ++st->refused; return 0; }
    if (st->last_us && now_us >= st->last_us &&
        now_us - st->last_us < (uint64_t)lim->min_gap_ms * 1000ull) {
        ++st->refused;
        return 0;
    }
    if (!st->minute_us || now_us < st->minute_us || now_us - st->minute_us >= 60ull * 1000ull * 1000ull) {
        st->minute_us = now_us;
        st->in_minute = 0;
    }
    if (st->in_minute >= lim->per_minute) { ++st->refused; return 0; }
    return 1;
}

static inline void igr_collect(const struct igr_io *io, struct igr_dump *d, int gx_on) {
    unsigned i;
    uint32_t v = 0;
    for (i = 0; i < sizeof *d; ++i) ((unsigned char *)d)[i] = 0;
    d->gx_on = gx_on;
    if (io->gmu_read32) {
        io->gmu_read32(io->cookie, 0x1f7e8, &d->gmu_pwr_clk);
        io->gmu_read32(io->cookie, 0x1f7e9, &d->gmu_rpmh);
        io->gmu_read32(io->cookie, 0x1f81c, &d->gmu_fw_init);
        io->gmu_read32(io->cookie, 0x1f980, &d->gmu_hfi);
        io->gmu_read32(io->cookie, 0x23b05, &d->gmu_ao_status);
        io->gmu_read32(io->cookie, 0x23b0c, &d->gmu_cx_busy);
        io->gmu_read32(io->cookie, 0x23b0d, &d->gmu_cx_busy2);
        io->gmu_read32(io->cookie, 0x23b10, &d->gmu_fence_ctrl);
        io->gmu_read32(io->cookie, 0x23b13, &d->gmu_fence_status);
        io->gmu_read32(io->cookie, 0x1f840, &d->gmu_tick0);
        io->gmu_read32(io->cookie, 0x1f840, &d->gmu_tick1);
    }
    if (io->fence_word) {
        d->fence_word = io->fence_word(io->cookie, 0);
        d->bv_fence_word = io->fence_word(io->cookie, 1);
        d->submitted = io->fence_word(io->cookie, 2);
    }
    if (io->smmu_read32) io->smmu_read32(io->cookie, 0x48, &d->smmu_gfsr);
    if (io->smmu_ctx_read32) {
        io->smmu_ctx_read32(io->cookie, 0, 0x58, &d->smmu_fsr);
        io->smmu_ctx_read32(io->cookie, 0, 0x60, &d->smmu_far_lo);
        io->smmu_ctx_read32(io->cookie, 0, 0x64, &d->smmu_far_hi);
        io->smmu_ctx_read32(io->cookie, 0, 0x68, &d->smmu_fsynr0);
        io->smmu_ctx_read32(io->cookie, 1, 0x58, &d->smmu_gmu_fsr);
    }
    if (!gx_on || !io->gpu_read32) return;
#define IGR_GX(field, reg) do { \
        v = 0xffffffffu; \
        d->field = !io->gpu_read32(io->cookie, (reg), &v) ? v : 0xffffffffu; \
    } while (0)
    IGR_GX(rbbm_status, IGR_RBBM_STATUS);
    IGR_GX(rbbm_status1, IGR_RBBM_STATUS1);
    IGR_GX(rbbm_gfx_status, IGR_RBBM_GFX_STATUS);
    IGR_GX(rbbm_misc, IGR_RBBM_MISC_STATUS);
    IGR_GX(rbbm_int0, IGR_RBBM_INT_0_STATUS);
    IGR_GX(cp_global, IGR_CP_INTERRUPT_STATUS_GLOBAL);
    IGR_GX(cp_sqe_cntl, IGR_CP_SQE_CNTL);
    IGR_GX(rptr, IGR_CP_RB_RPTR);
    IGR_GX(wptr, IGR_CP_RB_WPTR);
    IGR_GX(rb_base_lo, IGR_CP_RB_BASE);
    IGR_GX(rb_base_hi, IGR_CP_RB_BASE + 1);
    if (io->pipe) io->pipe(io->cookie, 1);  // BR
    IGR_GX(cp_pipe, IGR_CP_INTERRUPT_STATUS_PIPE);
    IGR_GX(cp_hw_fault, IGR_CP_HW_FAULT_STATUS_PIPE);
    IGR_GX(cp_protect, IGR_CP_PROTECT_STATUS_PIPE);
    IGR_GX(cp_sqe_status, IGR_CP_SQE_STATUS_PIPE);
    IGR_GX(ib1_lo, IGR_CP_IB1_BASE);
    IGR_GX(ib1_hi, IGR_CP_IB1_BASE + 1);
    IGR_GX(ib1_size, IGR_CP_IB1_REM_SIZE);
    IGR_GX(ib2_lo, IGR_CP_IB2_BASE);
    IGR_GX(ib2_hi, IGR_CP_IB2_BASE + 1);
    IGR_GX(ib2_size, IGR_CP_IB2_REM_SIZE);
    if (io->pipe) io->pipe(io->cookie, 0);
#undef IGR_GX
}

static inline int igr_stalled_not_hung(const struct igr_dump *d) {
    return d->gx_on && (d->rbbm_misc & IGR_RBBM_MISC_STALL) && d->rbbm_misc != 0xffffffffu;
}

// Returns 0 on success, else the failing step:
//   1 quiesce  2 gx_hold  3 halt  4 sw_reset  5 hw_init  6 ring  7 cp_init  8 secure  9 post  10 gmu_restart
static inline unsigned igr_restart(const struct igr_ops *ops, struct igr_state *st, uint32_t completed,
                                   uint64_t now_us) {
    unsigned step = 0;
    int second = 0;
    if (!st->minute_us || now_us < st->minute_us || now_us - st->minute_us >= 60ull * 1000ull * 1000ull) {
        st->minute_us = now_us;
        st->in_minute = 0;
    }
    ++st->attempts;
    ++st->in_minute;
    st->last_us = now_us;
    if (!ops->quiesce || ops->quiesce(ops->cookie, 1)) { st->last_step = 1; ++st->failed; return 1; }
    for (;;) {
        step = 0;
        if (!ops->gx_hold || ops->gx_hold(ops->cookie)) step = 2;
        else if (!ops->halt || ops->halt(ops->cookie)) step = 3;
        else if (!ops->sw_reset || ops->sw_reset(ops->cookie)) step = 4;
        else if (!ops->hw_init || ops->hw_init(ops->cookie)) step = 5;
        else if (!ops->ring_restart || ops->ring_restart(ops->cookie, completed)) step = 6;
        else if (!ops->cp_init || ops->cp_init(ops->cookie)) step = 7;
        else if (!ops->secure || ops->secure(ops->cookie)) step = 8;
        else if (ops->post && ops->post(ops->cookie)) step = 9;
        st->last_path = second ? 3 : 1;
        if (!step) break;
        if (second || st->mode < IGR_RECOVER_GMU || !ops->gmu_restart) break;
        second = 1;
        if (ops->gmu_restart(ops->cookie)) { step = 10; break; }
    }
    st->last_step = step;
    if (step) {
        ++st->failed;
        if (st->failed >= 2) st->given_up = 1;
        (void)ops->quiesce(ops->cookie, 2);
        return step;
    }
    ++st->done;
    if (ops->quiesce(ops->cookie, 0)) { st->last_step = 1; ++st->failed; return 1; }
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif
