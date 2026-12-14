/*
 * Interface 6, motion: the LSM6DS3TR-C's wake up engine. The DK1, DK2 (XIAO nRF52840 Sense) and the CV1 carry the sensor at I2C
 * address 0x6a with INT1 on a pin named by the node's `irq-gpios` (the node labelled `lsm6ds3tr_c` in the board's devicetree, compatible
 * st,lsm6dsl). A board without that node gets no motion (`mf_port_motion_init()` fails and `motion` stays NULL, so the capability record says so).
 *
 * The accelerometer runs at 26 Hz in low power mode with the slope filter, and the wake up engine raises INT1 when the acceleration changes by
 * more than the threshold (CONFIG_MF_MOTION_WAKE_THS, in 1/64 of full scale: 2 is 62.5 mg at 2 g). The processor reads nothing: the interrupt wakes
 * the application loop (MF_WAKE_MOTION) and core/mf_motion.h holds the movement for a few seconds. Zephyr's own driver for the chip (CONFIG_LSM6DSL)
 * is not used: it offers no wake up trigger, so the registers are written here from the datasheet.
 *
 * NOTHING HERE HAS RUN ON A BOARD. The register values are from ST's datasheet (DS12917 for the LSM6DS3TR-C) and unverified on silicon; the
 * bring up steps are in boards/xiao_sense/README.md ("Motion sensor"). WHO_AM_I is checked first, so a wrong part is refused, not driven.
 */
#include <errno.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_motion, LOG_LEVEL_INF);

#define IMU DT_NODELABEL(lsm6ds3tr_c)
#define HAS_IMU (DT_NODE_EXISTS(IMU) && DT_NODE_HAS_STATUS(IMU, okay) && DT_NODE_HAS_PROP(IMU, irq_gpios))

#if HAS_IMU
#define REG_WHO_AM_I 0x0F
#define REG_CTRL1_XL 0x10
#define REG_CTRL3_C 0x12
#define REG_CTRL6_C 0x15
#define REG_WAKE_UP_SRC 0x1B
#define REG_TAP_CFG 0x58
#define REG_WAKE_UP_THS 0x5B
#define REG_WAKE_UP_DUR 0x5C
#define REG_MD1_CFG 0x5E

#define WHO_AM_I_VALUE 0x6A
#define CTRL1_XL_26HZ_2G 0x20          /* ODR_XL 26 Hz, FS_XL +-2 g */
#define CTRL3_C_BDU_IF_INC 0x44        /* block data update, register address auto increment */
#define CTRL6_C_XL_LOW_POWER 0x10      /* XL_HM_MODE: the accelerometer's high performance mode off */
#define TAP_CFG_INTERRUPTS_ENABLE 0x80 /* the embedded functions on, slope filter */
#define MD1_CFG_INT1_WU 0x20           /* the wake up event on INT1 */

static const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(IMU);
static const struct gpio_dt_spec irq = GPIO_DT_SPEC_GET(IMU, irq_gpios);
static struct gpio_callback irq_cb;
static atomic_t moved;

static void on_irq(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	atomic_set(&moved, 1);
	mf_port_wake(MF_WAKE_MOTION);
}

static int write(uint8_t reg, uint8_t v)
{
	return i2c_reg_write_byte_dt(&bus, reg, v);
}

int mf_port_motion_init(void)
{
	uint8_t id = 0, clear;
	int rc;

	if (!i2c_is_ready_dt(&bus) || !gpio_is_ready_dt(&irq)) {
		return -ENODEV;
	}
	rc = i2c_reg_read_byte_dt(&bus, REG_WHO_AM_I, &id);
	if (rc != 0 || id != WHO_AM_I_VALUE) {
		LOG_WRN("no LSM6DS3TR-C answered (rc %d, id 0x%02x)", rc, id);
		return -ENODEV;
	}
	rc = write(REG_CTRL3_C, CTRL3_C_BDU_IF_INC);
	rc |= write(REG_CTRL6_C, CTRL6_C_XL_LOW_POWER);
	rc |= write(REG_TAP_CFG, TAP_CFG_INTERRUPTS_ENABLE);
	rc |= write(REG_WAKE_UP_THS, CONFIG_MF_MOTION_WAKE_THS & 0x3F);
	rc |= write(REG_WAKE_UP_DUR, 0);
	rc |= write(REG_MD1_CFG, MD1_CFG_INT1_WU);
	rc |= write(REG_CTRL1_XL, CTRL1_XL_26HZ_2G);                 /* last: the sensor starts measuring with everything set */
	(void)i2c_reg_read_byte_dt(&bus, REG_WAKE_UP_SRC, &clear);   /* reading clears a pending event */
	if (rc != 0) {
		LOG_WRN("LSM6DS3TR-C setup failed");
		return -EIO;
	}
	if (gpio_pin_configure_dt(&irq, GPIO_INPUT) != 0) {
		return -EIO;
	}
	gpio_init_callback(&irq_cb, on_irq, BIT(irq.pin));
	if (gpio_add_callback(irq.port, &irq_cb) != 0 || gpio_pin_interrupt_configure_dt(&irq, GPIO_INT_EDGE_TO_ACTIVE) != 0) {
		return -EIO;
	}
	LOG_INF("motion: LSM6DS3TR-C wake up threshold %d/64 of full scale", CONFIG_MF_MOTION_WAKE_THS);
	return 0;
}

bool mf_port_motion_poll(void *ctx)
{
	uint8_t clear;

	ARG_UNUSED(ctx);
	if (!atomic_cas(&moved, 1, 0)) {
		return false;
	}
	(void)i2c_reg_read_byte_dt(&bus, REG_WAKE_UP_SRC, &clear);
	return true;
}
#else
int mf_port_motion_init(void)
{
	return -ENODEV;
}

bool mf_port_motion_poll(void *ctx)
{
	ARG_UNUSED(ctx);
	return false;
}
#endif
