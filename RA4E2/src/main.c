#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>
#include "isotp/isotp_listener.h"

LOG_MODULE_REGISTER(main, CONFIG_LOG_DEFAULT_LEVEL);

#define CAN_DEVICE_NODE DT_CHOSEN(zephyr_canbus)
#define UART_NODE DT_CHOSEN(zephyr_console)


int main(void)
{
	int ret = -1;
    const struct device *can_dev = DEVICE_DT_GET(CAN_DEVICE_NODE);

    const struct device *uart_dev = DEVICE_DT_GET(UART_NODE);

    if (!device_is_ready(can_dev) || !device_is_ready(uart_dev)) {
        return -ENODEV;
    }
uart_cbor_init(uart_dev);
#ifdef CONFIG_MAINBOARD_CAN_FD_MODE
    ret = can_set_mode(can_dev, CAN_MODE_FD);
    if (ret != 0) {
        LOG_ERR("Failed to set CAN FD mode [%d]", ret);
        return ret;
    }
#endif

#ifdef CONFIG_MAINBOARD_CAN_LOOPBACK_MODE
    ret = can_set_mode(can_dev, CAN_MODE_LOOPBACK);
    if (ret != 0) {
        LOG_ERR("Failed to set loopback mode [%d]", ret);
        return ret;
    }
#endif

    ret = can_start(can_dev);
    if (ret != 0) {
        LOG_ERR("Failed to start CAN [%d]", ret);
        return ret;
    }

    isotp_listener_pool_init();

    LOG_INF("Mainboard ready — use 'can listen <rx_id> <tx_id>' to register listeners");

    return 0;
}