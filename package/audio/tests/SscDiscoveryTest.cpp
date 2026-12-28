// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only test of the OPD2513 SSC discovery channel.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#define IOLog printf
#include "IcelandSscDiscovery.h"
extern "C" void iceland_als_sample(uint32_t){assert(false);}
static unsigned invalidations;
extern "C" void iceland_als_invalidate(void){++invalidations;}
struct ShengAdspChannel {};
static ShengAdspChannel link;
static ShengAdspClient callbacks;
static void *ctx;
static int sent, requests;
static bool refuse;
ShengAdspChannel *sheng_adsp_channel(const char *name, uint32_t size, uint32_t count, int init,
                                     const ShengAdspClient *client, void *context) {
    assert(!strcmp(name,"IPCRTR") && size==1024 && count==8 && !init);
    callbacks=*client; ctx=context;
    return &link;
}
int sheng_adsp_send(ShengAdspChannel *c,const void *data, uint32_t length) {
    assert(c==&link && length>=32);
    auto *p=static_cast<const uint8_t *>(data);
    if (p[4]==QCOM_QRTR_HELLO) {
        assert(length==52 && p[32]==QCOM_QRTR_HELLO);
        ++sent;
    } else {
        assert(p[4]==QCOM_QRTR_DATA);
        ++requests;
    }
    return refuse ? -1 : 0;
}
static void control(uint32_t type,uint32_t service=0,uint32_t node=2, unsigned length=52) {
    uint32_t p[]={1,type,2,0xfffffffe,0,20,1,0xfffffffe,type,service,1,node,43};
    callbacks.receive(ctx,reinterpret_cast<const uint8_t *>(p),length);
}
int main() {
    IcelandSscDiscovery s{};
    s.start();
    callbacks.state(ctx,1);
    assert(sent==1 && !s.online);
    control(QCOM_QRTR_HELLO);
    assert(s.router.hello_received && !s.online);
    for (unsigned n=0;n<52;n++) control(QCOM_QRTR_NEW_SERVER,0x190,2,n);
    assert(s.router.rx_bad==52 && !s.online);
    control(QCOM_QRTR_NEW_SERVER,0x2b);
    assert(!s.online);
    control(QCOM_QRTR_NEW_SERVER,0x190,7);
    assert(!s.online);
    control(QCOM_QRTR_DEL_SERVER,0x190,7);
    control(QCOM_QRTR_NEW_SERVER,0x190);
    assert(s.online && s.router.remote_count==1);
    control(QCOM_QRTR_DEL_SERVER,0x190);
    assert(!s.online);
    control(QCOM_QRTR_NEW_SERVER,0x190);
    control(QCOM_QRTR_BYE);
    assert(!s.online && !s.router.remote_count);
    callbacks.state(ctx,0);
    refuse=true;
    callbacks.state(ctx,1);
    assert(sent==2 && s.router.tx_refused==1);
    refuse=false;
    control(QCOM_QRTR_HELLO);
    control(QCOM_QRTR_NEW_SERVER,0x190);
    assert(s.online && sent==3);
    callbacks.state(ctx,0);
    assert(!s.online && !s.router.hello_received && !s.router.remote_count);
    assert(!invalidations && !requests);
    s.light = true;
    callbacks.state(ctx,1);
    assert(invalidations==1);
    control(QCOM_QRTR_HELLO);
    control(QCOM_QRTR_NEW_SERVER,0x190);
    assert(s.online && requests==1 && invalidations==2);
    control(QCOM_QRTR_DEL_SERVER,0x190);
    assert(!s.online && invalidations==3);
    control(QCOM_QRTR_NEW_SERVER,0x190);
    assert(s.online && requests==2 && invalidations==4);
    callbacks.state(ctx,0);
    assert(!s.online && invalidations==5);
    puts("PASS: QRTR discovery, 52 truncations, different service/node, withdrawal, link reset, busy send and recovery");
}
