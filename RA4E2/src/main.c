#include "isotp/isotp_listener.h"
#include "uart/uart_protocol.h"
#include "uart/uart_cmd_handler.h"
#include <zephyr/drivers/can.h>

#define CAN_NODE  DT_CHOSEN(zephyr_canbus)
#define UART_NODE DT_CHOSEN(zephyr_console)

int main(void)
{
    const struct device *can_dev  = DEVICE_DT_GET(CAN_NODE);
    const struct device *uart_dev = DEVICE_DT_GET(UART_NODE);

#ifdef CONFIG_MAINBOARD_CAN_FD_MODE
    can_set_mode(can_dev, CAN_MODE_FD);
#endif
#ifdef CONFIG_MAINBOARD_CAN_LOOPBACK_MODE
    can_set_mode(can_dev, CAN_MODE_LOOPBACK);
#endif

    can_start(can_dev);
    isotp_listener_pool_init();
    uart_cmd_handler_init(can_dev);
    uart_protocol_init(uart_dev, can_dev,
                       uart_cmd_handler_get_cb());

    return 0;
}