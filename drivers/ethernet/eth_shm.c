/*
 * Copyright (c) 2026 Mario Paja
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Point-to-point Ethernet between two cores over shared memory.
 *
 * The region holds one ring per direction (ring 0: host -> remote, ring 1:
 * remote -> host). Each ring has full-size frame slots, a head written only by
 * its producer and a tail written only by its consumer, so no locking is
 * needed. After producing, a core rings the other one through an IPM channel;
 * the receiver drains the whole ring per doorbell, so a doorbell that is
 * still pending (-EBUSY) can be ignored.
 *
 * The remote starts first (on the STM32MP2 the M33 is started by BL2) and
 * clears the magic; the host resets both rings and then sets it. Frames sent
 * before that are dropped.
 */

#define DT_DRV_COMPAT zephyr_shm_ethernet

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/ipm.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(eth_shm, CONFIG_ETHERNET_LOG_LEVEL);

#define SHM_MAGIC     0x45544853U /* "SHTE" */
#define SLOT_DATA     1536U
#define SLOTS         CONFIG_ETH_SHM_SLOTS
#define READY_POLL_MS 100

struct shm_slot {
	uint32_t len;
	uint8_t data[SLOT_DATA];
};

struct shm_ring {
	uint32_t head;
	uint32_t pad0[15]; /* head and tail on separate 64-byte lines */
	uint32_t tail;
	uint32_t pad1[15];
	struct shm_slot slot[SLOTS];
};

struct shm_layout {
	uint32_t magic;
	uint32_t pad[15];
	struct shm_ring ring[2];
};

struct eth_shm_config {
	struct net_eth_mac_config mac_cfg;
	struct shm_layout *shm;
	size_t shm_size;
	const struct device *ipm;
	uint32_t channel;
	bool host;
};

struct eth_shm_data {
	struct net_if *iface;
	uint8_t mac[NET_ETH_ADDR_LEN];
	struct k_work rx_work;
	struct k_work_delayable ready_work;
	const struct device *dev;
};

#define RD(x)    (*(volatile uint32_t *)&(x))
#define WR(x, v) (*(volatile uint32_t *)&(x) = (v))

static struct shm_ring *tx_ring(const struct eth_shm_config *cfg)
{
	return &cfg->shm->ring[cfg->host ? 0 : 1];
}

static struct shm_ring *rx_ring(const struct eth_shm_config *cfg)
{
	return &cfg->shm->ring[cfg->host ? 1 : 0];
}

static bool link_ready(const struct eth_shm_config *cfg)
{
	return RD(cfg->shm->magic) == SHM_MAGIC;
}

static void ring_doorbell(const struct eth_shm_config *cfg)
{
	int ret = ipm_send(cfg->ipm, 0, cfg->channel, NULL, 0);

	/* -EBUSY: the previous doorbell is still pending, the peer drains everything */
	if ((ret != 0) && (ret != -EBUSY)) {
		LOG_WRN("doorbell failed: %d", ret);
	}
}

static int eth_shm_send(const struct device *dev, struct net_pkt *pkt)
{
	const struct eth_shm_config *cfg = dev->config;
	struct shm_ring *ring = tx_ring(cfg);
	size_t len = net_pkt_get_len(pkt);
	uint32_t head = RD(ring->head);
	struct shm_slot *slot;

	if (!link_ready(cfg)) {
		return -ENETDOWN;
	}
	if (len > SLOT_DATA) {
		return -EMSGSIZE;
	}
	if ((head - RD(ring->tail)) >= SLOTS) {
		return -ENOBUFS;
	}

	slot = &ring->slot[head % SLOTS];
	if (net_pkt_read(pkt, slot->data, len) != 0) {
		return -EIO;
	}
	WR(slot->len, len);
	barrier_dmem_fence_full(); /* frame visible before the new head */
	WR(ring->head, head + 1U);
	barrier_dmem_fence_full();

	ring_doorbell(cfg);
	return 0;
}

static void eth_shm_rx_work(struct k_work *work)
{
	struct eth_shm_data *data = CONTAINER_OF(work, struct eth_shm_data, rx_work);
	const struct eth_shm_config *cfg = data->dev->config;
	struct shm_ring *ring = rx_ring(cfg);
	uint32_t tail = RD(ring->tail);

	while (link_ready(cfg) && (tail != RD(ring->head))) {
		struct shm_slot *slot = &ring->slot[tail % SLOTS];
		uint32_t len;
		struct net_pkt *pkt;

		barrier_dmem_fence_full(); /* head read before the slot */
		len = MIN(RD(slot->len), SLOT_DATA);
		pkt = net_pkt_rx_alloc_with_buffer(data->iface, len, NET_AF_UNSPEC, 0, K_NO_WAIT);
		if (pkt != NULL && net_pkt_write(pkt, slot->data, len) == 0) {
			if (net_recv_data(data->iface, pkt) != 0) {
				net_pkt_unref(pkt);
			}
		} else {
			LOG_DBG("rx frame dropped");
			if (pkt != NULL) {
				net_pkt_unref(pkt);
			}
		}

		tail++;
		barrier_dmem_fence_full(); /* slot consumed before freeing it */
		WR(ring->tail, tail);
	}
}

static void eth_shm_ipm_cb(const struct device *ipmdev, void *user_data, uint32_t id,
			   volatile void *msg)
{
	const struct device *dev = user_data;
	const struct eth_shm_config *cfg = dev->config;
	struct eth_shm_data *data = dev->data;

	ARG_UNUSED(ipmdev);
	ARG_UNUSED(msg);

	if (id == cfg->channel) {
		k_work_submit(&data->rx_work);
	}
}

/* Remote: wait for the host to bring the link up */
static void eth_shm_ready_work(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct eth_shm_data *data = CONTAINER_OF(dwork, struct eth_shm_data, ready_work);
	const struct eth_shm_config *cfg = data->dev->config;

	if (!link_ready(cfg)) {
		k_work_schedule(&data->ready_work, K_MSEC(READY_POLL_MS));
		return;
	}

	LOG_INF("link to host up");
	net_if_carrier_on(data->iface);
	k_work_submit(&data->rx_work);
}

static void eth_shm_iface_init(struct net_if *iface)
{
	const struct device *dev = net_if_get_device(iface);
	const struct eth_shm_config *cfg = dev->config;
	struct eth_shm_data *data = dev->data;

	data->iface = iface;
	net_if_set_link_addr(iface, data->mac, sizeof(data->mac), NET_LINK_ETHERNET);
	ethernet_init(iface);
	net_if_carrier_off(iface);

	if (cfg->host) {
		/* both rings empty, then announce the link */
		memset(cfg->shm->ring, 0, sizeof(cfg->shm->ring));
		barrier_dmem_fence_full();
		WR(cfg->shm->magic, SHM_MAGIC);
		barrier_dmem_fence_full();
		net_if_carrier_on(iface);
		ring_doorbell(cfg);
	} else {
		k_work_schedule(&data->ready_work, K_NO_WAIT);
	}
}

static enum ethernet_hw_caps eth_shm_get_capabilities(const struct device *dev,
						       struct net_if *iface)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(iface);

	/* point-to-point: every frame is delivered, i.e. always promiscuous */
	return ETHERNET_LINK_100BASE | ETHERNET_PROMISC_MODE;
}

static int eth_shm_set_config(const struct device *dev, struct net_if *iface,
			      enum ethernet_config_type type,
			      const struct ethernet_config *config)
{
	ARG_UNUSED(iface);

	struct eth_shm_data *data = dev->data;

	switch (type) {
	case ETHERNET_CONFIG_TYPE_PROMISC_MODE:
		return 0;
	case ETHERNET_CONFIG_TYPE_MAC_ADDRESS:
		memcpy(data->mac, config->mac_address.addr, sizeof(data->mac));
		net_if_set_link_addr(data->iface, data->mac, sizeof(data->mac),
				     NET_LINK_ETHERNET);
		return 0;
	default:
		return -ENOTSUP;
	}
}

static DEVICE_API(ethernet, eth_shm_api) = {
	.iface_api.init = eth_shm_iface_init,
	.get_capabilities = eth_shm_get_capabilities,
	.set_config = eth_shm_set_config,
	.send = eth_shm_send,
};

static int eth_shm_init(const struct device *dev)
{
	const struct eth_shm_config *cfg = dev->config;
	struct eth_shm_data *data = dev->data;
	int ret;

	if (sizeof(struct shm_layout) > cfg->shm_size) {
		LOG_ERR("shared memory too small: %zu < %zu", cfg->shm_size,
			sizeof(struct shm_layout));
		return -ENOMEM;
	}
	if (!device_is_ready(cfg->ipm)) {
		return -ENODEV;
	}

	data->dev = dev;
	k_work_init(&data->rx_work, eth_shm_rx_work);
	k_work_init_delayable(&data->ready_work, eth_shm_ready_work);

	ret = net_eth_mac_load(&cfg->mac_cfg, data->mac);
	if (ret != 0) {
		return ret;
	}

	if (!cfg->host) {
		/* started before the host: do not trust a magic left by a previous run */
		WR(cfg->shm->magic, 0U);
		barrier_dmem_fence_full();
	}

	ipm_register_callback(cfg->ipm, eth_shm_ipm_cb, (void *)dev);
	return ipm_set_enabled(cfg->ipm, 1);
}

#define ETH_SHM_DEFINE(n)                                                                          \
	static struct eth_shm_data eth_shm_data_##n;                                               \
	static const struct eth_shm_config eth_shm_config_##n = {                                  \
		.mac_cfg = NET_ETH_MAC_DT_INST_CONFIG_INIT(n),                                     \
		.shm = (struct shm_layout *)DT_REG_ADDR(DT_INST_PHANDLE(n, memory_region)),        \
		.shm_size = DT_REG_SIZE(DT_INST_PHANDLE(n, memory_region)),                        \
		.ipm = DEVICE_DT_GET(DT_INST_PHANDLE(n, ipm)),                                     \
		.channel = DT_INST_PROP(n, ipm_channel),                                           \
		.host = DT_INST_PROP(n, host),                                                     \
	};                                                                                         \
	ETH_NET_DEVICE_DT_INST_DEFINE(n, eth_shm_init, NULL, &eth_shm_data_##n,                    \
				      &eth_shm_config_##n, CONFIG_ETH_INIT_PRIORITY,               \
				      &eth_shm_api, NET_ETH_MTU);

DT_INST_FOREACH_STATUS_OKAY(ETH_SHM_DEFINE)
