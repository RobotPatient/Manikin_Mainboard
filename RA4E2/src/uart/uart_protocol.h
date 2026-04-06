#ifndef UART_PROTOCOL_H
#define UART_PROTOCOL_H

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* ------------------------------------------------------------------ */
/* Frame size — must be >= ISOTP_LISTENER_MAX_PAYLOAD + overhead       */
/* ------------------------------------------------------------------ */

#define UART_PROTOCOL_MAX_PAYLOAD   96

/* ------------------------------------------------------------------ */
/* Command IDs  (host → board)                                         */
/* ------------------------------------------------------------------ */

#define CMD_LISTEN        0x01
#define CMD_UNLISTEN      0x02
#define CMD_SEND          0x03
#define CMD_LIST          0x04
#define CMD_STATE         0x05
#define CMD_TEST_RAW      0x06

/* ------------------------------------------------------------------ */
/* Response IDs (board → host)                                         */
/* ------------------------------------------------------------------ */

#define RSP_OK            0x80
#define RSP_ERR           0x81
#define RSP_LIST          0x82
#define RSP_STATE         0x83
#define RSP_CAN_RX        0x84
#define RSP_TEST_RAW      0x85

/* ------------------------------------------------------------------ */
/* Command callback — called by uart_protocol when a frame arrives     */
/* ------------------------------------------------------------------ */

typedef void (*uart_protocol_cmd_cb_t)(uint8_t cmd,
                                       const uint8_t *payload,
                                       size_t len);

/* ------------------------------------------------------------------ */
/* API                                                                 */
/* ------------------------------------------------------------------ */

int  uart_protocol_init(const struct device    *uart,
                        const struct device    *can,
                        uart_protocol_cmd_cb_t  cmd_cb);

void uart_protocol_on_can_rx(uint32_t       rx_id,
                              const uint8_t *data, size_t len,
                              uint32_t       timestamp_ms);

void uart_protocol_send_ok(uint8_t cmd);
void uart_protocol_send_err(uint8_t cmd, int code);
void uart_protocol_send_list_entry(uint32_t rx_id, uint32_t tx_id);
void uart_protocol_send_list_end(void);
void uart_protocol_send_state(uint32_t state,
                               uint32_t tx_err, uint32_t rx_err);
void uart_protocol_send_test_raw(bool pass);

#endif /* UART_PROTOCOL_H */