/*
 * Interface 3 on native_sim: a Bluetooth link held in memory.
 *
 * There is no radio. BabbleSim could carry a real controller, but it is a separate simulator (a 2 GB source tree and its own build) and
 * what it would prove is Zephyr's host stack, not this firmware. This stand in keeps the same shape as ports/zephyr/mf_ble_gatt.c: the
 * core asks for an advertising interval, a relay connects, writes a whole message and receives notifications. A test plays the relay
 * through mf_sim_ble_*() (mf_zephyr.h), so the application's session logic runs as it does on a board.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "mf_adv_keep.h"
#include "mf_zephyr.h"

#define QUEUE 16
#define ADV_RETRY_MS 100                   /* the same as ports/zephyr/mf_ble_gatt.c */
#define DATA_QUEUE 8                       /* frames the link holds before the stack says it has no room, as a controller's buffers do */

static struct {
	bool connected;
	mf_adv_keep_t keep;                   /* the same advertising rule as the board's port (core/mf_adv_keep.h) */
	bool held;                            /* the stack still holds the disconnected connection: no room to advertise */
	uint32_t release_ms;
	bool report;
	struct k_work_delayable release_work, retry_work;
	struct k_mutex keep_lock;
	size_t mtu;                          /* the ATT MTU: a notification carries MTU - 3 bytes */
	mf_port_ble_events_t ev;
	struct {
		uint8_t data[MF_PORT_MSG_MAX];
		size_t len;
	} q[QUEUE];
	unsigned int head, count;
	struct {
		uint8_t data[MF_PORT_MSG_MAX];
		size_t len;
	} dq[DATA_QUEUE];
	unsigned int dhead, dcount;
	struct k_spinlock lock;
	/* pairing (core/mf_pair.h): the stand in keeps one bond across an application restart, as the flash does on a board. It starts
	 * bonded, so the tests that are not about pairing see the advertisement a bonded recorder makes. */
	atomic_t window;                      /* the core's window is open */
	atomic_t pending;                     /* a phone asked to pair and the owner's answer is awaited */
	atomic_t bonded;
	atomic_t unpairs;
} sim = {.mtu = 247, .release_ms = 5, .report = true, .bonded = ATOMIC_INIT(1)};

void mf_port_ble_set_events(const mf_port_ble_events_t *ev)
{
	sim.ev = *ev;
}

static mf_adv_result_t adv_start(void *ctx, uint32_t interval_ms)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(interval_ms);
	return sim.held ? MF_ADV_BUSY : MF_ADV_OK;           /* -ENOMEM on the real stack */
}

static void adv_stop(void *ctx)
{
	ARG_UNUSED(ctx);
}

/* Call with keep_lock held. */
static void settled(void)
{
	if (mf_adv_keep_retry_pending(&sim.keep)) {
		k_work_reschedule(&sim.retry_work, K_MSEC(ADV_RETRY_MS));
	}
}

static void retry_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	k_mutex_lock(&sim.keep_lock, K_FOREVER);
	mf_adv_keep_retry(&sim.keep);
	settled();
	k_mutex_unlock(&sim.keep_lock);
}

static void release_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	k_mutex_lock(&sim.keep_lock, K_FOREVER);
	sim.held = false;
	if (sim.report) {
		mf_adv_keep_recycled(&sim.keep);          /* bt_conn_cb.recycled */
		settled();
	}
	k_mutex_unlock(&sim.keep_lock);
}

static bool adv_fails;                    /* a test: the controller refuses to advertise (the self test of a trial boot) */

void mf_sim_ble_fail_advertise(bool fail)
{
	adv_fails = fail;
}

static int advertise(void *ctx, uint32_t interval_ms)
{
	int rc;

	ARG_UNUSED(ctx);
	if (adv_fails) {
		return -EIO;
	}
	k_mutex_lock(&sim.keep_lock, K_FOREVER);
	rc = mf_adv_keep_want(&sim.keep, interval_ms);
	settled();
	k_mutex_unlock(&sim.keep_lock);
	return rc;
}

void mf_sim_ble_set_recycle(uint32_t release_ms, bool report)
{
	sim.release_ms = release_ms;
	sim.report = report;
}

static int notify(void *ctx, const uint8_t *msg, size_t len)
{
	k_spinlock_key_t key;
	unsigned int slot;

	ARG_UNUSED(ctx);
	if (!sim.connected) {
		return -ENOTCONN;
	}
	if (len == 0 || len > MF_PORT_MSG_MAX) {
		return -EINVAL;
	}
	key = k_spin_lock(&sim.lock);
	if (sim.count == QUEUE) {
		k_spin_unlock(&sim.lock, key);
		return -ENOMEM;
	}
	slot = (sim.head + sim.count++) % QUEUE;
	memcpy(sim.q[slot].data, msg, len);
	sim.q[slot].len = len;
	k_spin_unlock(&sim.lock, key);
	return 0;
}

static int notify_data(void *ctx, const uint8_t *frame, size_t len)
{
	k_spinlock_key_t key;
	unsigned int slot;

	ARG_UNUSED(ctx);
	if (!sim.connected) {
		return -ENOTCONN;
	}
	if (len == 0 || len > sim.mtu - 3 || len > MF_PORT_MSG_MAX) {
		return -EMSGSIZE;
	}
	key = k_spin_lock(&sim.lock);
	if (sim.dcount == DATA_QUEUE) {
		k_spin_unlock(&sim.lock, key);
		return -ENOMEM;
	}
	slot = (sim.dhead + sim.dcount++) % DATA_QUEUE;
	memcpy(sim.dq[slot].data, frame, len);
	sim.dq[slot].len = len;
	k_spin_unlock(&sim.lock, key);
	return 0;
}

static size_t data_max(void *ctx)
{
	ARG_UNUSED(ctx);
	return sim.mtu - 3;
}

static bool connected(void *ctx)
{
	ARG_UNUSED(ctx);
	return sim.connected;
}

static uint8_t mfg[31];
static size_t mfg_len;

static int set_mfg(void *ctx, const uint8_t *ad, size_t len)
{
	ARG_UNUSED(ctx);
	if (len > sizeof(mfg)) {
		return -EINVAL;
	}
	memcpy(mfg, ad, len);
	mfg_len = len;
	return 0;
}

size_t mf_sim_ble_mfg(uint8_t *buf, size_t cap)
{
	size_t n = MIN(cap, mfg_len);

	memcpy(buf, mfg, n);
	return n;
}

static void pair_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	atomic_set(&sim.window, open ? 1 : 0);
}

static void pair_decide(void *ctx, bool accept)
{
	ARG_UNUSED(ctx);
	if (!atomic_cas(&sim.pending, 1, 0)) {
		return;
	}
	if (accept) {
		atomic_set(&sim.bonded, 1);
	}
	if (sim.ev.pair_done) {
		sim.ev.pair_done(accept, sim.ev.ctx);
	}
}

static int unpair_all(void *ctx)
{
	ARG_UNUSED(ctx);
	atomic_set(&sim.bonded, 0);
	atomic_inc(&sim.unpairs);
	if (sim.connected) {
		mf_sim_ble_disconnect();
	}
	return 0;
}

static bool bonded(void *ctx)
{
	ARG_UNUSED(ctx);
	return atomic_get(&sim.bonded) != 0;
}

bool mf_sim_ble_pair(void)
{
	if (!atomic_get(&sim.window)) {
		return false;                         /* pairing_accept of the real port refuses it */
	}
	atomic_set(&sim.pending, 1);
	if (sim.ev.pair_request) {
		sim.ev.pair_request(sim.ev.ctx);
	}
	return true;
}

bool mf_sim_ble_bonded(void)
{
	return atomic_get(&sim.bonded) != 0;
}

void mf_sim_ble_set_bonded(bool bonded_now)
{
	atomic_set(&sim.bonded, bonded_now ? 1 : 0);
}

bool mf_sim_ble_window(void)
{
	return atomic_get(&sim.window) != 0;
}

unsigned int mf_sim_ble_unpairs(void)
{
	return (unsigned int)atomic_get(&sim.unpairs);
}

int mf_port_ble_init(mf_ble_t *b)
{
	const mf_adv_keep_ops_t ops = {.start = adv_start, .stop = adv_stop};

	static bool inited;                   /* the application restarts in the tests: a queued work item must not be initialised again */

	if (!inited) {
		k_mutex_init(&sim.keep_lock);
		k_work_init_delayable(&sim.release_work, release_fn);
		k_work_init_delayable(&sim.retry_work, retry_fn);
		inited = true;
	}
	(void)k_work_cancel_delayable(&sim.release_work);
	(void)k_work_cancel_delayable(&sim.retry_work);
	sim.held = false;
	mf_adv_keep_init(&sim.keep, &ops);
	b->set_mfg = set_mfg;
	b->ctx = NULL;
	b->advertise = advertise;
	b->notify = notify;
	b->notify_data = notify_data;
	b->data_max = data_max;
	b->connected = connected;
	b->pair_window = pair_window;
	b->pair_decide = pair_decide;
	b->unpair_all = unpair_all;
	b->bonded = bonded;
	atomic_set(&sim.window, 0);                   /* a restart closes the window and drops a pairing in progress; the bond stays */
	atomic_set(&sim.pending, 0);
	return 0;
}

void mf_sim_ble_connect(const char *peer)
{
	k_mutex_lock(&sim.keep_lock, K_FOREVER);
	sim.connected = true;
	mf_adv_keep_connected(&sim.keep);       /* a controller does not advertise while it holds a link */
	(void)k_work_cancel_delayable(&sim.retry_work);
	k_mutex_unlock(&sim.keep_lock);
	if (sim.ev.connected) {
		sim.ev.connected(peer, sim.ev.ctx);
	}
}

void mf_sim_ble_disconnect(void)
{
	k_spinlock_key_t key = k_spin_lock(&sim.lock);

	sim.dcount = 0;                         /* what the link had not delivered is gone, as on a real disconnect */
	k_spin_unlock(&sim.lock, key);
	k_mutex_lock(&sim.keep_lock, K_FOREVER);
	sim.connected = false;
	sim.held = true;                        /* the host keeps the connection until it is recycled */
	mf_adv_keep_disconnected(&sim.keep);
	settled();
	k_mutex_unlock(&sim.keep_lock);
	k_work_reschedule(&sim.release_work, K_MSEC(sim.release_ms));
	if (sim.ev.disconnected) {
		sim.ev.disconnected(sim.ev.ctx);
	}
}

void mf_sim_ble_write(const uint8_t *msg, size_t len)
{
	if (sim.connected && sim.ev.received) {
		sim.ev.received(msg, len, sim.ev.ctx);
	}
}

size_t mf_sim_ble_take(uint8_t *buf, size_t cap)
{
	k_spinlock_key_t key = k_spin_lock(&sim.lock);
	size_t n = 0;

	if (sim.count) {
		n = MIN(cap, sim.q[sim.head].len);
		memcpy(buf, sim.q[sim.head].data, n);
		sim.head = (sim.head + 1) % QUEUE;
		sim.count--;
	}
	k_spin_unlock(&sim.lock, key);
	return n;
}

size_t mf_sim_ble_take_data(uint8_t *buf, size_t cap)
{
	k_spinlock_key_t key = k_spin_lock(&sim.lock);
	size_t n = 0;

	if (sim.dcount) {
		n = MIN(cap, sim.dq[sim.dhead].len);
		memcpy(buf, sim.dq[sim.dhead].data, n);
		sim.dhead = (sim.dhead + 1) % DATA_QUEUE;
		sim.dcount--;
	}
	k_spin_unlock(&sim.lock, key);
	if (n) {
		mf_port_wake(MF_WAKE_BLE);          /* the "frame sent" callback of the real link: there is room again */
	}
	return n;
}

void mf_sim_ble_set_mtu(size_t mtu)
{
	sim.mtu = mtu;
}

uint32_t mf_sim_ble_interval_ms(void)
{
	return mf_adv_keep_running(&sim.keep) ? sim.keep.wanted_ms : 0;
}
