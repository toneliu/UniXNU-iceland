// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional adsp=3: discover the ADSP's QMI SSC (0x190) service via QRTR.
// Optional ALS only. No FastRPC attach, service advertisements or panel writes.
// All callbacks are serialized by the ADSP worker.
#pragma once
#include "QcomQrtr.h"
#include "ShengAdsp.h"
#include "IcelandAls.h"

struct IcelandSscDiscovery {
    static constexpr uint32_t service = 0x190u;
    QcomQrtr router;
    ShengAdspChannel *channel;
    bool online;
    unsigned messages;
    bool light;
    IcelandAls als;

    static int send(void *context, const uint8_t *packet, uint32_t length) {
        auto *self = static_cast<IcelandSscDiscovery *>(context);
        return sheng_adsp_send(self->channel, packet, length);
    }
    static void state(void *context, int up) {
        auto *self = static_cast<IcelandSscDiscovery *>(context);
        self->online = false;
        self->als = {};
        if (self->light) iceland_als_invalidate();
        qcom_qrtr_init(&self->router, 1, send, self);
        if (up) qcom_qrtr_start(&self->router);
        if (self->messages < 16) {
            ++self->messages;
            IOLog("iceland-ssc: IPCRTR up=%d hello_sent=%u\n", up, (unsigned)self->router.hello_sent);
        }
    }
    static void receive(void *context, const uint8_t *packet, uint32_t length) {
        auto *self = static_cast<IcelandSscDiscovery *>(context);
        auto &q = self->router;
        const bool hello = q.hello_received;
        if (qcom_qrtr_receive(&q, packet, length)) return;
        const int index = qcom_qrtr_find_remote(&q, service);
        const bool now = q.hello_received && index >= 0 && q.remote[index].node == q.remote_node;
        if (self->messages < 16 && (now != self->online || hello != (bool)q.hello_received)) {
            ++self->messages;
            IOLog("iceland-ssc: hello=%u services=%u ssc=%u bad=%u refused=%u\n",
                  (unsigned)q.hello_received, q.remote_count, (unsigned)now, q.rx_bad, q.tx_refused);
        }
        if (self->light) {
            auto &als = self->als;
            if (!now) {
                if (self->online) iceland_als_invalidate();
                als = {};
            } else if (!self->online || als.server != q.remote[index].port) {
                iceland_als_invalidate();
                als = {};
                als.server = q.remote[index].port;
                bool ok = als.request(q,true);
                IOLog("iceland-als: lookup queued=%u\n",unsigned(ok));
            } else als.receive(q,packet,length);
        }
        self->online = now;
    }
    void start() {
        const ShengAdspClient client = {state, receive};
        channel = sheng_adsp_channel("IPCRTR", 1024u, 8u, 0, &client, this);
        IOLog("iceland-ssc: discovery registered=%u\n", channel ? 1u : 0u);
    }
};
