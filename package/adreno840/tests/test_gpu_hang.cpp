// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for IcelandGpuHang.h (ported from juniorWee/y700-gen5-macos experiments/gpuhang-tests/test_rule.cpp).
#include "IcelandGpuHang.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "test_gpu_hang line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static const uint32_t kWorking = IGH_STATUS_WORKING | (1u << 23) | (1u << 2);
static const uint32_t kCpOnly  = (1u << 23) | (1u << 2);

struct Gpu {
    igh_state s{};
    uint64_t now = 5000000;
    uint32_t cp[IGH_CP_WORDS]{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    igh_verdict look(uint32_t fence, uint32_t status, bool move = false, uint64_t step = 500000) {
        now += step;
        if (move) ++cp[4];
        return igh_look(&s, now, fence, cp, status);
    }
};

int main() {
    {   // An 8 s compute dispatch: CP stands still, RBBM_STATUS bit 22 says working.
        Gpu g;
        for (int i = 0; i < 17; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.s.old_rule && g.s.working == 17 && g.s.looks == 17);
        CHECK(g.look(8, kWorking) == IGH_GO_ON && !g.s.old_rule && g.s.looks == 1);
    }
    {   // Infinite working shader: 30 s after first look.
        Gpu g;
        int looks = 0;
        igh_verdict v;
        while ((v = g.look(7, kWorking)) == IGH_GO_ON) ++looks;
        CHECK(v == IGH_HUNG_WORKING && looks == 60 && g.s.now_us - g.s.armed_us == 30000000);
    }
    {   // Custom working_us cap (10 s via iceland-gpuhang-long=10).
        Gpu g;
        g.s.working_us = 10000000;
        int looks = 0;
        igh_verdict v;
        while ((v = g.look(7, kWorking)) == IGH_GO_ON) ++looks;
        CHECK(v == IGH_HUNG_WORKING && looks == 20 && g.s.now_us - g.s.armed_us == 10000000);
        CHECK(g.s.working_us == 10000000);
        Gpu h;
        for (int i = 0; i < 24; ++i) CHECK(h.look(7, kWorking) == IGH_GO_ON);
        CHECK(h.look(8, kWorking) == IGH_GO_ON && h.s.looks == 1);
    }
    {   // Exact boundary at 29.5 s vs 30.0 s.
        Gpu g;
        for (int i = 0; i < 59; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_HUNG_WORKING);
    }
    {   // Exact boundary at 9.5 s vs 10.0 s.
        Gpu g;
        g.s.working_us = 10000000;
        for (int i = 0; i < 19; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_HUNG_WORKING);
    }
    {   // Preserves working_us across recovery rest.
        Gpu g;
        g.s.working_us = 10000000;
        for (int i = 0; i < 20; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_HUNG_WORKING);
        igh_rest(&g.s);
        CHECK(g.s.working_us == 10000000);
        for (int i = 0; i < 20; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kWorking) == IGH_HUNG_WORKING);
        CHECK(g.s.working_us == 10000000);
    }
    {   // Stuck CP with nothing behind it working: second look triggers idle hang.
        Gpu g;
        CHECK(g.look(7, kCpOnly) == IGH_GO_ON);
        CHECK(g.look(7, kCpOnly) == IGH_HUNG_IDLE);
    }
    {   // Jitter slightly under 500 ms counts; burst 1 ms apart does not.
        Gpu g;
        CHECK(g.look(7, kCpOnly) == IGH_GO_ON && g.look(7, kCpOnly, false, 420000) == IGH_HUNG_IDLE);
        Gpu h;
        CHECK(h.look(7, kCpOnly) == IGH_GO_ON && h.look(7, kCpOnly, false, 1000) == IGH_GO_ON && h.look(7, kCpOnly) == IGH_HUNG_IDLE);
    }
    {   // Alternating working/idle samples never trigger false hang.
        Gpu g;
        for (int i = 0; i < 6; ++i) {
            CHECK(g.look(7, kWorking) == IGH_GO_ON);
            CHECK(g.look(7, kCpOnly) == IGH_GO_ON);
        }
    }
    {   // Works 3 s then stops: caught after two idle looks.
        Gpu g;
        for (int i = 0; i < 6; ++i) CHECK(g.look(7, kWorking) == IGH_GO_ON);
        CHECK(g.look(7, kCpOnly) == IGH_GO_ON);
        CHECK(g.look(7, kCpOnly) == IGH_HUNG_IDLE);
    }
    {   // CP moving while working: 3 progress retries + 30 s cap.
        Gpu g;
        int looks = 0;
        igh_verdict v;
        while ((v = g.look(7, kWorking, true)) == IGH_GO_ON) ++looks;
        CHECK(v == IGH_HUNG_WORKING && looks == 63);
    }
    {   // CP moving while idle: 3 progress retries then idle hang.
        Gpu g;
        int looks = 0;
        while (g.look(7, kCpOnly, true) == IGH_GO_ON) ++looks;
        CHECK(looks == 4);
    }
    {   // Long rest between jobs does not trigger hang on the next job.
        Gpu g;
        CHECK(g.look(7, kWorking) == IGH_GO_ON);
        igh_rest(&g.s);
        CHECK(g.look(7, kWorking, false, 3600000000ull) == IGH_GO_ON && g.s.looks == 1);
        CHECK(g.look(7, kWorking) == IGH_GO_ON);
    }
    {   // Zero clock fallback advances by IGH_PERIOD_US per look.
        igh_state s{};
        uint32_t cp[IGH_CP_WORDS]{};
        int looks = 0;
        while (igh_look(&s, 0, 7, cp, kWorking) == IGH_GO_ON) ++looks;
        CHECK(looks == 60);
    }
    std::puts("PASS test_gpu_hang (14 scenarios verified)");
    return 0;
}
