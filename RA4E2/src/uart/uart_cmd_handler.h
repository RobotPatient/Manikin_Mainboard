#ifndef UART_CMD_HANDLER_H
#define UART_CMD_HANDLER_H

#include <zephyr/device.h>

/**
 * Initialise the UART command handler.
 * Registers the command callback with uart_protocol and starts
 * forwarding commands to the ISO-TP listener pool.
 */
int uart_cmd_handler_init(const struct device *can_dev);

#endif /* UART_CMD_HANDLER_H */