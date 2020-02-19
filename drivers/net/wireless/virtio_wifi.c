/* A mac80211 wifi driver using virtio.
 *
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include <linux/list.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <net/dst.h>
#include <net/xfrm.h>
#include <net/mac80211.h>
#include <linux/platform_device.h>
#include <linux/debugfs.h>
#include <linux/module.h>
#include <linux/ktime.h>
#include <net/genetlink.h>
#include <net/net_namespace.h>
#include <net/netns/generic.h>
#include <linux/netdevice.h>
#include <linux/module.h>
#include <linux/virtio.h>
#include <linux/scatterlist.h>
#include <linux/interrupt.h>
#include <linux/virtio_ids.h>
#include <linux/virtio_config.h>
#include <linux/virtio_types.h>

#include "virtio_wifi.h"

#define VIRTIO_WIFI_RX_PADDING (NET_IP_ALIGN + NET_SKB_PAD)

#define CHAN2G(_freq)  { \
	.band = NL80211_BAND_2GHZ, \
	.center_freq = (_freq), \
	.hw_value = (_freq), \
	.max_power = 20, \
}

#define CHAN5G(_freq) { \
	.band = NL80211_BAND_5GHZ, \
	.center_freq = (_freq), \
	.hw_value = (_freq), \
	.max_power = 20, \
}

static int napi_weight = NAPI_POLL_WEIGHT;

static const struct ieee80211_channel hwsim_channels_2ghz[] = {
	CHAN2G(2412), /* Channel 1 */
	CHAN2G(2417), /* Channel 2 */
	CHAN2G(2422), /* Channel 3 */
	CHAN2G(2427), /* Channel 4 */
	CHAN2G(2432), /* Channel 5 */
	CHAN2G(2437), /* Channel 6 */
	CHAN2G(2442), /* Channel 7 */
	CHAN2G(2447), /* Channel 8 */
	CHAN2G(2452), /* Channel 9 */
	CHAN2G(2457), /* Channel 10 */
	CHAN2G(2462), /* Channel 11 */
	CHAN2G(2467), /* Channel 12 */
	CHAN2G(2472), /* Channel 13 */
	CHAN2G(2484), /* Channel 14 */
};

static const struct ieee80211_channel hwsim_channels_5ghz[] = {
	CHAN5G(5180), /* Channel 36 */
	CHAN5G(5200), /* Channel 40 */
	CHAN5G(5220), /* Channel 44 */
	CHAN5G(5240), /* Channel 48 */

	CHAN5G(5260), /* Channel 52 */
	CHAN5G(5280), /* Channel 56 */
	CHAN5G(5300), /* Channel 60 */
	CHAN5G(5320), /* Channel 64 */

	CHAN5G(5500), /* Channel 100 */
	CHAN5G(5520), /* Channel 104 */
	CHAN5G(5540), /* Channel 108 */
	CHAN5G(5560), /* Channel 112 */
	CHAN5G(5580), /* Channel 116 */
	CHAN5G(5600), /* Channel 120 */
	CHAN5G(5620), /* Channel 124 */
	CHAN5G(5640), /* Channel 128 */
	CHAN5G(5660), /* Channel 132 */
	CHAN5G(5680), /* Channel 136 */
	CHAN5G(5700), /* Channel 140 */

	CHAN5G(5745), /* Channel 149 */
	CHAN5G(5765), /* Channel 153 */
	CHAN5G(5785), /* Channel 157 */
	CHAN5G(5805), /* Channel 161 */
	CHAN5G(5825), /* Channel 165 */
	CHAN5G(5845), /* Channel 169 */
};

static const struct ieee80211_rate virtwifi_rates[] = {
	{ .bitrate = 10 },
	{ .bitrate = 20, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 55, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 110, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 60 },
	{ .bitrate = 90 },
	{ .bitrate = 120 },
	{ .bitrate = 180 },
	{ .bitrate = 240 },
	{ .bitrate = 360 },
	{ .bitrate = 480 },
	{ .bitrate = 540 }
};

/* Internal representation of a send virtqueue */
struct send_queue {
	/* Virtqueue associated with this send _queue */
	struct virtqueue *vq;

	/* TX: fragments + linear part + virtio header */
	struct scatterlist sg[MAX_SKB_FRAGS + 2];

	/* Name of the send queue: output.$index */
	char name[40];

	struct napi_struct napi;
};

/* Internal representation of a receive virtqueue */
struct receive_queue {
	/* Virtqueue associated with this receive_queue */
	struct virtqueue *vq;

	/* RX: fragments + linear part + virtio header */
	struct scatterlist sg[MAX_SKB_FRAGS + 2];

	/* Page frag for packet buffer allocation. */
	struct page_frag alloc_frag;

	/* Name of this receive queue: input.$index */
	char name[40];

	struct napi_struct napi;
};

struct virtwifi_info {
	struct virtio_device *vdev;
	struct ieee80211_hw *hw; 
	//struct virtqueue *cvq;
	struct send_queue *sq;
	struct receive_queue *rq_data;
	struct receive_queue *rq_mgmt;		
	struct net_device napi_dev;
	unsigned int status;
	int hdr_len;
	int max_queue_pairs;
	unsigned int rx_filter;
	struct mutex mutex;
	
	struct ieee80211_supported_band bands[NUM_NL80211_BANDS];
	struct ieee80211_channel channels_2ghz[ARRAY_SIZE(hwsim_channels_2ghz)];
	struct ieee80211_channel channels_5ghz[ARRAY_SIZE(hwsim_channels_5ghz)];
	struct ieee80211_channel *channel;
	struct ieee80211_rate rates[ARRAY_SIZE(virtwifi_rates)];
	struct ieee80211_vif *vif;
	bool started, scanning, idle;
	bool associated;
	/* Work struct for refilling if we run low on memory. */
	struct delayed_work refill_work;
};

static inline u64 virtiowifi_get_tsf_raw(void)
{
	return ktime_to_us(ktime_get_boottime());
}

static void virtqueue_napi_schedule(struct napi_struct *napi,
				    struct virtqueue *vq)
{
	if (napi_schedule_prep(napi)) {
		virtqueue_disable_cb(vq);
		__napi_schedule(napi);
	}
}

static void virtqueue_napi_complete(struct napi_struct *napi,
				    struct virtqueue *vq, int processed)
{
	int opaque;

	opaque = virtqueue_enable_cb_prepare(vq);
	if (napi_complete_done(napi, processed)) {
		if (unlikely(virtqueue_poll(vq, opaque))) {
			virtqueue_napi_schedule(napi, vq);
		}
	} else {
		virtqueue_disable_cb(vq);
	}
}

static void virtnet_napi_enable(struct virtqueue *vq, struct napi_struct *napi)
{
	napi_enable(napi);

	/* If all buffers were filled by other side before we napi_enabled, we
	 * won't get another interrupt, so process any outstanding packets now.
	 * Call local_bh_enable after to trigger softIRQ processing.
	 */
	local_bh_disable();
	virtqueue_napi_schedule(napi, vq);
	local_bh_enable();
}

static void free_old_xmit_skbs(struct send_queue *sq)
{
	struct sk_buff *skb = NULL;
	unsigned int len;
	while ((skb = virtqueue_get_buf(sq->vq, &len)) != NULL) {
		skb = NULL;
	}
}

static int xmit_skb(struct send_queue *sq, struct sk_buff *skb)
{
	int num_sg;
	sg_init_table(sq->sg, skb_shinfo(skb)->nr_frags + 1);
	num_sg = skb_to_sgvec(skb, sq->sg, 0, skb->len);
	if (unlikely(num_sg < 0)) {
		return num_sg;
	}

	return virtqueue_add_outbuf(sq->vq, sq->sg, num_sg, skb, GFP_ATOMIC);
}

static void virtwifi_tx(struct ieee80211_hw *hw,
			      struct ieee80211_tx_control *control,
			      struct sk_buff *skb)
{
	struct virtwifi_info *vi = hw->priv;
	struct ieee80211_tx_info *txi = IEEE80211_SKB_CB(skb);
	struct ieee80211_channel *channel;
	int err;
	struct send_queue* sq = vi->sq;
	bool kick = !skb->xmit_more;

	if (WARN_ON(skb->len < 10)) {
		/* Should not happen; just a sanity check for addr1 use */
		ieee80211_free_txskb(hw, skb);
		return;
	}
	if (WARN(!channel, "TX w/o channel - queue = %d\n", txi->hw_queue)) {
		ieee80211_free_txskb(hw, skb);
		return;
	}

	//if (kick)
	//	virtqueue_enable_cb_delayed(sq->vq);
	
	if (ieee80211_hw_check(hw, SUPPORTS_RC_TABLE))
		ieee80211_get_tx_rates(txi->control.vif, control->sta, skb,
				       txi->control.rates,
				       ARRAY_SIZE(txi->control.rates));
	channel = vi->channel;
	free_old_xmit_skbs(sq);
	err = xmit_skb(sq, skb);
	if (unlikely(err)) {
		dev_kfree_skb_any(skb);
		return;
	}
	ieee80211_tx_info_clear_status(txi);
	/* frame was transmitted at most favorable rate at first attempt */
	txi->control.rates[0].count = 1;
	txi->control.rates[1].idx = -1;

	//if (!(txi->flags & IEEE80211_TX_CTL_NO_ACK) && ack)
	txi->flags |= IEEE80211_TX_STAT_ACK;
	
	/* TODO (wdu@) Investigate how to refill space.
	 * If running out of space, stop queue to avoid getting packets that we
	 * are then unable to transmit. 
	 */
	if (sq->vq->num_free < 2+MAX_SKB_FRAGS) {
		printk("@@@@@@@@@@@@@@@@@@@@@@@@@@ Ran out of space ieee80211_stop_queues\n");
		ieee80211_stop_queues(hw);
	}

	if (kick) {
		virtqueue_kick(sq->vq);
	}

}

/*
 * Returns false if we couldn't fill entirely (OOM).
 *
 * Normally run in the receive path, but can also be run from virtwifi_start
 * before we're receiving packets, or from refill_work which is
 * careful to disable receiving (using napi_disable).
 */
static bool try_fill_recv(struct virtwifi_info *vi, struct receive_queue *rq,
			  gfp_t gfp)
{
	int err;
	bool oom;
	gfp |= __GFP_COLD;
	do {
		struct page_frag *alloc_frag = &rq->alloc_frag;
		char *buf;
		int len = VIRTIO_WIFI_RX_PADDING + IEEE80211_MAX_FRAME_LEN;
		len = SKB_DATA_ALIGN(len) +
		      SKB_DATA_ALIGN(sizeof(struct skb_shared_info));
		if (unlikely(!skb_page_frag_refill(len, alloc_frag, gfp))) {
			err = -ENOMEM;
			return false;
		}
		buf = (char *)page_address(alloc_frag->page) + alloc_frag->offset;
		get_page(alloc_frag->page);
		alloc_frag->offset += len;
		sg_init_one(rq->sg, buf + VIRTIO_WIFI_RX_PADDING,
		    vi->hdr_len + IEEE80211_MAX_FRAME_LEN);
		err = virtqueue_add_inbuf(rq->vq, rq->sg, 1, buf, gfp);
		if (err < 0)
			put_page(virt_to_head_page(buf));
		if (err)
			return false;
		
	} while (rq->vq->num_free);
	virtqueue_kick(rq->vq);
	oom = err == -ENOMEM;

	return !oom;
}

static int virtwifi_start(struct ieee80211_hw *hw)
{
	struct virtwifi_info *vi = hw->priv;
	vi->started = true;
	if(!try_fill_recv(vi, vi->rq_data, GFP_KERNEL)) {
		schedule_delayed_work(&vi->refill_work, 0);
	};
	virtnet_napi_enable(vi->rq_data->vq, &vi->rq_data->napi);
	virtnet_napi_enable(vi->rq_mgmt->vq, &vi->rq_mgmt->napi);
	//virtnet_napi_enable(vi->sq->vq, &vi->sq->napi);
	return 0;
}


static void virtwifi_stop(struct ieee80211_hw *hw)
{
	struct virtwifi_info *vi = hw->priv;
	vi->started = false;
	cancel_delayed_work_sync(&vi->refill_work);
	napi_disable(&vi->rq_mgmt->napi);
	napi_disable(&vi->rq_data->napi);
	//napi_disable(&vi->sq->napi);
}

static int virtwifi_add_interface(struct ieee80211_hw *hw,
					struct ieee80211_vif *vif)
{
	struct virtwifi_info *vi = hw->priv;

	if (vi->vif) {
		return -EOPNOTSUPP;
	}

	vif->cab_queue = 0;
	vif->hw_queue[IEEE80211_AC_VO] = 0;
	vif->hw_queue[IEEE80211_AC_VI] = 1;
	vif->hw_queue[IEEE80211_AC_BE] = 2;
	vif->hw_queue[IEEE80211_AC_BK] = 3;
	switch (vif->type) {
	case NL80211_IFTYPE_STATION:
		vi->vif = vif;
		break;
	default:
		return -EOPNOTSUPP;
	}
	return 0;
}

static int virtwifi_conf_tx(
	struct ieee80211_hw *hw,
	struct ieee80211_vif *vif, u16 queue,
	const struct ieee80211_tx_queue_params *params)
{
	return 0;
}

static int virtwifi_hwconfig(struct ieee80211_hw *hw, u32 changed)
{
	//TODO (wdu@) Implement channel switch based on hw->conf
	struct virtwifi_info *vi = hw->priv;
	struct ieee80211_conf *conf = &hw->conf;

	vi->idle = !!(conf->flags & IEEE80211_CONF_IDLE);
	mutex_lock(&vi->mutex);
	vi->channel = conf->chandef.chan;
	mutex_unlock(&vi->mutex);
	return 0;
}

static void virtwifi_bss_info_changed(struct ieee80211_hw *hw,
					    struct ieee80211_vif *vif,
					    struct ieee80211_bss_conf *info,
					    u32 changed)
{
	struct virtwifi_info *vi = hw->priv;

	if (changed & BSS_CHANGED_ASSOC) {
		if (info->assoc) {
			vi->associated = true;
		} else {
			vi->associated = false;
		}
	}

	/*if (changed & BSS_CHANGED_ERP_CTS_PROT) {
			    info->use_cts_prot);
	}

	if (changed & BSS_CHANGED_ERP_PREAMBLE) {
			    info->use_short_preamble);
	}

	if (changed & BSS_CHANGED_ERP_SLOT) {
	}

	if (changed & BSS_CHANGED_HT) {
			    info->ht_operation_mode);
	}

	if (changed & BSS_CHANGED_BASIC_RATES) {
			    (unsigned long long) info->basic_rates);
	}

	if (changed & BSS_CHANGED_TXPOWER)
	{}*/
}

static void virtwifi_remove_interface(struct ieee80211_hw *hw,
				    struct ieee80211_vif *vif)
{
	struct virtwifi_info *vi = hw->priv;
	vi->vif = NULL;
}

static void virtwifi_configure_filter(struct ieee80211_hw *hw,
					    unsigned int changed_flags,
					    unsigned int *total_flags,u64 multicast)
{
	struct virtwifi_info *vi = hw->priv;

	vi->rx_filter = 0;
	if (*total_flags & FIF_ALLMULTI)
		vi->rx_filter |= FIF_ALLMULTI;

	*total_flags = vi->rx_filter;
}

static void virtwifi_flush(struct ieee80211_hw *hw,
				 struct ieee80211_vif *vif,
				 u32 queues, bool drop)
{

	struct virtwifi_info *vi = hw->priv;
	virtqueue_kick(vi->sq->vq);

}

static const struct ieee80211_ops virtio_wifi_ops = {
	.start			= virtwifi_start,
	.stop			= virtwifi_stop,
	.tx			= virtwifi_tx,
	.conf_tx = virtwifi_conf_tx,
	.add_interface		= virtwifi_add_interface,
	.remove_interface	= virtwifi_remove_interface,
	.config			= virtwifi_hwconfig,
	.bss_info_changed	= virtwifi_bss_info_changed,
	.configure_filter	= virtwifi_configure_filter,
	.flush			= virtwifi_flush,
};

static void virtwifi_refill_work(struct work_struct *work)
{
	struct virtwifi_info *vi =
		container_of(work, struct virtwifi_info, refill_work.work);
	bool still_empty;
	napi_disable(&vi->rq_data->napi);
	still_empty = !try_fill_recv(vi, vi->rq_data, GFP_KERNEL);
    virtnet_napi_enable(vi->rq_data->vq, &vi->rq_data->napi);
	/* In theory, this can happen: if we don't get any buffers in
	 * we will *never* try to fill again.
	 */
	if (still_empty) {
		ieee80211_queue_delayed_work(vi->hw, &vi->refill_work, HZ/2);
	}
}

static int receive_buf(struct virtwifi_info *vi, struct receive_queue *rq,
		       void *buf, unsigned int len)
{
	struct ieee80211_rx_status rx_status;
	struct ieee80211_hdr *hdr;
	struct ieee80211_sta *sta;
	unsigned int header_offset = VIRTIO_WIFI_RX_PADDING;
	unsigned int headroom = vi->hdr_len + header_offset;
	unsigned int buflen = SKB_DATA_ALIGN(IEEE80211_MAX_FRAME_LEN);
	struct page *page = virt_to_head_page(buf);
	struct sk_buff *skb = build_skb(buf, buflen);
	if (!skb) {
		put_page(page);
		return -1;
	}
	
	skb_reserve(skb, headroom);
	skb_put(skb, len);

	skb->ip_summed = CHECKSUM_UNNECESSARY;
	skb->protocol = htons(ETH_P_802_2);
	hdr = (void *)skb->data;
	
	if (skb->len < 24) {
		put_page(page);
		return 0;
	}
	
	if (skb->len >= 24 + 8 &&
	    ieee80211_is_probe_resp(hdr->frame_control)) {
		struct ieee80211_mgmt *mgmt = (struct ieee80211_mgmt *)skb->data;
		mgmt->u.probe_resp.timestamp =
			cpu_to_le64(virtiowifi_get_tsf_raw());
	}
	memset(&rx_status, 0, sizeof(rx_status));
	rx_status.flag |= RX_FLAG_MACTIME_END;
	rx_status.mactime = virtiowifi_get_tsf_raw();
	rx_status.freq = vi->channel->center_freq;
	rx_status.band = vi->channel->band;
	rx_status.bw = RATE_INFO_BW_20;
	rx_status.signal = -50;

	memcpy(IEEE80211_SKB_RXCB(skb), &rx_status, sizeof(rx_status));
	sta = ieee80211_find_sta(vi->vif, hdr->addr2);
	ieee80211_rx_napi(vi->hw, sta, skb, &rq->napi);
	return len;
}

static int virtwifi_receive(struct receive_queue *rq, int budget)
{
	struct virtwifi_info *vi = rq->vq->vdev->priv;
	unsigned int len, received = 0;
	void *buf;
	while (received < budget &&
	       (buf = virtqueue_get_buf(rq->vq, &len)) != NULL) {
		receive_buf(vi, rq, buf, len);
		received++;
	}
	if (rq->vq->num_free > virtqueue_get_vring_size(rq->vq) / 2) {
		if (!try_fill_recv(vi, rq, GFP_ATOMIC)) {
			ieee80211_queue_delayed_work(vi->hw, &vi->refill_work, 0);
		}
	}
	return received;
}

/*static void virtwifi_poll_cleantx(struct receive_queue *rq)
{
	struct virtwifi_info *vi = rq->vq->vdev->priv;
	struct send_queue *sq = vi->sq;
	struct netdev_queue *txq = netdev_get_tx_queue(vi->napi_dev, index);

	if (__netif_tx_trylock(txq)) {
		free_old_xmit_skbs(sq);
		__netif_tx_unlock(txq);
	}

	if (sq->vq->num_free >= 2 + MAX_SKB_FRAGS)
		ieee80211_wake_queues(vi->hw);
}*/

static int virtwifi_poll(struct napi_struct *napi, int budget)
{
	struct receive_queue *rq =
		container_of(napi, struct receive_queue, napi);
	unsigned int received;
	//virtwifi_poll_cleantx(rq);
	received = virtwifi_receive(rq, budget);

	/* Out of packets? */
	if (received < budget) {
		virtqueue_napi_complete(napi, rq->vq, received);
	}
	return received;
}

/*static int virtwifi_poll_tx(struct napi_struct *napi, int budget)
{
	struct send_queue *sq = container_of(napi, struct send_queue, napi);
	struct virtwifi_info *vi = sq->vq->vdev->priv;
	virtqueue_napi_complete(napi, sq->vq, 0);
	if (sq->vq->num_free >= 2 + MAX_SKB_FRAGS)
		ieee80211_wake_queues(vi->hw);
	return 0;
}*/

static void virtwifi_rx_completed(struct virtqueue *vq)
{
	struct virtwifi_info *vi = vq->vdev->priv;
	struct receive_queue *rq = (vq->index == 0)? vi->rq_data : vi->rq_mgmt;
	virtqueue_napi_schedule(&rq->napi, vq);
}

static void virtwifi_tx_completed(struct virtqueue* vq) 
{
	//struct virtwifi_info *vi = vq->vdev->priv;
	/* Suppress further interrupts. */
	//virtqueue_disable_cb(vq);
	//if (vi->started)
	//    virtqueue_napi_schedule(&vi->sq->napi, vq);
}

/*static void virtwifi_ctrl(struct virtqueue *vq)
{

}*/

static int virtwifi_init_vqs(struct virtwifi_info *vi)
{
	struct virtqueue **vqs;
	int err;
	static const char * const names[] = { "rx_data", "rx_mgmt", "tx" };
	static vq_callback_t *callbacks[] = {
		virtwifi_rx_completed,
		virtwifi_rx_completed,
		virtwifi_tx_completed
	};
	vqs = kzalloc(3 * sizeof(*vqs), GFP_KERNEL);
	if (!vqs)
		return -ENOMEM;

	
	
	vi->rq_data = kzalloc(sizeof(*vi->rq_data), GFP_KERNEL);
	if (!vi->rq_data) 
		goto err_rq;
	vi->rq_mgmt = kzalloc(sizeof(*vi->rq_mgmt), GFP_KERNEL);
	if (!vi->rq_mgmt) 
		goto err_rq;

	vi->sq = kzalloc(sizeof(*vi->sq), GFP_KERNEL);
	if (!vi->sq) 
		goto err_sq;
	
	netif_napi_add(&vi->napi_dev, &vi->rq_data->napi, virtwifi_poll,
			       napi_weight);
	netif_napi_add(&vi->napi_dev, &vi->rq_mgmt->napi, virtwifi_poll,
			       napi_weight);
	//netif_tx_napi_add(&vi->napi_dev, &vi->sq->napi, virtwifi_poll_tx,
	//			   napi_weight);

	//vi->rq->name = names[0];
	sg_init_table(vi->rq_data->sg, ARRAY_SIZE(vi->rq_data->sg));
	sg_init_table(vi->rq_mgmt->sg, ARRAY_SIZE(vi->rq_mgmt->sg));
	//vi->sq->name = names[1];
	sg_init_table(vi->sq->sg, ARRAY_SIZE(vi->sq->sg));
	err = vi->vdev->config->find_vqs(vi->vdev, 3, vqs, callbacks,
					 names, NULL, NULL);

	if (err)
		return err;
	vi->rq_data->vq = vqs[0];
	vi->rq_mgmt->vq = vqs[1];
	vi->sq->vq =vqs[2];
	kfree(vqs);
	return 0;
err_sq:
	kfree(vi->rq_data);
	kfree(vi->rq_mgmt);
err_rq:
	return -ENOMEM;
}

static void virtwifi_del_vqs(struct virtwifi_info *vi)
{
	struct virtio_device *vdev = vi->vdev;

	vdev->config->del_vqs(vdev);

	kfree(vi->rq_data);
	kfree(vi->rq_mgmt);
	kfree(vi->sq);
}

static void virtwifi_remove(struct virtio_device *vdev)
{
	struct virtwifi_info *vi = vdev->priv;
	vi->vdev->config->reset(vi->vdev);
	virtwifi_del_vqs(vi);
}

static int virtwifi_init_modes(struct virtwifi_info *vi) {
	enum nl80211_band band;
	memcpy(vi->channels_2ghz, hwsim_channels_2ghz,
		sizeof(hwsim_channels_2ghz));
	memcpy(vi->channels_5ghz, hwsim_channels_5ghz,
		sizeof(hwsim_channels_5ghz));
	memcpy(vi->rates, virtwifi_rates, sizeof(virtwifi_rates));

	for (band = NL80211_BAND_2GHZ; band < NUM_NL80211_BANDS; band++) {
		struct ieee80211_supported_band *sband = &vi->bands[band];
		switch (band) {
		case NL80211_BAND_2GHZ:
			sband->channels = vi->channels_2ghz;
			sband->n_channels = ARRAY_SIZE(hwsim_channels_2ghz);
			sband->bitrates = vi->rates;
			sband->n_bitrates = ARRAY_SIZE(virtwifi_rates);
			break;
		case NL80211_BAND_5GHZ:
			sband->channels = vi->channels_5ghz;
			sband->n_channels = ARRAY_SIZE(hwsim_channels_5ghz);
			sband->bitrates = vi->rates + 4;
			sband->n_bitrates = ARRAY_SIZE(virtwifi_rates) - 4;
			break;
		default:
			continue;
		}

		vi->hw->wiphy->bands[band] = sband;
	}
	return 0;
}

static int virtwifi_probe(struct virtio_device *vdev)
{
	int err;
	u8 macaddr[ETH_ALEN];
	struct ieee80211_hw *hw;
	struct virtwifi_info *vi;
	u16 max_queue_pairs = 1;
    
	hw = ieee80211_alloc_hw(sizeof(*vi), &virtio_wifi_ops);
	if (!hw)	
		goto err_init_ieee80211;

    vi = hw->priv;
	vdev->priv = vi;
	vi->vif = NULL;
	vi->vdev = vdev;
	vi->hdr_len = 0;
	vi->hw = hw;
	mutex_init(&vi->mutex);
	init_dummy_netdev(&vi->napi_dev);
	INIT_DELAYED_WORK(&vi->refill_work, virtwifi_refill_work);
	netif_set_real_num_tx_queues(&vi->napi_dev, 1);
	netif_set_real_num_rx_queues(&vi->napi_dev, 1);
	err = virtwifi_init_vqs(vi);
	if (err) 
		goto err_init_vq;

	pr_debug("virtwifi: registered virt wifi device with %d RX and TX vq's\n",
		 max_queue_pairs);
	SET_IEEE80211_DEV(hw, &vdev->dev);
    // TODO (wdu@), we need to query the virtio device to determine what are the hardware
    // flags need to be set. So far, I found only SIGNAL_DBM is needed for the driver to
    // operate.
	ieee80211_hw_set(hw, SIGNAL_DBM);
	ieee80211_hw_set(hw, CONNECTION_MONITOR);

	hw->wiphy->interface_modes = BIT(NL80211_IFTYPE_STATION);
	hw->queues = 5;
	hw->offchannel_tx_hw_queue = 4;

	virtwifi_init_modes(vi);
	
	eth_zero_addr(macaddr);
	// TODO (wdu@) Instead of using hard-coded Mac Addr, we need to query the virtio wifi
	// device to fill out the macaddr
	// hardcoded mac addr
	macaddr[0] = 0x02;
	macaddr[1] = 0x15;
	macaddr[2] = 0xb2;
	macaddr[3] = 0x00;
	macaddr[4] = 0x00;
	macaddr[5] = 0x00;
	SET_IEEE80211_PERM_ADDR(hw, macaddr);

	err = ieee80211_register_hw(hw);
	if (err) {
		pr_debug("could not register device\n");
		goto err_register_hw;
	}
	virtio_device_ready(vdev);
	return 0;

err_register_hw:
	ieee80211_free_hw(hw);
err_init_vq:
	cancel_delayed_work_sync(&vi->refill_work);
	virtwifi_del_vqs(vi);
	kfree(vi);
err_init_ieee80211:
	return err;
}

static void virtwifi_config_changed(struct virtio_device *vdev)
{
}

static int virtwifi_validate(struct virtio_device *vdev)
{
	return 0;
}

static struct virtio_device_id id_table[] = {
	{ VIRTIO_ID_MAC80211_WLAN, VIRTIO_DEV_ANY_ID },
	{ 0 },
};

static unsigned int features[] = {
	/* none */
};

static struct virtio_driver virtio_wifi_driver = {
	.feature_table = features,
	.feature_table_size = ARRAY_SIZE(features),
	.driver.name =	KBUILD_MODNAME,
	.driver.owner =	THIS_MODULE,
	.id_table =	id_table,
	.validate =	virtwifi_validate,
	.probe =	virtwifi_probe,
	.remove =	virtwifi_remove,
	.config_changed = virtwifi_config_changed,
};

static __init int virtio_wifi_driver_init(void)
{
    return register_virtio_driver(&virtio_wifi_driver);
}
module_init(virtio_wifi_driver_init);

static __exit void virtio_wifi_driver_exit(void)
{
	unregister_virtio_driver(&virtio_wifi_driver);
}
module_exit(virtio_wifi_driver_exit);

MODULE_DEVICE_TABLE(virtio, id_table);
MODULE_DESCRIPTION("Virtio wifi driver");
MODULE_LICENSE("GPL");
