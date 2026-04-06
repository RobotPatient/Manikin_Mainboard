#ifndef ISOTP_LISTENER_H
#define ISOTP_LISTENER_H

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/canbus/isotp.h>
#include <zephyr/shell/shell.h>
#include <zephyr/drivers/uart.h>
#include <zcbor_encode.h>

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

#define ISOTP_LISTENER_MAX_PAYLOAD  64
#define ISOTP_LISTENER_MAX_COUNT    CONFIG_MAINBOARD_ISOTP_LISTENER_MAX_COUNT
#define ISOTP_LISTENER_STACK_SIZE   CONFIG_MAINBOARD_CAN_RX_THREAD_STACK_SIZE

/* ------------------------------------------------------------------ */
/* Types                                                               */
/* ------------------------------------------------------------------ */

struct isotp_listener {
    bool                        active;
    const char                 *name;
    const struct device        *can_dev;
    const struct isotp_msg_id  *rx_addr;
    const struct isotp_msg_id  *tx_addr;
    const struct isotp_fc_opts *fc_opts;
    const struct shell         *sh;
    const struct device        *uart_dev;

    struct isotp_recv_ctx       recv_ctx;
    struct isotp_send_ctx       send_ctx;
    struct k_sem                tx_sem;
    struct k_thread             thread;

    /* Internal storage — callers need not keep addresses alive */
    struct isotp_msg_id         rx_addr_storage;
    struct isotp_msg_id         tx_addr_storage;
    struct isotp_fc_opts        fc_opts_storage;
    char                        name_storage[32];
};

/* ------------------------------------------------------------------ */
/* Pool API                                                            */
/* ------------------------------------------------------------------ */

/**
 * Initialise the listener pool. Call once at boot.
 */
void isotp_listener_pool_init(void);

/**
 * Create a listener from the pool at runtime.
 * All addresses and opts are copied internally.
 *
 * @return pointer to listener on success, NULL if pool is full.
 */
struct isotp_listener *isotp_listener_create(
    const struct device        *can_dev,
    const struct isotp_msg_id  *rx_addr,
    const struct isotp_msg_id  *tx_addr,
    const struct isotp_fc_opts *fc_opts,
    int                         priority,
    const char                 *name,
    const struct shell         *sh,
    const struct device        *uart_dev);

/**
 * Destroy a listener and return it to the pool.
 */
void isotp_listener_destroy(struct isotp_listener *listener);

/**
 * Find an active listener by RX ID.
 *
 * @return pointer to listener, or NULL if not found.
 */
struct isotp_listener *isotp_listener_find(uint32_t rx_std_id);

/**
 * Find an active listener by pool index.
 *
 * @return pointer to listener, or NULL if slot is empty.
 */
struct isotp_listener *isotp_listener_find_by_index(int idx);

/* ------------------------------------------------------------------ */
/* Data API                                                            */
/* ------------------------------------------------------------------ */

/**
 * Send data through a listener's ISO-TP context.
 * Blocks until TX complete or timeout.
 *
 * @return 0 on success, -EIO on send error, -ETIMEDOUT on timeout.
 */
int isotp_listener_send(struct isotp_listener *listener,
                        const uint8_t         *data,
                        size_t                 len);

/* ------------------------------------------------------------------ */
/* UART CBOR output                                                    */
/* ------------------------------------------------------------------ */

/**
 * Initialise async UART for binary CBOR output.
 * Must be called before any listener is created.
 *
 * @return 0 on success, negative errno on failure.
 */
int uart_cbor_init(const struct device *uart);

#endif /* ISOTP_LISTENER_H */