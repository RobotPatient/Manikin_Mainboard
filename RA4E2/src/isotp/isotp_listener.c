#include "isotp_listener.h"
#include <zephyr/logging/log.h>
#include <string.h>
#include <stdio.h>

LOG_MODULE_REGISTER(isotp_listener);

/* ------------------------------------------------------------------ */
/* Pool                                                                */
/* ------------------------------------------------------------------ */

static struct isotp_listener pool[ISOTP_LISTENER_MAX_COUNT];
static K_THREAD_STACK_ARRAY_DEFINE(pool_stacks,
                                   ISOTP_LISTENER_MAX_COUNT,
                                   ISOTP_LISTENER_STACK_SIZE);
static K_MUTEX_DEFINE(pool_mutex);

/* ------------------------------------------------------------------ */
/* UART DMA TX                                                         */
/* ------------------------------------------------------------------ */

/* Static — DTC reads this after uart_tx returns, must not be on stack */
static uint8_t   dma_buf[ISOTP_LISTENER_MAX_PAYLOAD + 34];
static K_SEM_DEFINE(uart_tx_sem, 1, 1);

static void uart_async_cb(const struct device *uart,
                           struct uart_event *evt,
                           void *user_data)
{
    ARG_UNUSED(uart);
    ARG_UNUSED(user_data);

    switch (evt->type) {
    case UART_TX_DONE:
    case UART_TX_ABORTED:
        k_sem_give(&uart_tx_sem);
        break;
    default:
        break;
    }
}

int uart_cbor_init(const struct device *uart)
{
    if (!device_is_ready(uart)) {
        return -ENODEV;
    }
    return uart_callback_set(uart, uart_async_cb, NULL);
}

static void send_cbor_uart(const struct device *uart,
                           uint32_t rx_id,
                           const uint8_t *data, size_t len,
                           uint32_t timestamp_ms)
{
    zcbor_state_t zs[2];
    zcbor_new_encode_state(zs, 2,
                           dma_buf + 2,
                           sizeof(dma_buf) - 2, 3);

    zcbor_map_start_encode(zs, 3);
    zcbor_tstr_put_lit(zs, "id");
    zcbor_uint32_put(zs, rx_id);
    zcbor_tstr_put_lit(zs, "ts");
    zcbor_uint32_put(zs, timestamp_ms);
    zcbor_tstr_put_lit(zs, "data");
    zcbor_bstr_encode_ptr(zs, data, len);
    zcbor_map_end_encode(zs, 3);

    size_t cbor_len = zs->payload - (dma_buf + 2);
    dma_buf[0] = cbor_len & 0xFF;
    dma_buf[1] = (cbor_len >> 8) & 0xFF;

    k_sem_take(&uart_tx_sem, K_FOREVER);
    uart_tx(uart, dma_buf, cbor_len + 2, SYS_FOREVER_US);
}

/* ------------------------------------------------------------------ */
/* RX output — RTT shell + UART                                        */
/* ------------------------------------------------------------------ */

static void on_rx(struct isotp_listener *l,
                  const uint8_t *data, size_t len)
{
    uint32_t ts_ms     = k_uptime_get_32();
    uint32_t ts_s      = ts_ms / 1000;
    uint32_t ts_ms_rem = ts_ms % 1000;

    if (l->sh != NULL) {
        shell_print(l->sh, "[%u.%03u] node=0x%03x len=%zu",
                    ts_s, ts_ms_rem, l->rx_addr->std_id, len);

        for (size_t i = 0; i < len; i += 8) {
            size_t row = MIN(8, len - i);
            char hex[8 * 3 + 1] = {0};
            char asc[8 + 1]     = {0};
            for (size_t j = 0; j < row; j++) {
                snprintf(hex + j * 3, 4, "%02X ", data[i + j]);
                asc[j] = (data[i + j] >= 0x20 &&
                           data[i + j] < 0x7f)
                           ? data[i + j] : '.';
            }
            shell_print(l->sh, "  %04zx  %-24s %s", i, hex, asc);
        }
    }

    if (l->uart_dev != NULL) {
        send_cbor_uart(l->uart_dev,
                       l->rx_addr->std_id,
                       data, len, ts_ms);
    }
}

/* ------------------------------------------------------------------ */
/* ISO-TP listener thread                                              */
/* ------------------------------------------------------------------ */

static int do_bind(struct isotp_listener *l)
{
    int ret = isotp_bind(&l->recv_ctx, l->can_dev,
                         l->rx_addr, l->tx_addr,
                         l->fc_opts, K_FOREVER);
    if (ret != ISOTP_N_OK) {
        LOG_ERR("%s: bind failed [%d]", l->name, ret);
    }
    return ret;
}

static void listener_thread(void *arg1, void *arg2, void *arg3)
{
    struct isotp_listener *l = (struct isotp_listener *)arg1;
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    struct net_buf *buf;
    int rem_len;

    if (do_bind(l) != ISOTP_N_OK) {
        l->active = false;
        return;
    }

    LOG_INF("%s: listening on 0x%x", l->name, l->rx_addr->std_id);

    while (l->active) {
        struct isotp_listener_msg msg = {
            .id  = l->rx_addr->std_id,
            .len = 0,
        };

        do {
            rem_len = isotp_recv_net(&l->recv_ctx, &buf, K_FOREVER);
            if (rem_len < 0) {
                if (!l->active) {
                    return;
                }
                LOG_ERR("%s: RX error [%d], rebinding", l->name, rem_len);
                isotp_unbind(&l->recv_ctx);
                if (do_bind(l) != ISOTP_N_OK) {
                    l->active = false;
                    return;
                }
                break;
            }

            while (buf != NULL) {
                size_t chunk = MIN(buf->len, sizeof(msg.data) - msg.len);
                memcpy(msg.data + msg.len, buf->data, chunk);
                msg.len += chunk;
                buf = net_buf_frag_del(NULL, buf);
            }
        } while (rem_len);

        if (msg.len > 0) {
            on_rx(l, msg.data, msg.len);
        }
    }

    isotp_unbind(&l->recv_ctx);
    LOG_INF("%s: thread exiting", l->name);
}

/* ------------------------------------------------------------------ */
/* ISO-TP TX                                                           */
/* ------------------------------------------------------------------ */

static void tx_complete_cb(int error_nr, void *arg)
{
    struct isotp_listener *l = (struct isotp_listener *)arg;
    if (error_nr != ISOTP_N_OK) {
        LOG_ERR("%s: TX error %d", l->name, error_nr);
    }
    k_sem_give(&l->tx_sem);
}

int isotp_listener_send(struct isotp_listener *l,
                        const uint8_t         *data,
                        size_t                 len)
{
    if (l == NULL || !l->active) {
        return -EINVAL;
    }

    int ret = isotp_send(&l->send_ctx, l->can_dev,
                         data, len,
                         l->tx_addr, l->rx_addr,
                         tx_complete_cb, l);
    if (ret != ISOTP_N_OK) {
        LOG_ERR("%s: isotp_send failed [%d]", l->name, ret);
        return -EIO;
    }

    ret = k_sem_take(&l->tx_sem, K_MSEC(500));
    if (ret != 0) {
        LOG_ERR("%s: TX timeout", l->name);
        return -ETIMEDOUT;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* Pool management                                                     */
/* ------------------------------------------------------------------ */

void isotp_listener_pool_init(void)
{
    memset(pool, 0, sizeof(pool));
    LOG_INF("isotp_listener: pool ready (%d slots)", ISOTP_LISTENER_MAX_COUNT);
}

struct isotp_listener *isotp_listener_find_by_index(int idx)
{
    if (idx < 0 || idx >= ISOTP_LISTENER_MAX_COUNT) {
        return NULL;
    }
    return pool[idx].active ? &pool[idx] : NULL;
}

struct isotp_listener *isotp_listener_find(uint32_t rx_std_id)
{
    k_mutex_lock(&pool_mutex, K_FOREVER);
    struct isotp_listener *found = NULL;
    for (int i = 0; i < ISOTP_LISTENER_MAX_COUNT; i++) {
        if (pool[i].active &&
            pool[i].rx_addr->std_id == rx_std_id) {
            found = &pool[i];
            break;
        }
    }
    k_mutex_unlock(&pool_mutex);
    return found;
}

struct isotp_listener *isotp_listener_create(
    const struct device        *can_dev,
    const struct isotp_msg_id  *rx_addr,
    const struct isotp_msg_id  *tx_addr,
    const struct isotp_fc_opts *fc_opts,
    int                         priority,
    const char                 *name,
    const struct shell         *sh,
    const struct device        *uart_dev)
{
    if (!device_is_ready(can_dev)) {
        LOG_ERR("CAN device not ready");
        return NULL;
    }

    k_mutex_lock(&pool_mutex, K_FOREVER);

    struct isotp_listener *l = NULL;
    int idx = -1;

    for (int i = 0; i < ISOTP_LISTENER_MAX_COUNT; i++) {
        if (!pool[i].active) {
            l   = &pool[i];
            idx = i;
            break;
        }
    }

    if (l == NULL) {
        LOG_ERR("isotp_listener: pool exhausted");
        k_mutex_unlock(&pool_mutex);
        return NULL;
    }

    memset(l, 0, sizeof(*l));
    strncpy(l->name_storage, name, sizeof(l->name_storage) - 1);
    l->rx_addr_storage = *rx_addr;
    l->tx_addr_storage = *tx_addr;
    l->fc_opts_storage = *fc_opts;

    l->name     = l->name_storage;
    l->rx_addr  = &l->rx_addr_storage;
    l->tx_addr  = &l->tx_addr_storage;
    l->fc_opts  = &l->fc_opts_storage;
    l->can_dev  = can_dev;
    l->uart_dev = uart_dev;
    l->sh       = sh;
    l->active   = true;

    k_sem_init(&l->tx_sem, 0, 1);

    k_thread_create(&l->thread,
                    pool_stacks[idx],
                    ISOTP_LISTENER_STACK_SIZE,
                    listener_thread,
                    l, NULL, NULL,
                    priority, 0, K_NO_WAIT);
    k_thread_name_set(&l->thread, l->name);

    k_mutex_unlock(&pool_mutex);

    LOG_INF("isotp_listener: created '%s' rx=0x%x tx=0x%x",
            l->name, rx_addr->std_id, tx_addr->std_id);
    return l;
}

void isotp_listener_destroy(struct isotp_listener *l)
{
    if (l == NULL || !l->active) {
        return;
    }

    k_mutex_lock(&pool_mutex, K_FOREVER);

    l->active = false;
    isotp_unbind(&l->recv_ctx);
    k_thread_abort(&l->thread);

    LOG_INF("isotp_listener: destroyed '%s'", l->name);
    memset(l, 0, sizeof(*l));

    k_mutex_unlock(&pool_mutex);
}