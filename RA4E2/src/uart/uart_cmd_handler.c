#include "uart_cmd_handler.h"
#include "uart_protocol.h"
#include "../isotp/isotp_listener.h"
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <string.h>

LOG_MODULE_REGISTER(uart_cmd_handler);

static const struct device *can_dev;

/* ------------------------------------------------------------------ */
/* CAN loopback test                                                   */
/* ------------------------------------------------------------------ */

static struct k_sem     lb_sem;
static struct can_frame lb_frame;

static void lb_cb(const struct device *d,
                   struct can_frame *fr, void *u)
{
    ARG_UNUSED(d);
    ARG_UNUSED(u);
    memcpy(&lb_frame, fr, sizeof(*fr));
    k_sem_give(&lb_sem);
}

/* ------------------------------------------------------------------ */
/* Command handlers                                                    */
/* ------------------------------------------------------------------ */

static void handle_listen(const uint8_t *payload, size_t len)
{
    zcbor_state_t zs[2];
    zcbor_new_decode_state(zs, 2, payload, len, 1, NULL, 0);

    uint32_t rx_id, tx_id;
    bool ok = zcbor_map_start_decode(zs)
           && zcbor_tstr_expect_lit(zs, "rx_id")
           && zcbor_uint32_decode(zs, &rx_id)
           && zcbor_tstr_expect_lit(zs, "tx_id")
           && zcbor_uint32_decode(zs, &tx_id)
           && zcbor_map_end_decode(zs);

    if (!ok) { uart_protocol_send_err(CMD_LISTEN, -EINVAL); return; }

    if (isotp_listener_find(rx_id)) {
        uart_protocol_send_err(CMD_LISTEN, -EEXIST); return;
    }

    struct isotp_msg_id rx = { .std_id = rx_id };
    struct isotp_msg_id tx = { .std_id = tx_id };
#ifdef CONFIG_MAINBOARD_CAN_FD_MODE
    rx.flags = ISOTP_MSG_FDF | ISOTP_MSG_BRS;
    tx.flags = ISOTP_MSG_FDF | ISOTP_MSG_BRS;
    tx.dl    = 64;
#endif
    const struct isotp_fc_opts fc = { .bs = 0, .stmin = 0 };

    struct isotp_listener *l = isotp_listener_create(
        can_dev, &rx, &tx, &fc,
        CONFIG_MAINBOARD_CAN_RX_THREAD_PRIORITY,
        "uart", NULL);

    if (!l) { uart_protocol_send_err(CMD_LISTEN, -ENOMEM); return; }

    uart_protocol_send_ok(CMD_LISTEN);
}

static void handle_unlisten(const uint8_t *payload, size_t len)
{
    zcbor_state_t zs[2];
    zcbor_new_decode_state(zs, 2, payload, len, 1, NULL, 0);

    uint32_t rx_id;
    bool ok = zcbor_map_start_decode(zs)
           && zcbor_tstr_expect_lit(zs, "rx_id")
           && zcbor_uint32_decode(zs, &rx_id)
           && zcbor_map_end_decode(zs);

    if (!ok) { uart_protocol_send_err(CMD_UNLISTEN, -EINVAL); return; }

    struct isotp_listener *l = isotp_listener_find(rx_id);
    if (!l) { uart_protocol_send_err(CMD_UNLISTEN, -ENOENT); return; }

    isotp_listener_destroy(l);
    uart_protocol_send_ok(CMD_UNLISTEN);
}

static void handle_send(const uint8_t *payload, size_t len)
{
    zcbor_state_t zs[2];
    zcbor_new_decode_state(zs, 2, payload, len, 1, NULL, 0);

    uint32_t rx_id;
    struct zcbor_string data;
    bool ok = zcbor_map_start_decode(zs)
           && zcbor_tstr_expect_lit(zs, "rx_id")
           && zcbor_uint32_decode(zs, &rx_id)
           && zcbor_tstr_expect_lit(zs, "data")
           && zcbor_bstr_decode(zs, &data)
           && zcbor_map_end_decode(zs);

    if (!ok) { uart_protocol_send_err(CMD_SEND, -EINVAL); return; }

    struct isotp_listener *l = isotp_listener_find(rx_id);
    if (!l) { uart_protocol_send_err(CMD_SEND, -ENOENT); return; }

    int ret = isotp_listener_send(l, data.value, data.len);
    if (ret) { uart_protocol_send_err(CMD_SEND, ret); return; }

    uart_protocol_send_ok(CMD_SEND);
}

static void handle_list(void)
{
    for (int i = 0; i < ISOTP_LISTENER_MAX_COUNT; i++) {
        struct isotp_listener *l = isotp_listener_find_by_index(i);
        if (l != NULL) {
            uart_protocol_send_list_entry(l->rx_addr->std_id,
                                          l->tx_addr->std_id);
        }
    }
    uart_protocol_send_list_end();
}

static void handle_state(void)
{
    enum can_state state;
    struct can_bus_err_cnt err;
    can_get_state(can_dev, &state, &err);
    uart_protocol_send_state((uint32_t)state,
                              err.tx_err_cnt,
                              err.rx_err_cnt);
}

static void handle_test_raw(void)
{
    k_sem_init(&lb_sem, 0, 1);

    const struct can_filter f = {
        .id    = 0x123,
        .mask  = CAN_STD_ID_MASK,
        .flags = 0,
    };
    struct can_frame tx = {
        .id    = 0x123,
        .dlc   = 8,
        .flags = 0,
        .data  = { 0xDE, 0xAD, 0xBE, 0xEF,
                   0x01, 0x02, 0x03, 0x04 },
    };

    bool pass  = false;
    int  fid   = can_add_rx_filter(can_dev, lb_cb, NULL, &f);
    if (fid >= 0) {
        if (can_send(can_dev, &tx, K_MSEC(100), NULL, NULL) == 0 &&
            k_sem_take(&lb_sem, K_MSEC(100)) == 0) {
            pass = lb_frame.id == tx.id &&
                   memcmp(lb_frame.data, tx.data, tx.dlc) == 0;
        }
        can_remove_rx_filter(can_dev, fid);
    }

    uart_protocol_send_test_raw(pass);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static void on_uart_cmd(uint8_t cmd,
                        const uint8_t *payload, size_t len)
{
    switch (cmd) {
    case CMD_LISTEN:   handle_listen(payload, len);   break;
    case CMD_UNLISTEN: handle_unlisten(payload, len); break;
    case CMD_SEND:     handle_send(payload, len);     break;
    case CMD_LIST:     handle_list();                 break;
    case CMD_STATE:    handle_state();                break;
    case CMD_TEST_RAW: handle_test_raw();             break;
    default:
        uart_protocol_send_err(cmd, -ENOSYS);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Init                                                                */
/* ------------------------------------------------------------------ */

int uart_cmd_handler_init(const struct device *dev)
{
    if (!device_is_ready(dev)) {
        LOG_ERR("CAN device not ready");
        return -ENODEV;
    }
    can_dev = dev;
    return 0;
}

uart_protocol_cmd_cb_t uart_cmd_handler_get_cb(void)
{
    return on_uart_cmd;
}