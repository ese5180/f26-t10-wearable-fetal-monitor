/* See smp_bt_client.h. */

#include "smp_bt_client.h"

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/mgmt/mcumgr/transport/smp.h>
#include <zephyr/mgmt/mcumgr/smp/smp_client.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/dfu_smp.h>
/* smp_rx_req(): Zephyr's transports hand received packets to SMP with it */
#include <mgmt/mcumgr/transport/smp_internal.h>

#include "link.h"

LOG_MODULE_REGISTER(smp_bt_client, LOG_LEVEL_INF);

#define SMP_HDR_SIZE 8

/* This transport registers as SMP_SERIAL_TRANSPORT because dfu_target_smp
 * looks its transport up by that type (see smp_bt_client.h). Zephyr's UART
 * SMP transport registers the same type, and only one transport per type
 * is kept, so XIAO updates could silently go to the UART instead.
 */
BUILD_ASSERT(!IS_ENABLED(CONFIG_MCUMGR_TRANSPORT_UART),
	     "CONFIG_MCUMGR_TRANSPORT_UART takes the SMP type XIAO updates use "
	     "(see src/ble/smp_bt_client.c)");

static struct smp_transport transport;
static struct smp_client_transport_entry transport_entry;

/* The XIAO requests go to. conn holds a reference while bound. */
static struct k_spinlock bound_lock;
static struct bt_conn *bound_conn;
static uint16_t bound_handle;

/* Response being reassembled from notifications (BT RX thread only) */
static struct net_buf *rx_buf;

static struct bt_conn *bound_conn_get(uint16_t *handle)
{
	struct bt_conn *conn = NULL;
	k_spinlock_key_t key = k_spin_lock(&bound_lock);

	if (bound_conn != NULL) {
		conn = bt_conn_ref(bound_conn);
		*handle = bound_handle;
	}
	k_spin_unlock(&bound_lock, key);
	return conn;
}

/* SMP work queue: send one request, split into ATT-MTU-sized writes. */
static int transport_output(struct net_buf *nb)
{
	uint16_t handle = 0;
	struct bt_conn *conn = bound_conn_get(&handle);
	int err = 0;

	if (conn == NULL) {
		err = -ENOTCONN;
		goto out;
	}

	const uint16_t frag = bt_gatt_get_mtu(conn) - 3;

	for (uint16_t off = 0; off < nb->len && !err; off += frag) {
		uint16_t len = MIN(frag, nb->len - off);

		/* Wait for TX buffers instead of failing the whole request */
		for (int tries = 0; tries < 100; tries++) {
			err = bt_gatt_write_without_response(conn, handle, &nb->data[off], len,
							     false);
			if (err != -ENOMEM) {
				break;
			}
			k_sleep(K_MSEC(10));
		}
	}
	bt_conn_unref(conn);

out:
	if (err) {
		LOG_WRN("SMP request not sent (err %d)", err);
	}
	smp_packet_free(nb);
	return err;
}

static uint16_t transport_get_mtu(const struct net_buf *nb)
{
	ARG_UNUSED(nb);
	/* Requests are split into ATT writes, so the limit is our buffer size */
	return CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE;
}

int smp_bt_client_init(void)
{
	int err;

	transport.functions.output = transport_output;
	transport.functions.get_mtu = transport_get_mtu;

	err = smp_transport_init(&transport);
	if (err) {
		return err;
	}

	transport_entry.smpt = &transport;
	transport_entry.smpt_type = SMP_SERIAL_TRANSPORT;
	smp_client_transport_register(&transport_entry);

	/* Registration silently keeps an earlier transport of the same type
	 * (e.g. a future one the BUILD_ASSERT above doesn't know about)
	 */
	if (smp_client_transport_get(SMP_SERIAL_TRANSPORT) != &transport) {
		LOG_ERR("Another SMP transport has the serial type; XIAO updates disabled");
		return -EEXIST;
	}
	return 0;
}

int smp_bt_client_assign(struct link *link, struct bt_gatt_dm *dm)
{
	const struct bt_gatt_dm_attr *chrc = bt_gatt_dm_char_by_uuid(dm, BT_UUID_DFU_SMP_CHAR);
	const struct bt_gatt_dm_attr *value, *ccc;

	memset(&link->smp, 0, sizeof(link->smp));
	if (chrc == NULL) {
		return -ENOENT;
	}
	value = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_DFU_SMP_CHAR);
	ccc = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_GATT_CCC);
	if (value == NULL || ccc == NULL) {
		return -ENOENT;
	}

	link->smp.value_handle = value->handle;
	link->smp.ccc_handle = ccc->handle;
	return 0;
}

/* BT RX thread: reassemble a response and pass it to Zephyr's SMP stack. */
static uint8_t smp_notify(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
			  const void *data, uint16_t length)
{
	struct link *link = CONTAINER_OF(params, struct link, smp.sub);

	if (data == NULL) {
		params->value_handle = 0;
		return BT_GATT_ITER_STOP;
	}

	k_spinlock_key_t key = k_spin_lock(&bound_lock);
	bool is_bound = (bound_conn == link->conn);

	k_spin_unlock(&bound_lock, key);
	if (!is_bound) {
		return BT_GATT_ITER_CONTINUE;
	}

	if (rx_buf == NULL) {
		rx_buf = smp_packet_alloc();
		if (rx_buf == NULL) {
			LOG_WRN("No buffer for SMP response");
			return BT_GATT_ITER_CONTINUE;
		}
	}

	if (net_buf_tailroom(rx_buf) < length) {
		LOG_WRN("SMP response too long, dropped");
		smp_packet_free(rx_buf);
		rx_buf = NULL;
		return BT_GATT_ITER_CONTINUE;
	}
	net_buf_add_mem(rx_buf, data, length);

	if (rx_buf->len >= SMP_HDR_SIZE) {
		/* Header bytes 2-3: payload length, big endian */
		size_t total = SMP_HDR_SIZE + sys_get_be16(&rx_buf->data[2]);

		if (rx_buf->len >= total) {
			struct net_buf *nb = rx_buf;

			rx_buf = NULL;
			smp_rx_req(&transport, nb);
		}
	}
	return BT_GATT_ITER_CONTINUE;
}

static void smp_subscribed(struct bt_conn *conn, uint8_t err,
			   struct bt_gatt_subscribe_params *params)
{
	struct link *link = CONTAINER_OF(params, struct link, smp.sub);

	link->smp.subscribed = (err == 0);
	link->smp.subscribe_done(link, err ? -EIO : 0);
}

int smp_bt_client_subscribe(struct link *link, void (*done)(struct link *link, int err))
{
	if (link->smp.value_handle == 0) {
		return -ENOENT;
	}
	link->smp.subscribe_done = done;
	link->smp.sub.notify = smp_notify;
	link->smp.sub.subscribe = smp_subscribed;
	link->smp.sub.value = BT_GATT_CCC_NOTIFY;
	link->smp.sub.value_handle = link->smp.value_handle;
	link->smp.sub.ccc_handle = link->smp.ccc_handle;

	int err = bt_gatt_subscribe(link->conn, &link->smp.sub);

	if (err == -EALREADY) {
		link->smp.subscribed = true;
		done(link, 0);
		return 0;
	}
	return err;
}

bool smp_bt_client_available(const struct link *link)
{
	/* Without the subscription, SMP responses would never arrive */
	return link->smp.subscribed;
}

int smp_bt_client_bind(struct link *link)
{
	if (!smp_bt_client_available(link)) {
		return -ENOTSUP;
	}

	smp_bt_client_unbind();

	k_spinlock_key_t key = k_spin_lock(&bound_lock);

	bound_conn = bt_conn_ref(link->conn);
	bound_handle = link->smp.value_handle;
	k_spin_unlock(&bound_lock, key);
	return 0;
}

void smp_bt_client_unbind(void)
{
	k_spinlock_key_t key = k_spin_lock(&bound_lock);
	struct bt_conn *conn = bound_conn;

	bound_conn = NULL;
	k_spin_unlock(&bound_lock, key);

	if (conn != NULL) {
		bt_conn_unref(conn);
	}
}

void smp_bt_client_link_lost(struct link *link)
{
	k_spinlock_key_t key = k_spin_lock(&bound_lock);
	struct bt_conn *conn = NULL;

	if (bound_conn != NULL && bound_conn == link->conn) {
		conn = bound_conn;
		bound_conn = NULL;
	}
	k_spin_unlock(&bound_lock, key);

	if (conn != NULL) {
		bt_conn_unref(conn);
	}

	/* Runs on the BT RX thread, like smp_notify(), so this is safe */
	if (rx_buf != NULL) {
		smp_packet_free(rx_buf);
		rx_buf = NULL;
	}
}
