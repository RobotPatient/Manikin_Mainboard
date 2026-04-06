#include <zephyr/shell/shell.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <stdlib.h>
#include <string.h>
#include "isotp/isotp_listener.h"

#define CAN_DEVICE_NODE DT_CHOSEN(zephyr_canbus)
static const struct device *can_dev = DEVICE_DT_GET(CAN_DEVICE_NODE);

#define UART_NODE DT_CHOSEN(zephyr_console)
static const struct device *uart_dev = DEVICE_DT_GET(UART_NODE);

static struct k_sem        loopback_sem;
static struct can_frame    loopback_rx_frame;

static void loopback_rx_cb(const struct device *dev,
                            struct can_frame *frame,
                            void *user_data)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(user_data);
    memcpy(&loopback_rx_frame, frame, sizeof(*frame));
    k_sem_give(&loopback_sem);
}

static int cmd_listen(const struct shell *sh, size_t argc, char **argv)
{
    uint32_t rx_id = strtoul(argv[1], NULL, 16);
    uint32_t tx_id = strtoul(argv[2], NULL, 16);

    if (isotp_listener_find(rx_id) != NULL) {
        shell_error(sh, "Already listening on 0x%x", rx_id);
        return -EEXIST;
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
        argv[1],
        sh,
        uart_dev);
    if (l == NULL) {
        shell_error(sh, "Listener pool full");
        return -ENOMEM;
    }

    shell_print(sh, "Listening rx=0x%x tx=0x%x", rx_id, tx_id);
    return 0;
}

static int cmd_unlisten(const struct shell *sh, size_t argc, char **argv)
{
    uint32_t rx_id = strtoul(argv[1], NULL, 16);

    struct isotp_listener *l = isotp_listener_find(rx_id);
    if (l == NULL) {
        shell_error(sh, "No listener on 0x%x", rx_id);
        return -ENOENT;
    }

    isotp_listener_destroy(l);
    shell_print(sh, "Removed listener 0x%x", rx_id);
    return 0;
}

static int cmd_send(const struct shell *sh, size_t argc, char **argv)
{
    uint32_t rx_id = strtoul(argv[1], NULL, 16);

    struct isotp_listener *l = isotp_listener_find(rx_id);
    if (l == NULL) {
        shell_error(sh, "No listener on 0x%x", rx_id);
        return -ENOENT;
    }

    uint8_t buf[ISOTP_LISTENER_MAX_PAYLOAD];
    size_t  len = 0;

    for (int i = 2; i < argc && len < sizeof(buf); i++) {
        buf[len++] = (uint8_t)strtoul(argv[i], NULL, 16);
    }

    int ret = isotp_listener_send(l, buf, len);
    if (ret != 0) {
        shell_error(sh, "Send failed [%d]", ret);
        return ret;
    }

    shell_print(sh, "Sent %zu bytes on 0x%x", len, rx_id);
    return 0;
}

static int cmd_list(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);

    bool any = false;
    for (int i = 0; i < ISOTP_LISTENER_MAX_COUNT; i++) {
        struct isotp_listener *l = isotp_listener_find_by_index(i);
        if (l != NULL) {
            shell_print(sh, "  [%d] %s rx=0x%x tx=0x%x",
                        i, l->name,
                        l->rx_addr->std_id,
                        l->tx_addr->std_id);
            any = true;
        }
    }

    if (!any) {
        shell_print(sh, "No active listeners");
    }
    return 0;
}

static int cmd_state(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);

    enum can_state state;
    struct can_bus_err_cnt err_cnt;

    can_get_state(can_dev, &state, &err_cnt);

    const char *state_str;
    switch (state) {
    case CAN_STATE_ERROR_ACTIVE:  state_str = "error-active (normal)"; break;
    case CAN_STATE_ERROR_WARNING: state_str = "error-warning";         break;
    case CAN_STATE_ERROR_PASSIVE: state_str = "error-passive";         break;
    case CAN_STATE_BUS_OFF:       state_str = "bus-off";               break;
    case CAN_STATE_STOPPED:       state_str = "stopped";               break;
    default:                      state_str = "unknown";               break;
    }

    shell_print(sh, "state     : %s", state_str);
    shell_print(sh, "tx errors : %d", err_cnt.tx_err_cnt);
    shell_print(sh, "rx errors : %d", err_cnt.rx_err_cnt);
    return 0;
}

static int cmd_test_raw(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);

    int ret;

    k_sem_init(&loopback_sem, 0, 1);

    const struct can_filter filter = {
        .id    = 0x123,
        .mask  = CAN_STD_ID_MASK,
        .flags = 0,
    };

    int filter_id = can_add_rx_filter(can_dev, loopback_rx_cb, NULL, &filter);
    if (filter_id < 0) {
        shell_error(sh, "Failed to add RX filter [%d]", filter_id);
        return filter_id;
    }

    struct can_frame tx = {
        .id   = 0x123,
        .dlc  = 8,
        .flags = 0,
        .data = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04 },
    };

    ret = can_send(can_dev, &tx, K_MSEC(100), NULL, NULL);
    if (ret != 0) {
        shell_error(sh, "CAN send failed [%d]", ret);
        can_remove_rx_filter(can_dev, filter_id);
        return ret;
    }

    ret = k_sem_take(&loopback_sem, K_MSEC(100));
    if (ret != 0) {
        shell_error(sh, "FAIL no loopback — is LOOPBACK mode enabled?");
        can_remove_rx_filter(can_dev, filter_id);
        return -EIO;
    }

    if (loopback_rx_frame.id == tx.id &&
        memcmp(loopback_rx_frame.data, tx.data, tx.dlc) == 0) {
        shell_print(sh, "PASS raw CAN loopback ok");
    } else {
        shell_error(sh, "FAIL data mismatch");
    }

    can_remove_rx_filter(can_dev, filter_id);
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(can_cmds,
    SHELL_CMD_ARG(listen,   NULL, "<rx_id> <tx_id>",  cmd_listen,   3, 0),
    SHELL_CMD_ARG(unlisten, NULL, "<rx_id>",           cmd_unlisten, 2, 0),
    SHELL_CMD_ARG(send,     NULL, "<rx_id> [bytes]",   cmd_send,     2, 9),
    SHELL_CMD_ARG(list,     NULL, "List listeners",    cmd_list,     1, 0),
    SHELL_CMD_ARG(state,    NULL, "CAN bus state",     cmd_state,    1, 0),
    SHELL_CMD_ARG(testraw,  NULL, "Raw loopback test", cmd_test_raw, 1, 0),
    SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(can, &can_cmds, "CAN ISO-TP commands", NULL);