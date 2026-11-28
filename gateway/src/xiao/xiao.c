/* See xiao.h. */

#include "xiao.h"

#include <string.h>
#include <zephyr/logging/log.h>

#include "../ble/mds_client.h"

LOG_MODULE_REGISTER(xiao, LOG_LEVEL_INF);

static struct xiao xiaos[XIAO_SLOTS];
static K_MUTEX_DEFINE(registry_lock);

void xiao_registry_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(xiaos); i++) {
		k_work_init_delayable(&xiaos[i].stream_work, mds_client_stream_work);
	}
}

void xiao_lock(void)
{
	k_mutex_lock(&registry_lock, K_FOREVER);
}

void xiao_unlock(void)
{
	k_mutex_unlock(&registry_lock);
}

/* A disconnected record that has nothing left to do can be reused. */
static bool forgettable(const struct xiao *dev)
{
	return dev->link == NULL && atomic_get(&dev->pins) == 0 &&
	       atomic_get((atomic_t *)&dev->relay.queued) == 0 &&
	       !vitals_pending((struct xiao *)dev) && xiao_ota_can_forget(dev);
}

/* The record this XIAO had before (it is reconnecting), if any. */
static struct xiao *find_by_serial(const char *serial)
{
	for (size_t i = 0; i < ARRAY_SIZE(xiaos); i++) {
		if (xiaos[i].in_use && strcmp(xiaos[i].id.serial, serial) == 0) {
			return &xiaos[i];
		}
	}
	return NULL;
}

/* A record for a XIAO seen for the first time: an unused slot, or else
 * another XIAO's record that it no longer needs (see forgettable()).
 */
static struct xiao *alloc_record(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(xiaos); i++) {
		if (!xiaos[i].in_use) {
			return &xiaos[i];
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(xiaos); i++) {
		if (forgettable(&xiaos[i])) {
			LOG_INF("Forgetting XIAO %s", xiaos[i].id.serial);
			return &xiaos[i];
		}
	}
	return NULL;
}

static void init_record(struct xiao *dev, const char *serial, const char *project_key)
{
	/* stream_work was initialized at boot. A retry may still be pending from
	 * the previous XIAO; it finds this record's current link, so it's harmless.
	 */
	memset(&dev->id, 0, sizeof(dev->id));
	strncpy(dev->id.serial, serial, sizeof(dev->id.serial) - 1);
	strncpy(dev->id.project_key, project_key, sizeof(dev->id.project_key) - 1);
	relay_queue_init(&dev->relay);
	vitals_queue_init(&dev->vitals);
	memset(&dev->ota, 0, sizeof(dev->ota));
	atomic_set(&dev->pins, 0);
	dev->in_use = true;
}

struct xiao *xiao_on_connect(struct link *link, const char *serial, const char *project_key)
{
	struct xiao *dev;

	xiao_lock();

	dev = find_by_serial(serial);
	if (dev != NULL && dev->link != NULL) {
		LOG_WRN("XIAO %s is already connected", serial);
		dev = NULL;
	} else if (dev != NULL) {
		LOG_INF("XIAO %s reconnected", serial);
	} else {
		dev = alloc_record();
		if (dev != NULL) {
			init_record(dev, serial, project_key);
			LOG_INF("New XIAO %s", serial);
		} else {
			LOG_WRN("No room for XIAO %s", serial);
		}
	}

	if (dev != NULL) {
		dev->link = link;
		relay_connected(&dev->relay);
	}

	xiao_unlock();
	return dev;
}

void xiao_on_disconnect(struct xiao *dev)
{
	xiao_lock();
	dev->link = NULL;
	xiao_unlock();
}

struct xiao *xiao_pin_next(int *pos)
{
	struct xiao *found = NULL;

	xiao_lock();
	for (int i = *pos + 1; i < (int)ARRAY_SIZE(xiaos); i++) {
		if (xiaos[i].in_use) {
			found = &xiaos[i];
			atomic_inc(&found->pins);
			*pos = i;
			break;
		}
	}
	xiao_unlock();

	return found;
}

void xiao_unpin(struct xiao *dev)
{
	atomic_dec(&dev->pins);
}

size_t xiao_connected_count(void)
{
	size_t count = 0;

	xiao_lock();
	for (size_t i = 0; i < ARRAY_SIZE(xiaos); i++) {
		if (xiaos[i].in_use && xiaos[i].link != NULL) {
			count++;
		}
	}
	xiao_unlock();

	return count;
}

bool xiao_stream_wanted(struct xiao *dev)
{
	/* During an update the BLE link belongs to the image upload */
	return !atomic_get(&dev->relay.paused) && dev->ota.state != XIAO_OTA_ACTIVE;
}

void xiao_stream_changed(struct xiao *dev)
{
	/* Run now, replacing any pending retry */
	k_work_reschedule(&dev->stream_work, K_NO_WAIT);
}
