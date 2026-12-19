/**
 * @file vuart.c
 * @brief Driver vUART 16550 (COM1 0x3F8) com espera limitada (bounded polling).
 * @req HLR-SYS-004, HLR-IPC-001, HLR-SAFE-001
 * @llr LLR-VUART-001, LLR-VUART-002, LLR-VUART-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/vuart.h"
#include "io.h"

#define JANA_COM1_BASE           0x03F8U
#define JANA_UART_REG_DATA       0U
#define JANA_UART_REG_IER        1U
#define JANA_UART_REG_FCR        2U
#define JANA_UART_REG_LCR        3U
#define JANA_UART_REG_MCR        4U
#define JANA_UART_REG_LSR        5U
#define JANA_UART_LSR_DR         0x01U
#define JANA_UART_LSR_THRE       0x20U
#define JANA_UART_LCR_DLAB       0x80U
#define JANA_UART_LCR_8N1        0x03U
#define JANA_UART_FCR_ENABLE_14B 0xC7U
#define JANA_UART_MCR_DTR_RTS_OUT2 0x0BU
#define JANA_VUART_TX_MAX_SPINS  100000U
#define JANA_VUART_PUTS_MAX_LEN  4096U
#define JANA_U32_MAX_DIGITS      11U

jana_status_t jana_vuart_init(void)
{
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_IER), 0x00U);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_LCR), JANA_UART_LCR_DLAB);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_DATA), 0x01U);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_IER), 0x00U);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_LCR), JANA_UART_LCR_8N1);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_FCR), JANA_UART_FCR_ENABLE_14B);
    jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_MCR), JANA_UART_MCR_DTR_RTS_OUT2);
    return JANA_OK;
}

jana_status_t jana_vuart_putc(char ch)
{
    uint32_t spin = 0U;

    for (spin = 0U; spin < JANA_VUART_TX_MAX_SPINS; spin++) {
        uint8_t lsr = jana_inb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_LSR));
        if ((lsr & JANA_UART_LSR_THRE) != 0U) {
            jana_outb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_DATA), (uint8_t)ch);
            return JANA_OK;
        }
    }

    return JANA_ERR_TIMEOUT;
}

bool jana_vuart_try_getc(char *out_ch)
{
    uint8_t lsr = 0U;

    if (out_ch == NULL) {
        return false;
    }

    lsr = jana_inb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_LSR));
    if ((lsr & JANA_UART_LSR_DR) != 0U) {
        *out_ch = (char)jana_inb((uint16_t)(JANA_COM1_BASE + JANA_UART_REG_DATA));
        return true;
    }

    return false;
}

jana_status_t jana_vuart_puts(const char *str)
{
    uint32_t idx = 0U;

    if (str == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    for (idx = 0U; idx < JANA_VUART_PUTS_MAX_LEN; idx++) {
        char ch = str[idx];
        jana_status_t st = JANA_OK;

        if (ch == '\0') {
            return JANA_OK;
        }

        if (ch == '\n') {
            st = jana_vuart_putc('\r');
            if (st != JANA_OK) {
                return st;
            }
        }

        st = jana_vuart_putc(ch);
        if (st != JANA_OK) {
            return st;
        }
    }

    return JANA_OK;
}

jana_status_t jana_vuart_put_u32(uint32_t value)
{
    static const char dec_digits[10] = {
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'
    };
    char digits[JANA_U32_MAX_DIGITS + 1U];
    uint32_t len = 0U;
    uint32_t v = value;

    if (v == 0U) {
        return jana_vuart_putc('0');
    }

    while ((v > 0U) && (len < JANA_U32_MAX_DIGITS)) {
        uint32_t rem = v % 10U;
        digits[len] = dec_digits[rem];
        len += 1U;
        v /= 10U;
    }

    while (len > 0U) {
        jana_status_t st = JANA_OK;
        len -= 1U;
        st = jana_vuart_putc(digits[len]);
        if (st != JANA_OK) {
            return st;
        }
    }

    return JANA_OK;
}
