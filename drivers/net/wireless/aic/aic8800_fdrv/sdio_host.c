// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * SDIO host function declarations
 *
 */

#include "sdio_host.h"
#include "aicwf_defs.h"
#include "aicwf_platform.h"
#include "aicwf_tx.h"

void aicwf_sdio_host_init(struct sdio_host_env_tag *env, void *pthis)
{
	memset(env, 0, sizeof(*env));
	/* Attach the driver context used for TX confirmations. */
	env->pthis = pthis;
}

void aicwf_sdio_host_txdesc_push(struct sdio_host_env_tag *env,
				 const int queue_idx, const uint64_t host_id)
{
	/* Save the host id in the environment */
	env->tx_host_id[queue_idx][env->txdesc_free_idx[queue_idx] %
							   SDIO_TXDESC_CNT] = host_id;

	/* Increment the index */
	env->txdesc_free_idx[queue_idx]++;
	if (env->txdesc_free_idx[queue_idx] == 0x80000000)
		env->txdesc_free_idx[queue_idx] = 0;
}

void aicwf_sdio_host_tx_cfm_handler(struct sdio_host_env_tag *env, u32 *data)
{
	struct aicwf_hw *aicwf_hw = env->pthis;
	u32 queue_idx = 0;
	struct sk_buff *skb = NULL;
	struct aicwf_txhdr *txhdr;

	/* The firmware supplies the descriptor index being confirmed. */
	u32 used_idx = data[1];
	unsigned long host_id;

	spin_lock_bh(&aicwf_hw->tx_lock);
	host_id = env->tx_host_id[queue_idx][used_idx % SDIO_TXDESC_CNT];

	/* Reset the host id in the array */
	env->tx_host_id[queue_idx][used_idx % SDIO_TXDESC_CNT] = 0;

	if (host_id == 0) {
		/* Record the confirmation index even if no host buffer is tracked. */
		env->txdesc_used_idx[queue_idx] = used_idx;
		pr_err_ratelimited("ERROR:No more confirmations\n");
		goto out;
	}
	/* set the cfm status */
	skb = (struct sk_buff *)host_id;
	txhdr = (struct aicwf_txhdr *)skb->data;
	txhdr->hw_hdr.cfm.status = (union aicwf_hw_txstatus)data[0];
	pr_debug("sdio_host_tx_cfm_handler:used_idx=%d, 0x%p, status=%x\n",
		 used_idx, env->pthis, txhdr->hw_hdr.cfm.status.value);
	/* Process the TX status and release or retry the packet. */
	if (aicwf_txdatacfm(env->pthis, (void *)host_id) != 0) {
		/* Restore the host ID and index while this confirmation is pending. */
		env->txdesc_used_idx[queue_idx] = used_idx;
		env->tx_host_id[queue_idx][used_idx % SDIO_TXDESC_CNT] = host_id;
		pr_err("ERROR:aicwf_txdatacfm,\n");
	}

out:
	spin_unlock_bh(&aicwf_hw->tx_lock);
}

int aicwf_sdio_platform_init(struct aic_sdio_dev *sdiodev)
{
	struct aicwf_plat *aicwf_plat = NULL;
	void *drvdata;
	int ret = -ENODEV;

	aicwf_plat = kzalloc_obj(*aicwf_plat, GFP_KERNEL);

	if (!aicwf_plat)
		return -ENOMEM;

	aicwf_plat->sdiodev = sdiodev;
	ret = aicwf_platform_init(aicwf_plat, &drvdata);
	if (ret) {
		kfree(aicwf_plat);
		return ret;
	}
	sdiodev->plat = aicwf_plat;

	return ret;
}
