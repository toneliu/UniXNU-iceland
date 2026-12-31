// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdio>
#include <cstring>
#include "IcelandSleepDiag.h"

static void test_initial_and_ready(void) {
    IcelandSleepDiagState st = {};
    iceland_sleep_diag_set_bit(&st.blockers, kSleepBlockNotReady, true);
    char why[64];
    iceland_sleep_diag_format_why(st.blockers, why, sizeof(why));
    assert(std::strcmp(why, "not-ready") == 0);

    iceland_sleep_diag_set_bit(&st.blockers, kSleepBlockNotReady, false);
    st.ready_state = 1u;
    iceland_sleep_diag_format_why(st.blockers, why, sizeof(why));
    assert(std::strcmp(why, "none") == 0);
}

static void test_multi_blockers_order(void) {
    uint32_t mask = 0u;
    iceland_sleep_diag_set_bit(&mask, kSleepBlockGpu, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockSuperVooc, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockDarkCharge, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockAudio, true);
    char why[128];
    iceland_sleep_diag_format_why(mask, why, sizeof(why));
    assert(std::strcmp(why, "supervooc,dark-charge,audio,gpu") == 0);

    iceland_sleep_diag_set_bit(&mask, kSleepBlockDarkCharge, false);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockAudio, false);
    iceland_sleep_diag_format_why(mask, why, sizeof(why));
    assert(std::strcmp(why, "supervooc,gpu") == 0);
}

static void test_zero_and_tiny_buffers(void) {
    char b1[1] = { 'X' };
    assert(iceland_sleep_diag_format_why(kSleepBlockSuperVooc, b1, 0) == 0);
    assert(b1[0] == 'X');
    assert(iceland_sleep_diag_format_why(kSleepBlockSuperVooc, b1, 1) == 0);
    assert(b1[0] == '\0');

    char b4[4];
    size_t n = iceland_sleep_diag_format_why(kSleepBlockSuperVooc, b4, sizeof(b4));
    assert(n == 3 && std::strcmp(b4, "sup") == 0);

    IcelandSleepDiagState st = {};
    char s4[4];
    n = iceland_sleep_diag_format_summary(&st, s4, sizeof(s4));
    assert(n == 3 && std::strcmp(s4, "rea") == 0);
    assert(iceland_sleep_diag_format_summary(nullptr, s4, sizeof(s4)) == 0);
    assert(s4[0] == '\0');
}

static void test_summary_and_wake_accounting(void) {
    IcelandSleepDiagState st = {};
    st.ready_state = 1u;
    st.sleep_entries = 5u;
    st.wakes = 4u;
    st.veto_count = 2u;
    st.will_not_sleep = 1u;
    st.cpu_off_failures = 1u;
    st.spurious_wakes = 3u;
    st.last_wake_reason = 1u;
    st.last_wake_source = 1;
    st.last_wake_intid = 778u;
    st.last_asleep_ms = 12345u;
    st.total_asleep_ms = 98765u;
    iceland_sleep_diag_set_bit(&st.blockers, kSleepBlockCpuOffFail, true);
    iceland_sleep_diag_set_bit(&st.blockers, kSleepBlockSpurious, true);

    char out[320];
    size_t n = iceland_sleep_diag_format_summary(&st, out, sizeof(out));
    assert(n == std::strlen(out));
    const char *want =
        "ready=1 entries=5 wakes=4 veto=2 cancel=1 off_fail=1 spurious=3 "
        "last_ms=12345 total_ms=98765 wake=power key(r1,i778) why=cpu-off-fail,spurious";
    assert(std::strcmp(out, want) == 0);
}

static void test_wake_names(void) {
    assert(std::strcmp(iceland_sleep_diag_wake_name(0, 3), "iceland cover open") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(0, 2), "pogo input") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(0, 1), "power key") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(1, 0), "wake source") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(2, 0), "timer") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(3, 0), "storm") == 0);
    assert(std::strcmp(iceland_sleep_diag_wake_name(9, 0), "none") == 0);
}

static void test_external_subsystems_set_clear(void) {
    uint32_t mask = 0u;
    iceland_sleep_diag_set_bit(&mask, kSleepBlockCamera, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockUsb, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockLidPending, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockPowerIrq, true);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockTlmmOff, true);
    char why[128];
    iceland_sleep_diag_format_why(mask, why, sizeof(why));
    assert(std::strcmp(why, "lid-pending,power-irq,tlmm-off,camera,usb") == 0);

    iceland_sleep_diag_set_bit(&mask, 0u, true); // no-op
    iceland_sleep_diag_set_bit(nullptr, kSleepBlockCamera, true); // no-op
    iceland_sleep_diag_set_bit(&mask, kSleepBlockCamera, false);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockUsb, false);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockLidPending, false);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockPowerIrq, false);
    iceland_sleep_diag_set_bit(&mask, kSleepBlockTlmmOff, false);
    iceland_sleep_diag_format_why(mask, why, sizeof(why));
    assert(std::strcmp(why, "none") == 0);
}

int main(void) {
    test_initial_and_ready();
    test_multi_blockers_order();
    test_zero_and_tiny_buffers();
    test_summary_and_wake_accounting();
    test_wake_names();
    test_external_subsystems_set_clear();
    std::printf("test_sleep_diag: ALL 6 SCENARIO GROUPS PASSED\n");
    return 0;
}
