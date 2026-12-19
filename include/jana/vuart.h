/**
 * @file vuart.h
 * @brief Interface do driver vUART 16550 (COM1) com espera limitada.
 * @req HLR-IPC-001, HLR-SYS-004
 * @llr LLR-VUART-001, LLR-VUART-002, LLR-VUART-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_VUART_H
#define JANA_VUART_H

#include "jana/types.h"

jana_status_t jana_vuart_init(void);
jana_status_t jana_vuart_putc(char ch);
bool jana_vuart_try_getc(char *out_ch);
jana_status_t jana_vuart_puts(const char *str);
jana_status_t jana_vuart_put_u32(uint32_t value);

#endif /* JANA_VUART_H */
