#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "mf_diag_gatt.h"
#include "mf_gatt.h"
#include "mf_perm_zephyr.h"
#include "mf_zephyr.h"

#define DIAG_EXPAND(...) BT_UUID_128_ENCODE(__VA_ARGS__)
#define MF_DIAG_UUID(slot) DIAG_EXPAND(MF_GATT_UUID_FIELDS(slot))
#define CTL_MAX 64

static struct bt_uuid_128 svc_uuid = BT_UUID_INIT_128(MF_DIAG_UUID(MF_GATT_SLOT_DIAG_SERVICE));
static struct bt_uuid_128 ctl_uuid = BT_UUID_INIT_128(MF_DIAG_UUID(MF_GATT_SLOT_DIAG_CONTROL));
static struct bt_uuid_128 res_uuid = BT_UUID_INIT_128(MF_DIAG_UUID(MF_GATT_SLOT_DIAG_RESULTS));
static struct bt_uuid_128 str_uuid = BT_UUID_INIT_128(MF_DIAG_UUID(MF_GATT_SLOT_DIAG_STREAM));

static mf_diag_ctl_fn handler;
static void *handler_ctx;
static bool res_on, str_on;
static atomic_t sent;

void mf_diag_gatt_set_handler(mf_diag_ctl_fn fn, void *ctx)
{
	handler_ctx = ctx;
	handler = fn;
}

static ssize_t on_control(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset,
			  uint8_t flags)
{
	char line[CTL_MAX];

	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(flags);
	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	len = MIN(len, CTL_MAX - 1);
	memcpy(line, buf, len);
	while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
		len--;
	}
	line[len] = '\0';
	if (handler && len) {
		handler(line, handler_ctx);
	}
	return len;
}

static void res_ccc(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	res_on = value == BT_GATT_CCC_NOTIFY;
}

static void str_ccc(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	str_on = value == BT_GATT_CCC_NOTIFY;
}

BT_GATT_SERVICE_DEFINE(diag_svc, BT_GATT_PRIMARY_SERVICE(&svc_uuid),
		       BT_GATT_CHARACTERISTIC(&ctl_uuid.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP, MF_PERM_WRITE, NULL,
					      on_control, NULL),
		       BT_GATT_CHARACTERISTIC(&res_uuid.uuid, BT_GATT_CHRC_NOTIFY, MF_PERM_NOTIFY_VALUE, NULL, NULL, NULL),
		       BT_GATT_CCC(res_ccc, MF_PERM_CCC),
		       BT_GATT_CHARACTERISTIC(&str_uuid.uuid, BT_GATT_CHRC_NOTIFY, MF_PERM_NOTIFY_VALUE, NULL, NULL, NULL),
		       BT_GATT_CCC(str_ccc, MF_PERM_CCC));

/* attrs: 0 service, 1 and 2 control, 3 and 4 results, 5 its CCC, 6 and 7 stream, 8 its CCC */
#define RES_ATTR (&diag_svc.attrs[4])
#define STR_ATTR (&diag_svc.attrs[7])

static void count_sent(struct bt_conn *conn, void *user_data)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(user_data);
	atomic_inc(&sent);
}

static void mtu_of(struct bt_conn *conn, void *data)
{
	size_t *mtu = data;

	*mtu = bt_gatt_get_mtu(conn);
}

size_t mf_diag_gatt_mtu(void)
{
	size_t mtu = 23;

	bt_conn_foreach(BT_CONN_TYPE_LE, mtu_of, &mtu);
	return mtu;
}

int mf_diag_gatt_send(const char *text, size_t len)
{
	size_t piece = mf_diag_gatt_mtu() - 3, at = 0;

	if (!res_on) {
		return -ENOTCONN;
	}
	while (at < len) {
		size_t n = MIN(piece, len - at);
		int rc = bt_gatt_notify(NULL, RES_ATTR, text + at, (uint16_t)n);

		if (rc == -ENOMEM) {
			k_sleep(K_MSEC(5));                    /* the radio has not drained its queue yet */
			continue;
		}
		if (rc != 0) {
			return rc;
		}
		at += n;
	}
	return 0;
}

int mf_diag_gatt_stream(uint32_t counter, size_t len)
{
	uint8_t buf[244] = {0};
	struct bt_gatt_notify_params p = {.attr = STR_ATTR, .data = buf, .func = count_sent};

	if (!str_on) {
		return -ENOTCONN;
	}
	len = MIN(MAX(len, (size_t)4), sizeof(buf));
	memcpy(buf, &counter, sizeof(counter));
	p.len = (uint16_t)len;
	return bt_gatt_notify_cb(NULL, &p);
}

uint32_t mf_diag_gatt_take_sent(void)
{
	return (uint32_t)atomic_set(&sent, 0);
}
