#include "uart_protocol.h"
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zcbor_encode.h>
#include <string.h>

LOG_MODULE_REGISTER(uart_protocol);

#define MAX_PAYLOAD  UART_PROTOCOL_MAX_PAYLOAD
#define MAX_FRAME    (1 + MAX_PAYLOAD)
#define LIST_MAX     8   /* max listeners in a list response */

static const struct device    *uart_dev;
static const struct device    *can_dev;
static uart_protocol_cmd_cb_t  cmd_callback;

/* ------------------------------------------------------------------ */
/* TX                                                                  */
/* ------------------------------------------------------------------ */

static uint8_t      tx_buf[MAX_FRAME + 2];
static K_SEM_DEFINE(tx_sem, 1, 1);

static void send_frame(uint8_t rsp_id,
                       const uint8_t *payload, size_t len)
{
    uint16_t total = 1 + len;
    tx_buf[0] = total & 0xFF;
    tx_buf[1] = (total >> 8) & 0xFF;
    tx_buf[2] = rsp_id;
    if (len > 0) {
        memcpy(tx_buf + 3, payload, len);
    }
    k_sem_take(&tx_sem, K_FOREVER);
    uart_tx(uart_dev, tx_buf, total + 2, SYS_FOREVER_US);
}

void uart_protocol_send_ok(uint8_t cmd)
{
    uint8_t buf[16];
    zcbor_state_t zs[1];
    zcbor_new_encode_state(zs, 1, buf, sizeof(buf), 1);
    zcbor_map_start_encode(zs, 1);
    zcbor_tstr_put_lit(zs, "cmd");
    zcbor_uint32_put(zs, cmd);
    zcbor_map_end_encode(zs, 1);
    send_frame(RSP_OK, buf, zs->payload - buf);
}

void uart_protocol_send_err(uint8_t cmd, int code)
{
    uint8_t buf[24];
    zcbor_state_t zs[1];
    zcbor_new_encode_state(zs, 1, buf, sizeof(buf), 2);
    zcbor_map_start_encode(zs, 2);
    zcbor_tstr_put_lit(zs, "cmd");
    zcbor_uint32_put(zs, cmd);
    zcbor_tstr_put_lit(zs, "code");
    zcbor_int32_put(zs, code);
    zcbor_map_end_encode(zs, 2);
    send_frame(RSP_ERR, buf, zs->payload - buf);
}

/* List is accumulated across multiple calls then flushed by _end */
static uint8_t       list_buf[128];
static zcbor_state_t list_zs[2];
static bool          list_open = false;

void uart_protocol_send_list_entry(uint32_t rx_id, uint32_t tx_id)
{
    if (!list_open) {
        zcbor_new_encode_state(list_zs, 2, list_buf,
                               sizeof(list_buf), LIST_MAX);
        zcbor_list_start_encode(list_zs, LIST_MAX);
        list_open = true;
    }
    zcbor_map_start_encode(list_zs, 2);
    zcbor_tstr_put_lit(list_zs, "rx_id");
    zcbor_uint32_put(list_zs, rx_id);
    zcbor_tstr_put_lit(list_zs, "tx_id");
    zcbor_uint32_put(list_zs, tx_id);
    zcbor_map_end_encode(list_zs, 2);
}

void uart_protocol_send_list_end(void)
{
    if (!list_open) {
        zcbor_new_encode_state(list_zs, 2, list_buf,
                               sizeof(list_buf), 0);
        zcbor_list_start_encode(list_zs, 0);
    }
    zcbor_list_end_encode(list_zs, LIST_MAX);
    list_open = false;
    send_frame(RSP_LIST, list_buf, list_zs->payload - list_buf);
}

void uart_protocol_send_state(uint32_t state,
                               uint32_t tx_err, uint32_t rx_err)
{
    uint8_t buf[32];
    zcbor_state_t zs[1];
    zcbor_new_encode_state(zs, 1, buf, sizeof(buf), 3);
    zcbor_map_start_encode(zs, 3);
    zcbor_tstr_put_lit(zs, "state");
    zcbor_uint32_put(zs, state);
    zcbor_tstr_put_lit(zs, "tx_err");
    zcbor_uint32_put(zs, tx_err);
    zcbor_tstr_put_lit(zs, "rx_err");
    zcbor_uint32_put(zs, rx_err);
    zcbor_map_end_encode(zs, 3);
    send_frame(RSP_STATE, buf, zs->payload - buf);
}

void uart_protocol_send_test_raw(bool pass)
{
    uint8_t buf[16];
    zcbor_state_t zs[1];
    zcbor_new_encode_state(zs, 1, buf, sizeof(buf), 1);
    zcbor_map_start_encode(zs, 1);
    zcbor_tstr_put_lit(zs, "pass");
    zcbor_bool_put(zs, pass);
    zcbor_map_end_encode(zs, 1);
    send_frame(RSP_TEST_RAW, buf, zs->payload - buf);
}

/* ------------------------------------------------------------------ */
/* CAN RX output                                                       */
/* ------------------------------------------------------------------ */

void uart_protocol_on_can_rx(uint32_t rx_id,
                              const uint8_t *data, size_t len,
                              uint32_t timestamp_ms)
{
    if (uart_dev == NULL) {
        return;
    }

    uint8_t buf[UART_PROTOCOL_MAX_PAYLOAD];
    zcbor_state_t zs[2];
    zcbor_new_encode_state(zs, 2, buf, sizeof(buf), 3);

    zcbor_map_start_encode(zs, 3);
    zcbor_tstr_put_lit(zs, "rx_id");
    zcbor_uint32_put(zs, rx_id);
    zcbor_tstr_put_lit(zs, "ts");
    zcbor_uint32_put(zs, timestamp_ms);
    zcbor_tstr_put_lit(zs, "data");
    zcbor_bstr_encode_ptr(zs, data, len);
    zcbor_map_end_encode(zs, 3);

    send_frame(RSP_CAN_RX, buf, zs->payload - buf);
}

/* ------------------------------------------------------------------ */
/* RX state machine                                                    */
/* ------------------------------------------------------------------ */

static enum {
    RX_LEN_LOW,
    RX_LEN_HIGH,
    RX_CMD,
    RX_PAYLOAD,
} rx_state = RX_LEN_LOW;

static uint8_t  rx_buf[MAX_FRAME];
static uint16_t rx_expected;
static uint16_t rx_pos;

K_MSGQ_DEFINE(cmd_msgq, MAX_FRAME + 2, 4, 4);

static void rx_feed(uint8_t byte)
{
    uint8_t slot[MAX_FRAME + 2];

    switch (rx_state) {
    case RX_LEN_LOW:
        rx_expected = byte;
        rx_pos      = 0;
        rx_state    = RX_LEN_HIGH;
        break;

    case RX_LEN_HIGH:
        rx_expected |= (uint16_t)byte << 8;
        if (rx_expected == 0 || rx_expected > MAX_FRAME) {
            rx_state = RX_LEN_LOW;
            break;
        }
        rx_state = RX_CMD;
        break;

    case RX_CMD:
        rx_buf[0]  = byte;
        rx_expected--;
        rx_pos     = 1;
        if (rx_expected == 0) {
            slot[0] = 1;
            slot[1] = 0;
            memcpy(slot + 2, rx_buf, 1);
            k_msgq_put(&cmd_msgq, slot, K_NO_WAIT);
            rx_state = RX_LEN_LOW;
        } else {
            rx_state = RX_PAYLOAD;
        }
        break;

    case RX_PAYLOAD:
        rx_buf[rx_pos++] = byte;
        if (rx_pos - 1 == rx_expected) {
            uint16_t total = rx_pos;
            slot[0] = total & 0xFF;
            slot[1] = (total >> 8) & 0xFF;
            memcpy(slot + 2, rx_buf, total);
            k_msgq_put(&cmd_msgq, slot, K_NO_WAIT);
            rx_state = RX_LEN_LOW;
        }
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Unified async UART callback                                         */
/* ------------------------------------------------------------------ */

static uint8_t uart_rx_buf[64];

static void uart_async_cb(const struct device *uart,
                           struct uart_event *evt,
                           void *user_data)
{
    ARG_UNUSED(uart);
    ARG_UNUSED(user_data);

    switch (evt->type) {
    case UART_TX_DONE:
    case UART_TX_ABORTED:
        k_sem_give(&tx_sem);
        break;
    case UART_RX_RDY: {
        const uint8_t *buf = evt->data.rx.buf + evt->data.rx.offset;
        size_t         len = evt->data.rx.len;
        for (size_t i = 0; i < len; i++) {
            rx_feed(buf[i]);
        }
        break;
    }
    case UART_RX_BUF_REQUEST:
    case UART_RX_BUF_RELEASED:
    case UART_RX_DISABLED:
    case UART_RX_STOPPED:
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Command dispatch task                                               */
/* ------------------------------------------------------------------ */

static void cmd_task(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    uint8_t slot[MAX_FRAME + 2];

    while (1) {
        k_msgq_get(&cmd_msgq, slot, K_FOREVER);
        uint16_t total   = slot[0] | ((uint16_t)slot[1] << 8);
        uint8_t  cmd     = slot[2];
        uint8_t *payload = slot + 3;
        size_t   plen    = total > 1 ? total - 1 : 0;
        if (cmd_callback != NULL) {
            cmd_callback(cmd, payload, plen);
        }
    }
}

K_THREAD_DEFINE(uart_cmd_tid, 1024,
                cmd_task, NULL, NULL, NULL,
                CONFIG_MAINBOARD_CAN_RX_THREAD_PRIORITY + 1,
                0, 0);

/* ------------------------------------------------------------------ */
/* Init                                                                */
/* ------------------------------------------------------------------ */

int uart_protocol_init(const struct device    *uart,
                       const struct device    *can,
                       uart_protocol_cmd_cb_t  cb)
{
    if (!device_is_ready(uart) || !device_is_ready(can)) {
        return -ENODEV;
    }

    uart_dev     = uart;
    can_dev      = can;
    cmd_callback = cb;

    uart_callback_set(uart, uart_async_cb, NULL);
    uart_rx_enable(uart, uart_rx_buf, sizeof(uart_rx_buf), SYS_FOREVER_US);

    return 0;
}