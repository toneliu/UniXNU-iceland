// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for IcelandGpuRecover.h: mock IO snapshot, warm/GMU recovery paths, rate limiting, and give-up.
#include "IcelandGpuRecover.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "test_gpu_recover line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

struct MockIo {
    bool fail_gx = false;
    std::vector<unsigned> pipes;
    static int gpu_rd(void *c, uint32_t dword, uint32_t *out) {
        auto *m = static_cast<MockIo *>(c);
        if (m->fail_gx) return -1;
        *out = 0xa8400000u | dword;
        return 0;
    }
    static int gmu_rd(void *, uint32_t dword, uint32_t *out) {
        *out = 0x90000000u | dword;
        return 0;
    }
    static int smmu_rd(void *, uint32_t off, uint32_t *out) {
        *out = 0x50000000u | off;
        return 0;
    }
    static int smmu_ctx_rd(void *, unsigned bank, uint32_t off, uint32_t *out) {
        *out = (bank << 16) | 0x40000000u | off;
        return 0;
    }
    static void set_pipe(void *c, unsigned p) { static_cast<MockIo *>(c)->pipes.push_back(p); }
    static uint32_t fence_word(void *, unsigned which) { return 100u + which; }
};

struct MockOps {
    int fail_step = 0;        // 1..10 injects failure on that step (first pass only unless fail_always)
    bool fail_always = false;
    int quiesce_calls[3]{};   // index by on = 0, 1, 2
    unsigned gmu_calls = 0;
    unsigned warm_runs = 0;
    uint32_t last_completed = 0;
    bool hit_fail = false;

    int check(int step) {
        if (fail_step == step && (fail_always || !hit_fail)) {
            hit_fail = true;
            return -1;
        }
        return 0;
    }
    static int quiesce(void *c, int on) {
        auto *m = static_cast<MockOps *>(c);
        if (on >= 0 && on <= 2) ++m->quiesce_calls[on];
        return on == 1 ? m->check(1) : 0;
    }
    static int gx_hold(void *c) { auto *m = static_cast<MockOps *>(c); ++m->warm_runs; return m->check(2); }
    static int halt(void *c) { return static_cast<MockOps *>(c)->check(3); }
    static int sw_reset(void *c) { return static_cast<MockOps *>(c)->check(4); }
    static int hw_init(void *c) { return static_cast<MockOps *>(c)->check(5); }
    static int ring_restart(void *c, uint32_t completed) {
        auto *m = static_cast<MockOps *>(c);
        m->last_completed = completed;
        return m->check(6);
    }
    static int cp_init(void *c) { return static_cast<MockOps *>(c)->check(7); }
    static int secure(void *c) { return static_cast<MockOps *>(c)->check(8); }
    static int post(void *c) { return static_cast<MockOps *>(c)->check(9); }
    static int gmu_restart(void *c) {
        auto *m = static_cast<MockOps *>(c);
        ++m->gmu_calls;
        return m->check(10);
    }
};

static igr_ops make_ops(MockOps *m, bool with_gmu = true) {
    return {
        m, MockOps::quiesce, MockOps::gx_hold, MockOps::halt, MockOps::sw_reset,
        MockOps::hw_init, MockOps::ring_restart, MockOps::cp_init, MockOps::secure,
        MockOps::post, with_gmu ? MockOps::gmu_restart : nullptr
    };
}

int main() {
    {   // Mode 0 and 1 never allow restart.
        igr_state st{};
        st.mode = IGR_RECOVER_OFF;
        CHECK(!igr_allowed(&st, &igr_limits_default, 10000000));
        st.mode = IGR_RECOVER_DUMP;
        CHECK(!igr_allowed(&st, &igr_limits_default, 10000000));
    }
    {   // Snapshot with GX on collects core, BR pipe (and restores pipe 0), GMU, SMMU, and fences.
        MockIo mio;
        igr_io io{&mio, MockIo::gpu_rd, MockIo::gmu_rd, MockIo::smmu_rd, MockIo::smmu_ctx_rd, MockIo::set_pipe, MockIo::fence_word};
        igr_dump d{};
        igr_collect(&io, &d, 1);
        CHECK(d.gx_on == 1);
        CHECK(d.rbbm_status == (0xa8400000u | IGR_RBBM_STATUS));
        CHECK(d.cp_sqe_status == (0xa8400000u | IGR_CP_SQE_STATUS_PIPE));
        CHECK(d.gmu_pwr_clk == (0x90000000u | 0x1f7e8u));
        CHECK(d.smmu_gfsr == (0x50000000u | 0x48u));
        CHECK(d.smmu_gmu_fsr == (0x40010000u | 0x58u));
        CHECK(d.fence_word == 100u && d.bv_fence_word == 101u && d.submitted == 102u);
        CHECK(mio.pipes.size() == 2 && mio.pipes[0] == 1 && mio.pipes[1] == 0);
    }
    {   // Snapshot with GX off leaves GX regs 0 and skips pipe switching; failed GX read records 0xffffffff.
        MockIo mio;
        mio.fail_gx = true;
        igr_io io{&mio, MockIo::gpu_rd, MockIo::gmu_rd, MockIo::smmu_rd, MockIo::smmu_ctx_rd, MockIo::set_pipe, MockIo::fence_word};
        igr_dump d{};
        igr_collect(&io, &d, 0);
        CHECK(d.gx_on == 0 && d.rbbm_status == 0 && mio.pipes.empty());
        igr_collect(&io, &d, 1);
        CHECK(d.gx_on == 1 && d.rbbm_status == 0xffffffffu && !igr_stalled_not_hung(&d));
        d.rbbm_misc = IGR_RBBM_MISC_STALL;
        CHECK(igr_stalled_not_hung(&d));
    }
    {   // Warm reset success path (path = 1).
        MockOps m;
        igr_ops ops = make_ops(&m);
        igr_state st{};
        st.mode = IGR_RECOVER_WARM;
        CHECK(igr_allowed(&st, &igr_limits_default, 5000000));
        CHECK(igr_restart(&ops, &st, 42u, 5000000) == 0);
        CHECK(st.done == 1 && st.failed == 0 && st.last_path == 1 && st.last_step == 0);
        CHECK(m.last_completed == 42u && m.quiesce_calls[1] == 1 && m.quiesce_calls[0] == 1 && m.gmu_calls == 0);
    }
    {   // Warm fail in mode 3 triggers one GMU restart and succeeds on retry (path = 3).
        MockOps m;
        m.fail_step = 3;  // halt fails first pass, succeeds after GMU bounce
        igr_ops ops = make_ops(&m);
        igr_state st{};
        st.mode = IGR_RECOVER_GMU;
        CHECK(igr_restart(&ops, &st, 99u, 5000000) == 0);
        CHECK(st.done == 1 && st.failed == 0 && st.last_path == 3 && m.gmu_calls == 1 && m.warm_runs == 2);
    }
    {   // Warm fail in mode 2 (or mode 3 without gmu_restart) fails once, gives up on second failure.
        MockOps m;
        m.fail_step = 4;
        m.fail_always = true;
        igr_ops ops = make_ops(&m, false);
        igr_state st{};
        st.mode = IGR_RECOVER_GMU;
        CHECK(igr_restart(&ops, &st, 1u, 1000000) == 4);
        CHECK(st.failed == 1 && st.given_up == 0 && m.quiesce_calls[2] == 1);
        CHECK(igr_restart(&ops, &st, 2u, 3000000) == 4);
        CHECK(st.failed == 2 && st.given_up == 1 && !igr_allowed(&st, &igr_limits_default, 99000000));
    }
    {   // Rate limits: min_gap_ms (1 s) and per_minute (5) enforced.
        MockOps m;
        igr_ops ops = make_ops(&m);
        igr_state st{};
        st.mode = IGR_RECOVER_WARM;
        uint64_t t = 10000000;
        CHECK(igr_allowed(&st, &igr_limits_default, t));
        CHECK(igr_restart(&ops, &st, 1u, t) == 0);
        CHECK(!igr_allowed(&st, &igr_limits_default, t + 500000));  // too soon
        CHECK(st.refused == 1);
        for (int i = 0; i < 4; ++i) {
            t += 2000000;
            CHECK(igr_allowed(&st, &igr_limits_default, t));
            CHECK(igr_restart(&ops, &st, uint32_t(i + 2), t) == 0);
        }
        t += 2000000;
        CHECK(!igr_allowed(&st, &igr_limits_default, t));  // 6th in same minute
        CHECK(st.refused == 2);
        t += 61000000;
        CHECK(igr_allowed(&st, &igr_limits_default, t));   // new minute window
    }
    std::puts("PASS test_gpu_recover (7 scenarios verified)");
    return 0;
}
