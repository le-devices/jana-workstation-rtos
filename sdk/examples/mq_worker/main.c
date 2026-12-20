/**
 * @file main.c
 * @brief Exemplo SDK Ring 3: Produtor/Consumidor determinístico sobre fila mq estática zero-heap.
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_MQW_TAG_PREFIX 0x4D51570000000000ULL /* "MQW" */
#define JANA_MQW_BYTE_MASK  0xFFU
#define JANA_MQW_MSG_PRIO   3U

int jana_app_main(void)
{
    static jana_rt_mq_t g_mq;
    static uint8_t g_tx[8];
    static uint8_t g_rx[8];
    uint32_t seq = 0U;

    (void)jana_rt_mq_init(&g_mq);
    for (;;) {
        uint32_t rx_len = 0U;
        uint32_t rx_prio = 0U;
        uint32_t i = 0U;
        uint32_t cksum = 0U;

        seq += 1U;
        for (i = 0U; i < 8U; i++) {
            g_tx[i] = (uint8_t)((seq + i) & JANA_MQW_BYTE_MASK);
        }
        (void)jana_rt_mq_send(&g_mq, g_tx, 8U, JANA_MQW_MSG_PRIO);
        if (jana_rt_mq_receive(&g_mq, g_rx, 8U, &rx_len, &rx_prio) == JANA_RT_OK) {
            for (i = 0U; i < rx_len; i++) {
                cksum += (uint32_t)g_rx[i];
            }
            cksum = (cksum << 8U) | (rx_prio & JANA_MQW_BYTE_MASK);
        }
        (void)jana_sys_heartbeat(JANA_MQW_TAG_PREFIX | (uint64_t)cksum);
        jana_sys_yield();
    }
}
