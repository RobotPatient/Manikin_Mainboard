/*
 * Copyright (c) 2016 Intel Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <bhi360_fusion/bhi360_fusion.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(main);

/* 1000 msec = 1 sec */
#define SLEEP_TIME_MS   1000

/* The devicetree node identifier for the "led0" alias. */
#define LED0_NODE DT_ALIAS(led0)

/*
 * A build error on this line means your board is unsupported.
 * See the sample documentation for information on how to fix this.
 */
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED0_NODE, gpios);

static const struct device *i2c = DEVICE_DT_GET(DT_NODELABEL(i2c21));

int main(void)
{
	int ret;
	bool led_state = true;

	if (!gpio_is_ready_dt(&led)) {
		return 0;
	}

	ret = gpio_pin_configure_dt(&led, GPIO_OUTPUT_ACTIVE);
	if (ret < 0) {
		return 0;
	}
	manikin_sensor_ctx_t vl_sensor_ctx = {0};
	vl_sensor_ctx.i2c = i2c;
	vl_sensor_ctx.i2c_addr = 0x10; 
	bhi360_fusion_init_sensor(&vl_sensor_ctx);

	bhi360_fusion_sample_data_t read_buf;
	uint8_t raw_read_buf[128];
	k_msleep(10*SLEEP_TIME_MS);
	while (1) {
		ret = gpio_pin_toggle_dt(&led);
		if (ret < 0) {
			return 0;
		}
		bhi360_fusion_read_sensor(&vl_sensor_ctx, raw_read_buf);
		bhi360_fusion_parse_raw_data(raw_read_buf, &read_buf);
		printf("Yaw: %lf, Roll: %lf, Pitch: %lf\n", read_buf.yaw_deg, read_buf.roll_deg, read_buf.pitch_deg);
		// vl53l4cd_read_sensor(&vl_sensor_ctx, read_buf);
		// printf("Distance: %d \n", read_buf[0]);
		led_state = !led_state;
		printf("LED state: %s\n", led_state ? "ON" : "OFF");
		k_msleep(SLEEP_TIME_MS);
	}
	return 0;
}
