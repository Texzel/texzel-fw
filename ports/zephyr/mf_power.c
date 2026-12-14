/*
 * Interface 5 on a board: battery level and the charger.
 *
 * The board says how, in its `/zephyr,user` node (all optional; without them the board reports "cannot sense" and "not charging"):
 *
 *   io-channels = <&adc 7>;                      the battery through a divider
 *   battery-divider = <1510 510>;                 millivolts at the battery = pin millivolts * first / second
 *   battery-enable-gpios = <&gpio0 14 GPIO_ACTIVE_LOW>;   switches the divider on for a reading
 *   charging-gpios = <&gpio0 17 GPIO_ACTIVE_LOW>;         active while the charger is charging
 *   charger = <&npm1300_charger>;                 a Nordic nPM1300 charger (the Clip): the battery voltage from its fuel gauge
 *                                                 channel, and charging from its status bits or USB power present
 */
#include <errno.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

#include "mf_zephyr.h"
#ifdef CONFIG_MF_FUEL_GAUGE
#include "mf_fuel_gauge.h"
#endif

#define USER_NODE DT_PATH(zephyr_user)
#define HAS_PMIC DT_NODE_HAS_PROP(USER_NODE, charger)
/* a board with a PMIC charger reads the battery from it, whatever else its devicetree offers */
#define HAS_ADC (DT_NODE_HAS_PROP(USER_NODE, io_channels) && !HAS_PMIC)
#define HAS_ENABLE (DT_NODE_HAS_PROP(USER_NODE, battery_enable_gpios) && !HAS_PMIC)
#define HAS_CHARGING (DT_NODE_HAS_PROP(USER_NODE, charging_gpios) && !HAS_PMIC)

#if HAS_PMIC
#include <zephyr/drivers/sensor/npm13xx_charger.h>

static const struct device *const pmic = DEVICE_DT_GET(DT_PHANDLE(USER_NODE, charger));

/* The nPM1300's charger status register, as Seeed's application reads it: 1 complete, 2 trickle, 3 constant current, 4 constant voltage */
#define PMIC_STATUS_ACTIVE (BIT(1) | BIT(2) | BIT(3) | BIT(4))
#endif

#if HAS_ADC
static const struct adc_dt_spec adc_ch = ADC_DT_SPEC_GET_BY_IDX(USER_NODE, 0);
#if DT_NODE_HAS_PROP(USER_NODE, battery_divider)
#define DIV_MUL DT_PROP_BY_IDX(USER_NODE, battery_divider, 0)
#define DIV_DIV DT_PROP_BY_IDX(USER_NODE, battery_divider, 1)
#else
#define DIV_MUL 1
#define DIV_DIV 1
#endif
#endif

#if HAS_ENABLE
static const struct gpio_dt_spec enable = GPIO_DT_SPEC_GET(USER_NODE, battery_enable_gpios);
#endif
#if HAS_CHARGING
static const struct gpio_dt_spec chg = GPIO_DT_SPEC_GET(USER_NODE, charging_gpios);
#endif

#if HAS_ADC || HAS_PMIC
/* A lithium cell at rest: millivolts against percent. Between the points the line is straight. */
static const struct {
	int mv, pct;
} curve[] = {{3300, 0}, {3500, 5}, {3600, 12}, {3700, 25}, {3750, 38}, {3800, 50}, {3870, 62}, {3950, 75}, {4050, 90}, {4150, 100}};

static int mv_to_pct(int mv)
{
	if (mv <= curve[0].mv) {
		return 0;
	}
	for (size_t i = 1; i < ARRAY_SIZE(curve); i++) {
		if (mv <= curve[i].mv) {
			int span = curve[i].mv - curve[i - 1].mv;

			return curve[i - 1].pct + (curve[i].pct - curve[i - 1].pct) * (mv - curve[i - 1].mv) / span;
		}
	}
	return 100;
}

#endif

/* The battery in millivolts, or -1 when the board cannot sense it. */
int mf_port_battery_mv(void)
{
#if HAS_PMIC
	struct sensor_value v;

	if (!device_is_ready(pmic) || sensor_sample_fetch(pmic) != 0 || sensor_channel_get(pmic, SENSOR_CHAN_GAUGE_VOLTAGE, &v) != 0) {
		return -1;
	}
	return v.val1 * 1000 + v.val2 / 1000;                     /* volts and millionths */
#elif HAS_ADC
	int16_t raw = 0;
	int32_t mv;
	struct adc_sequence seq = {.buffer = &raw, .buffer_size = sizeof(raw)};
	int rc;

#if HAS_ENABLE
	gpio_pin_set_dt(&enable, 1);
	k_sleep(K_MSEC(2));
#endif
	adc_sequence_init_dt(&adc_ch, &seq);
	rc = adc_read_dt(&adc_ch, &seq);
#if HAS_ENABLE
	gpio_pin_set_dt(&enable, 0);
#endif
	if (rc != 0) {
		return -1;
	}
	mv = raw;
	if (adc_raw_to_millivolts_dt(&adc_ch, &mv) != 0) {
		return -1;
	}
	return (int)(mv * DIV_MUL / DIV_DIV);
#else
	return -1;
#endif
}

#if HAS_PMIC && defined(CONFIG_MF_FUEL_GAUGE)
/* the percent comes from the model of the cell (mf_fuel_gauge.h). The voltage curve stays as the fallback while the model has no
 * reading (the library failed to start, the charger did not answer). */
static bool busy;
static int64_t fg_ref_ms;

void mf_port_power_set_active(bool active)
{
	busy = active;
}

static int read_sample(mf_fg_sample_t *s)
{
	struct sensor_value v;
	int32_t status = 0;

	if (!device_is_ready(pmic) || sensor_sample_fetch(pmic) != 0 || sensor_channel_get(pmic, SENSOR_CHAN_GAUGE_VOLTAGE, &v) != 0) {
		return -EIO;
	}
	s->mv = (int)sensor_value_to_milli(&v);
	if (sensor_channel_get(pmic, SENSOR_CHAN_GAUGE_AVG_CURRENT, &v) != 0) {
		return -EIO;
	}
	s->ma_into_cell = (int)sensor_value_to_milli(&v);           /* the driver: negative while discharging, as the struct says */
	if (sensor_channel_get(pmic, SENSOR_CHAN_GAUGE_TEMP, &v) != 0) {
		return -EIO;
	}
	s->temp_dc = (int)(sensor_value_to_milli(&v) / 100);
	if (sensor_channel_get(pmic, SENSOR_CHAN_NPM13XX_CHARGER_STATUS, &v) == 0) {
		status = v.val1;
	}
	s->charge = (status & BIT(1)) ? MF_FG_CHARGE_COMPLETE : (status & BIT(2)) ? MF_FG_CHARGE_TRICKLE : (status & BIT(3)) ? MF_FG_CHARGE_CC :
		    (status & BIT(4)) ? MF_FG_CHARGE_CV : MF_FG_CHARGE_IDLE;
	s->vbus = sensor_attr_get(pmic, SENSOR_CHAN_NPM13XX_CHARGER_VBUS_STATUS, SENSOR_ATTR_NPM13XX_CHARGER_VBUS_PRESENT, &v) == 0 && v.val1 != 0;
	s->idle = !busy && s->charge == MF_FG_CHARGE_IDLE && !s->vbus;
	return 0;
}

static int battery_pct(void *ctx)
{
	mf_fg_sample_t s;
	int64_t now = k_uptime_get();
	int pct;

	ARG_UNUSED(ctx);
	if (read_sample(&s) != 0) {
		return -1;
	}
	if (!mf_fg_running()) {
		if (mf_fg_init(&s, 220) != 0) {                      /* 220 mA: the charger's current in Seeed's devicetree */
			return mv_to_pct(s.mv);
		}
		fg_ref_ms = now;
	}
	pct = mf_fg_update(&s, (uint32_t)MAX(now - fg_ref_ms, 1));
	fg_ref_ms = now;
	return pct < 0 ? mv_to_pct(s.mv) : pct;
}
#else
void mf_port_power_set_active(bool active)
{
	ARG_UNUSED(active);
}

static int battery_pct(void *ctx)
{
#if HAS_ADC || HAS_PMIC
	int mv = mf_port_battery_mv();

	ARG_UNUSED(ctx);
	return mv < 0 ? -1 : mv_to_pct(mv);
#else
	ARG_UNUSED(ctx);
	return -1;
#endif
}
#endif /* HAS_PMIC && CONFIG_MF_FUEL_GAUGE */

static bool charging(void *ctx)
{
	ARG_UNUSED(ctx);
#if HAS_PMIC
	struct sensor_value v;

	if (!device_is_ready(pmic)) {
		return false;
	}
	/* charging is the status register showing a charge in progress; USB power alone (a full cell) is not charging, but the upload policy
	 * "while charging" also wants the wearable on a cable, so USB power present counts */
	if (sensor_attr_get(pmic, SENSOR_CHAN_NPM13XX_CHARGER_VBUS_STATUS, SENSOR_ATTR_NPM13XX_CHARGER_VBUS_PRESENT, &v) == 0 && v.val1 != 0) {
		return true;
	}
	return sensor_sample_fetch(pmic) == 0 && sensor_channel_get(pmic, SENSOR_CHAN_NPM13XX_CHARGER_STATUS, &v) == 0 &&
	       (v.val1 & PMIC_STATUS_ACTIVE) != 0;
#elif HAS_CHARGING
	return gpio_pin_get_dt(&chg) > 0;
#else
	return false;
#endif
}

void mf_port_power_init(mf_power_t *p)
{
#if HAS_ADC
	if (adc_is_ready_dt(&adc_ch)) {
		(void)adc_channel_setup_dt(&adc_ch);
	}
#endif
#if HAS_ENABLE
	if (gpio_is_ready_dt(&enable)) {
		(void)gpio_pin_configure_dt(&enable, GPIO_OUTPUT_INACTIVE);
	}
#endif
#if HAS_CHARGING
	if (gpio_is_ready_dt(&chg)) {
		(void)gpio_pin_configure_dt(&chg, GPIO_INPUT);
	}
#endif
	p->ctx = NULL;
	p->battery_pct = battery_pct;
	p->charging = charging;
#if DT_NODE_HAS_PROP(USER_NODE, button_gpios) && defined(CONFIG_POWEROFF)
	p->power_off = mf_port_power_off;                 /* the wake is the button, set in mf_indicators.c */
#endif
}
