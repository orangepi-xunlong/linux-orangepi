// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * tx/rx bus function declarations
 *
 */

#include "aicwf_txrxif.h"
#include "lmac_msg.h"
#include "aicwf_defs.h"
#include "aicwf_msg_rx.h"
#include "aicwf_platform.h"
#include "aicwf_rx.h"
#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/netdevice.h>
#include <linux/printk.h>
#include <linux/sched.h>
#include <linux/semaphore.h>
#include <linux/types.h>
#include <linux/unaligned.h>
#include <linux/unistd.h>
#include <linux/vmalloc.h>
#include <uapi/linux/sched/types.h>
#include "aicwf_main.h"
#include "sdio_host.h"

int aicwf_bus_init(uint bus_hdrlen, struct device *dev)
{
	int ret = 0;
	struct aicwf_bus *bus_if;

	if (!dev) {
		dev_err(dev, "device not found\n");
		return -1;
	}
	bus_if = dev_get_drvdata(dev);
	bus_if->cmd_buf = kzalloc(CMD_BUF_MAX, GFP_KERNEL);
	if (!bus_if->cmd_buf) {
		ret = -ENOMEM;
		dev_err(dev, "proto_attach failed\n");
		goto out;
	}
	memset(bus_if->cmd_buf, '\0', CMD_BUF_MAX);

	init_completion(&bus_if->bustx_trgg);
	init_completion(&bus_if->busrx_trgg);
	spin_lock_init(&bus_if->sdiodev->wslock);
	bus_if->bustx_thread =
		kthread_run(sdio_bustx_thread, (void *)bus_if, "aicwf_bustx_thread");
	bus_if->busrx_thread =
		kthread_run(sdio_busrx_thread, (void *)bus_if->sdiodev->rx_priv,
			    "aicwf_busrx_thread");

	if (IS_ERR(bus_if->bustx_thread)) {
		bus_if->bustx_thread = NULL;
		dev_err(dev, "aicwf_bustx_thread run fail\n");
		ret = -1;
	}

	if (IS_ERR(bus_if->busrx_thread)) {
		bus_if->busrx_thread = NULL;
		dev_err(dev, "aicwf_busrx_thread run fail\n");
		ret = -1;
	}

	if (ret < 0)
		goto out;

	return ret;

out:
	return ret;
}

void aicwf_bus_deinit(struct device *dev)
{
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);

	/* Command work and the TX thread have stopped before this point. */
	kfree(bus_if->cmd_buf);
	bus_if->cmd_buf = NULL;
}

void aicwf_frame_tx(void *dev, struct sk_buff *skb)
{
	struct aic_sdio_dev *sdiodev = (struct aic_sdio_dev *)dev;

	aicwf_bus_txdata(sdiodev->bus_if, skb);
}

struct aicwf_tx_priv *aicwf_tx_init(void *arg)
{
	struct aicwf_tx_priv *tx_priv;
	struct device *dev;

	tx_priv =
		kzalloc_obj(*tx_priv, GFP_KERNEL);
	if (!tx_priv)
		return NULL;

	tx_priv->sdiodev = (struct aic_sdio_dev *)arg;
	dev = tx_priv->sdiodev->dev;

	atomic_set(&tx_priv->aggr_count, 0);
	tx_priv->aggr_buf = dev_alloc_skb(MAX_AGGR_TXPKT_LEN);
	if (!tx_priv->aggr_buf) {
		dev_err(dev, "alloc bus->txdata_buf failed\n");
		kfree(tx_priv);
		return NULL;
	}
	tx_priv->head = tx_priv->aggr_buf->data;
	tx_priv->tail = tx_priv->aggr_buf->data;

	return tx_priv;
}

void aicwf_tx_deinit(struct aicwf_tx_priv *tx_priv)
{
	if (tx_priv && tx_priv->aggr_buf) {
		dev_kfree_skb(tx_priv->aggr_buf);
		kfree(tx_priv);
	}
}

/* Validate a complete frame before copying it out of the SDIO aggregate. */
static bool aicwf_rx_frame_len(const u8 *data, unsigned int remaining,
			       unsigned int *frame_len, unsigned int *consume)
{
	unsigned int pkt_len, hdr_len, param_len;

	if (remaining < 4)
		return false;

	pkt_len = get_unaligned_le16(data);
	if (!pkt_len)
		return false;

	*frame_len = pkt_len + ((data[2] & SDIO_TYPE_CFG) ? 4 : RX_HWHRD_LEN);
	if (*frame_len > remaining)
		return false;

	if (data[2] & SDIO_TYPE_CFG) {
		switch (data[2] & 0x7f) {
		case SDIO_TYPE_CFG_CMD_RSP:
			hdr_len = offsetof(struct ipc_e2a_msg, param);
			if (pkt_len < hdr_len)
				return false;
			param_len = get_unaligned_le16(data + 4 +
					      offsetof(struct ipc_e2a_msg, param_len));
			if (param_len > pkt_len - hdr_len ||
			    param_len > sizeof_field(struct ipc_e2a_msg, param))
				return false;
			break;
		case SDIO_TYPE_CFG_DATA_CFM:
			if (pkt_len < 2 * sizeof(u32))
				return false;
			break;
		}
	}

	/* The last complete frame need not have trailing alignment padding. */
	*consume = min_t(unsigned int, ALIGN(*frame_len, RX_ALIGNMENT), remaining);
	return true;
}

int aicwf_process_rxframes(struct aicwf_rx_priv *rx_priv)
{
	int ret = 0;
	unsigned long flags = 0;
	struct sk_buff *skb = NULL;
	struct sk_buff *skb_inblock = NULL;
	unsigned int aggr_len, adjust_len;
	u8 *data = NULL;
	u8 *msg = NULL;

	while (1) {
		spin_lock_irqsave(&rx_priv->rxqlock, flags);
		if (aicwf_is_framequeue_empty(&rx_priv->rxq)) {
			spin_unlock_irqrestore(&rx_priv->rxqlock, flags);
			break;
		}
		skb = aicwf_frame_dequeue(&rx_priv->rxq);
		spin_unlock_irqrestore(&rx_priv->rxqlock, flags);
		if (!skb) {
			dev_err(rx_priv->sdiodev->dev, "skb_error\n");
			break;
		}
		while (aicwf_rx_frame_len(skb->data, skb->len,
					  &aggr_len, &adjust_len)) {
			data = skb->data;

			if ((skb->data[2] & SDIO_TYPE_CFG) != SDIO_TYPE_CFG) {
				/* type: data */
				skb_inblock =
					__dev_alloc_skb(aggr_len + CCMP_OR_WEP_INFO, GFP_KERNEL);
				if (!skb_inblock) {
					dev_err(rx_priv->sdiodev->dev, "no more space! skip\n");
					skb_pull(skb, adjust_len);
					continue;
				}

				skb_put(skb_inblock, aggr_len);
				memcpy(skb_inblock->data, data, aggr_len);
				aicwf_rxdataind(rx_priv->sdiodev->aicwf_hw, skb_inblock,
						(void *)rx_priv);
				skb_pull(skb, adjust_len);
			} else {
				/* type: config */
				msg =
					kmalloc(aggr_len, GFP_KERNEL);
				if (!msg) {
					dev_err(rx_priv->sdiodev->dev, "no more space for msg\n");
					ret = -ENOMEM;
					break;
				}

				memcpy(msg, data, aggr_len);
				if (((*(msg + 2) & 0x7f) == SDIO_TYPE_CFG_CMD_RSP) &&
				    rx_priv->sdiodev->bus_if->state != BUS_DOWN_ST)
					aicwf_rx_handle_msg(rx_priv->sdiodev->aicwf_hw,
							    (struct ipc_e2a_msg *)(msg + 4));

				struct sdio_host_env_tag *env =
					&rx_priv->sdiodev->aicwf_hw->sdio_env;
				if ((*(msg + 2) & 0x7f) == SDIO_TYPE_CFG_DATA_CFM)
					aicwf_sdio_host_tx_cfm_handler(env, (u32 *)(msg + 4));

				if ((*(msg + 2) & 0x7f) == SDIO_TYPE_CFG_PRINT)
					aicwf_rx_handle_print(rx_priv->sdiodev->aicwf_hw,
							      msg + 4, aggr_len - 4);

				skb_pull(skb, adjust_len);
				kfree(msg);
			}
		}

		dev_kfree_skb(skb);
		atomic_dec(&rx_priv->rx_cnt);
	}

	aicwf_sdio_pwr_stctl(rx_priv->sdiodev, SDIO_ACTIVE_ST);

	return ret;
}

static struct recv_msdu *aicwf_rxframe_queue_init(struct list_head *q,
						  int qsize)
{
	int i;
	struct recv_msdu *req, *reqs;

	reqs = vzalloc(qsize * sizeof(struct recv_msdu));
	if (!reqs)
		return NULL;

	req = reqs;
	for (i = 0; i < qsize; i++) {
		INIT_LIST_HEAD(&req->rxframe_list);
		INIT_LIST_HEAD(&req->reord_pending_list);
		list_add(&req->rxframe_list, q);
		req++;
	}

	return reqs;
}

struct aicwf_rx_priv *aicwf_rx_init(void *arg)
{
	struct aicwf_rx_priv *rx_priv;
	struct device *dev;

	rx_priv = kzalloc_obj(*rx_priv, GFP_KERNEL);
	if (!rx_priv)
		return NULL;

	rx_priv->sdiodev = (struct aic_sdio_dev *)arg;
	dev = rx_priv->sdiodev->dev;

	aicwf_frame_queue_init(&rx_priv->rxq, 1, MAX_RXQLEN);
	spin_lock_init(&rx_priv->rxqlock);
	atomic_set(&rx_priv->rx_cnt, 0);

	struct list_head *q = &rx_priv->rxframes_freequeue;

	INIT_LIST_HEAD(&rx_priv->rxframes_freequeue);
	spin_lock_init(&rx_priv->freeq_lock);
	rx_priv->recv_frames = aicwf_rxframe_queue_init(q, MAX_REORD_RXFRAME);
	if (!rx_priv->recv_frames) {
		dev_err(dev, "no enough buffer for free recv frame queue\n");
		kfree(rx_priv);
		return NULL;
	}
	mutex_init(&rx_priv->stas_reord_mutex);
	INIT_LIST_HEAD(&rx_priv->stas_reord_list);

	return rx_priv;
}

static void aicwf_recvframe_queue_deinit(struct list_head *q)
{
	struct recv_msdu *req, *next;

	list_for_each_entry_safe(req, next, q, rxframe_list) {
		list_del_init(&req->rxframe_list);
	}
}

void aicwf_rx_deinit(struct aicwf_rx_priv *rx_priv)
{
	struct reord_ctrl_info *reord_info, *tmp;

	pr_debug("sdio rx thread\n");
	if (rx_priv->sdiodev->bus_if->busrx_thread) {
		sched_set_normal(rx_priv->sdiodev->bus_if->busrx_thread, 0);
		complete_all(&rx_priv->sdiodev->bus_if->busrx_trgg);
		kthread_stop(rx_priv->sdiodev->bus_if->busrx_thread);
		rx_priv->sdiodev->bus_if->busrx_thread = NULL;
	}

	mutex_lock(&rx_priv->stas_reord_mutex);
	list_for_each_entry_safe(reord_info, tmp, &rx_priv->stas_reord_list, list) {
		reord_deinit_sta(rx_priv, reord_info);
	}
	mutex_unlock(&rx_priv->stas_reord_mutex);

	aicwf_frame_queue_flush(&rx_priv->rxq);

	aicwf_recvframe_queue_deinit(&rx_priv->rxframes_freequeue);
	if (rx_priv->recv_frames)
		vfree(rx_priv->recv_frames);

	kfree(rx_priv);
}

bool aicwf_rxframe_enqueue(struct device *dev, struct frame_queue *q,
			   struct sk_buff *pkt)
{
	return aicwf_frame_enq(dev, q, pkt, 0);
}

void aicwf_dev_skb_free(struct sk_buff *skb)
{
	if (!skb)
		return;

	dev_kfree_skb_any(skb);
}

static struct sk_buff *aicwf_frame_queue_penq(struct frame_queue *pq, int prio,
					      struct sk_buff *p)
{
	struct sk_buff_head *q;

	if (pq->queuelist[prio].qlen >= pq->qmax)
		return NULL;

	q = &pq->queuelist[prio];
	__skb_queue_tail(q, p);
	pq->qcnt++;
	if (pq->hi_prio < prio)
		pq->hi_prio = (u16)prio;

	return p;
}

void aicwf_frame_queue_flush(struct frame_queue *pq)
{
	int prio;
	struct sk_buff_head *q;
	struct sk_buff *p, *next;

	for (prio = 0; prio < pq->num_prio; prio++) {
		q = &pq->queuelist[prio];
		skb_queue_walk_safe(q, p, next)
		{
			skb_unlink(p, q);
			aicwf_dev_skb_free(p);
			pq->qcnt--;
		}
	}
}

void aicwf_frame_queue_init(struct frame_queue *pq, int num_prio, int max_len)
{
	int prio;

	memset(pq, 0,
	       offsetof(struct frame_queue, queuelist) +
	       (sizeof(struct sk_buff_head) * num_prio));
	pq->num_prio = (u16)num_prio;
	pq->qmax = (u16)max_len;

	for (prio = 0; prio < num_prio; prio++)
		skb_queue_head_init(&pq->queuelist[prio]);
}

bool aicwf_is_framequeue_empty(struct frame_queue *pq)
{
	int prio, len = 0;

	for (prio = 0; prio <= pq->hi_prio; prio++)
		len += pq->queuelist[prio].qlen;

	if (len > 0)
		return false;
	else
		return true;
}

struct sk_buff *aicwf_frame_dequeue(struct frame_queue *pq)
{
	struct sk_buff_head *q;
	struct sk_buff *p;
	int prio;

	if (pq->qcnt == 0)
		return NULL;

	while ((prio = pq->hi_prio) > 0 && skb_queue_empty(&pq->queuelist[prio]))
		pq->hi_prio--;

	q = &pq->queuelist[prio];
	p = __skb_dequeue(q);
	if (!p)
		return NULL;

	pq->qcnt--;

	return p;
}

bool aicwf_frame_enq(struct device *dev, struct frame_queue *q,
		     struct sk_buff *pkt, int prio)
{
	if (q->queuelist[prio].qlen < q->qmax && q->qcnt < q->qmax) {
		aicwf_frame_queue_penq(q, prio, pkt);
		return true;
	}
	return false;
}
