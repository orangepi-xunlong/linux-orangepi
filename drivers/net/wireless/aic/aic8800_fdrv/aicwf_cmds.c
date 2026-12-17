// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Handles queueing (push to IPC, ack/cfm from IPC) of commands issued to
 * LMAC FW
 *
 */

#include "aicwf_cmds.h"
#include "aicwf_txrxif.h"
#include "aicwf_defs.h"
#include "aicwf_strs.h"
#include <linux/list.h>
#include "aicwf_sdio.h"

static bool cmd_mgr_idle(struct aicwf_cmd_mgr *cmd_mgr)
{
	unsigned long flags;
	bool idle;

	spin_lock_irqsave(&cmd_mgr->pool_lock, flags);
	idle = !cmd_mgr->users;
	spin_unlock_irqrestore(&cmd_mgr->pool_lock, flags);
	return idle;
}

/* Keep the caller alive through its final SDIO activity release. */
int aicwf_cmd_mgr_get(struct aicwf_cmd_mgr *cmd_mgr)
{
	unsigned long flags;
	int ret = 0;

	if (!READ_ONCE(cmd_mgr->cmd_wq))
		return -ESHUTDOWN;
	spin_lock_bh(&cmd_mgr->lock);
	if (cmd_mgr->state != AICWF_CMD_MGR_STATE_INITED) {
		ret = cmd_mgr->state == AICWF_CMD_MGR_STATE_CRASHED ?
			-EPIPE : -ESHUTDOWN;
	} else {
		spin_lock_irqsave(&cmd_mgr->pool_lock, flags);
		cmd_mgr->users++;
		spin_unlock_irqrestore(&cmd_mgr->pool_lock, flags);
	}
	spin_unlock_bh(&cmd_mgr->lock);
	return ret;
}

void aicwf_cmd_mgr_put(struct aicwf_cmd_mgr *cmd_mgr)
{
	unsigned long flags;

	spin_lock_irqsave(&cmd_mgr->pool_lock, flags);
	cmd_mgr->users--;
	wake_up_all(&cmd_mgr->users_wait);
	/* The idle predicate takes this lock before teardown can proceed. */
	spin_unlock_irqrestore(&cmd_mgr->pool_lock, flags);
}

static void cmd_dump(const struct aicwf_cmd *cmd)
{
	if (!cmd) {
		pr_debug("cmd is null\n");
		return;
	}
	pr_debug("tkn[%d]  flags:%04x  result:%3d  cmd:%4d-%-24s - reqcfm(%4d-%-s)\n",
		 cmd->tkn, cmd->flags, cmd->result, cmd->id, AICWF_ID2STR(cmd->id),
		 cmd->reqid,
		 cmd->reqid != (lmac_msg_id_t)-1 ? AICWF_ID2STR(cmd->reqid) : "none");
}

/**
 * aicwf_cmd_malloc - Take a command from the pool of a command manager
 * @cmd_mgr: Command manager owning the pool
 *
 * Return: A free command, or %NULL if the pool is exhausted.
 */
struct aicwf_cmd *aicwf_cmd_malloc(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct aicwf_cmd *cmd = NULL;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&cmd_mgr->pool_lock, flags);
	for (i = 0; i < AICWF_CMD_ARRAY_SIZE; i++) {
		if (!cmd_mgr->pool[i].used) {
			cmd = &cmd_mgr->pool[i];
			cmd->used = 1;
			cmd->flags = 0;
			cmd_mgr->users++;
			break;
		}
	}
	spin_unlock_irqrestore(&cmd_mgr->pool_lock, flags);

	if (!cmd) {
		pr_err_ratelimited("cmd array is full\n");
		return NULL;
	}

	if (i >= AICWF_CMD_HIGH_WATER_SIZE)
		pr_debug("cmd array high watermark reached: %d\n", i);

	return cmd;
}

/**
 * aicwf_cmd_free - Return a command to the pool of a command manager
 * @cmd_mgr: Command manager owning the pool
 * @cmd: Command obtained from aicwf_cmd_malloc()
 */
void aicwf_cmd_free(struct aicwf_cmd_mgr *cmd_mgr, struct aicwf_cmd *cmd)
{
	unsigned long flags;

	spin_lock_irqsave(&cmd_mgr->pool_lock, flags);
	cmd->used = 0;
	pr_debug("cmd_array[%d]:%p\n", cmd->array_id, cmd);
	cmd_mgr->users--;
	wake_up_all(&cmd_mgr->users_wait);
	spin_unlock_irqrestore(&cmd_mgr->pool_lock, flags);
}

static void aicwf_cmd_pool_init(struct aicwf_cmd_mgr *cmd_mgr)
{
	int i;

	spin_lock_init(&cmd_mgr->pool_lock);
	cmd_mgr->users = 0;
	init_waitqueue_head(&cmd_mgr->users_wait);
	for (i = 0; i < AICWF_CMD_ARRAY_SIZE; i++) {
		cmd_mgr->pool[i].used = 0;
		cmd_mgr->pool[i].array_id = i;
	}
}

static void cmd_complete(struct aicwf_cmd_mgr *cmd_mgr, struct aicwf_cmd *cmd,
			 int result)
{
	lockdep_assert_held(&cmd_mgr->lock);

	list_del_init(&cmd->list);
	cmd_mgr->queue_sz--;
	cmd->flags |= AICWF_CMD_FLAG_DONE;
	cmd->result = result;
	cmd->e2a_msg = NULL;
	cmd->e2a_msg_len = 0;
	/* The sender or deferred worker still owns the command. */
	complete(&cmd->complete);
}

static int cmd_mgr_wait_complete(struct aicwf_cmd_mgr *cmd_mgr,
				 struct aicwf_cmd *cmd)
{
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	unsigned long tout = msecs_to_jiffies(AICWF_80211_CMD_TIMEOUT_MS *
					    max_t(u32, READ_ONCE(cmd_mgr->queue_sz), 1));
	int ret;

	if (!wait_for_completion_timeout(&cmd->complete, tout)) {
		dev_err(sdiodev->dev, "cmd timed-out\n");
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 2);
		if (ret < 0)
			dev_err(sdiodev->dev, "reg:%d write failed!\n",
				sdiodev->sdio_reg.wakeup_reg);
		cmd_dump(cmd);
		spin_lock_bh(&cmd_mgr->lock);
		/* A confirmation may have arrived at the timeout boundary. */
		if (!(cmd->flags & AICWF_CMD_FLAG_DONE)) {
			if (cmd_mgr->state == AICWF_CMD_MGR_STATE_INITED)
				cmd_mgr->state = AICWF_CMD_MGR_STATE_CRASHED;
			cmd_complete(cmd_mgr, cmd, -ETIMEDOUT);
		}
		spin_unlock_bh(&cmd_mgr->lock);
	}
	return cmd->result;
}

static int cmd_mgr_wait_deferred(struct aicwf_cmd_mgr *cmd_mgr,
				 struct aicwf_cmd *cmd)
{
	int ret;

	/* The worker's bounded CFM wait also covers a deferred caller. */
	wait_for_completion(&cmd->work_complete);
	ret = cmd->result;
	aicwf_cmd_free(cmd_mgr, cmd);
	return ret;
}

int cmd_mgr_queue_force_defer(struct aicwf_cmd_mgr *cmd_mgr,
			      struct aicwf_cmd *cmd)
{
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	struct device *dev = sdiodev->dev;
	bool wait = cmd->e2a_msg;
	int ret;

	spin_lock_bh(&cmd_mgr->lock);

	if (cmd_mgr->state != AICWF_CMD_MGR_STATE_INITED) {
		ret = cmd_mgr->state == AICWF_CMD_MGR_STATE_CRASHED ?
			-EPIPE : -ESHUTDOWN;
		cmd->result = ret;
		spin_unlock_bh(&cmd_mgr->lock);
		kfree(cmd->a2e_msg);
		aicwf_cmd_free(cmd_mgr, cmd);
		return ret;
	}

	if (!list_empty(&cmd_mgr->cmds)) {
		if (cmd_mgr->queue_sz == cmd_mgr->max_queue_sz) {
			dev_err(dev, "too many cmds %d already queued\n",
				cmd_mgr->max_queue_sz);
			cmd->result = -ENOMEM;
			spin_unlock_bh(&cmd_mgr->lock);
			kfree(cmd->a2e_msg);
			aicwf_cmd_free(cmd_mgr, cmd);
			return -ENOMEM;
		}
	}

	cmd->flags |= AICWF_CMD_FLAG_WAIT_PUSH;
	if (!wait)
		cmd->flags |= AICWF_CMD_FLAG_NONBLOCK;

	if (cmd->flags & AICWF_CMD_FLAG_REQ_CFM)
		cmd->flags |= AICWF_CMD_FLAG_WAIT_CFM;

	cmd->tkn = cmd_mgr->next_tkn++;
	cmd->result = -EINPROGRESS;

	init_completion(&cmd->complete);
	init_completion(&cmd->work_complete);

	list_add_tail(&cmd->list, &cmd_mgr->cmds);
	cmd_mgr->queue_sz++;
	WAKE_CMD_WORK(cmd_mgr);
	spin_unlock_bh(&cmd_mgr->lock);
	return wait ? cmd_mgr_wait_deferred(cmd_mgr, cmd) : 0;
}

static int cmd_mgr_queue(struct aicwf_cmd_mgr *cmd_mgr, struct aicwf_cmd *cmd)
{
	int ret;
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	bool defer_push = false;
	bool wait = cmd->e2a_msg;

	spin_lock_bh(&cmd_mgr->lock);

	if (cmd_mgr->state != AICWF_CMD_MGR_STATE_INITED) {
		ret = cmd_mgr->state == AICWF_CMD_MGR_STATE_CRASHED ?
			-EPIPE : -ESHUTDOWN;
		cmd->result = ret;
		spin_unlock_bh(&cmd_mgr->lock);
		kfree(cmd->a2e_msg);
		aicwf_cmd_free(cmd_mgr, cmd);
		return ret;
	}

	if (!list_empty(&cmd_mgr->cmds)) {
		struct aicwf_cmd *last;

		if (cmd_mgr->queue_sz == cmd_mgr->max_queue_sz) {
			dev_err(sdiodev->dev, "too many cmds %d already queued\n",
				cmd_mgr->max_queue_sz);
			cmd->result = -ENOMEM;
			spin_unlock_bh(&cmd_mgr->lock);
			kfree(cmd->a2e_msg);
			aicwf_cmd_free(cmd_mgr, cmd);
			return -ENOMEM;
		}
		last = list_entry(cmd_mgr->cmds.prev, struct aicwf_cmd, list);
		if (last->flags & (AICWF_CMD_FLAG_WAIT_ACK | AICWF_CMD_FLAG_WAIT_PUSH |
				   AICWF_CMD_FLAG_WAIT_CFM)) {
			cmd->flags |= AICWF_CMD_FLAG_WAIT_PUSH;
			defer_push = true;
		}
	}

	if (cmd->flags & AICWF_CMD_FLAG_REQ_CFM)
		cmd->flags |= AICWF_CMD_FLAG_WAIT_CFM;

	cmd->tkn = cmd_mgr->next_tkn++;
	cmd->result = -EINPROGRESS;

	init_completion(&cmd->complete);
	init_completion(&cmd->work_complete);

	list_add_tail(&cmd->list, &cmd_mgr->cmds);
	cmd_mgr->queue_sz++;

	if (cmd->a2e_msg->id == ME_TRAFFIC_IND_REQ ||
	    cmd->a2e_msg->id == MM_SET_ARPOFFLOAD_REQ) {
		defer_push = true;
		cmd->flags |= AICWF_CMD_FLAG_WAIT_PUSH;
	}

	if (defer_push) {
		if (!wait)
			cmd->flags |= AICWF_CMD_FLAG_NONBLOCK;
		WAKE_CMD_WORK(cmd_mgr);
	}
	spin_unlock_bh(&cmd_mgr->lock);
	if (defer_push)
		return wait ? cmd_mgr_wait_deferred(cmd_mgr, cmd) : 0;

	aicwf_set_cmd_tx(sdiodev, cmd->a2e_msg, AICWF_CMD_A2EMSG_LEN(cmd->a2e_msg));
	kfree(cmd->a2e_msg);
	cmd->a2e_msg = NULL;
	ret = cmd_mgr_wait_complete(cmd_mgr, cmd);
	WAKE_CMD_WORK(cmd_mgr);
	aicwf_cmd_free(cmd_mgr, cmd);
	return ret;
}

static int cmd_mgr_llind(struct aicwf_cmd_mgr *cmd_mgr, struct aicwf_cmd *cmd)
{
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	struct device *dev = sdiodev->dev;
	struct aicwf_cmd *cur, *acked = NULL;

	spin_lock_bh(&cmd_mgr->lock);
	list_for_each_entry(cur, &cmd_mgr->cmds, list) {
		if (!acked) {
			if (cur->tkn == cmd->tkn) {
				if (WARN_ON_ONCE(cur != cmd))
					cmd_dump(cmd);
				acked = cur;
				continue;
			}
		}
		if (cur->flags & AICWF_CMD_FLAG_WAIT_PUSH)
			break;
	}
	if (!acked) {
		dev_err(dev, "error: acked cmd not found\n");
	} else {
		cmd->flags &= ~AICWF_CMD_FLAG_WAIT_ACK;
		if (AICWF_CMD_WAIT_COMPLETE(cmd->flags))
			cmd_complete(cmd_mgr, cmd, 0);
	}
	spin_unlock(&cmd_mgr->lock);

	return 0;
}

void cmd_mgr_task_process(struct work_struct *work)
{
	struct aicwf_cmd_mgr *cmd_mgr =
		container_of(work, struct aicwf_cmd_mgr, cmd_work);
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	struct aicwf_cmd *cur, *next;
	bool nonblock, send;

	while (1) {
		next = NULL;
		spin_lock_bh(&cmd_mgr->lock);
		list_for_each_entry(cur, &cmd_mgr->cmds, list) {
			if (cur->flags & AICWF_CMD_FLAG_WAIT_PUSH)
				next = cur;
			break;
		}
		if (!next) {
			spin_unlock_bh(&cmd_mgr->lock);
			break;
		}
		/* Claim the request before teardown can cancel a pending entry. */
		next->flags &= ~AICWF_CMD_FLAG_WAIT_PUSH;
		nonblock = next->flags & AICWF_CMD_FLAG_NONBLOCK;
		send = cmd_mgr->state == AICWF_CMD_MGR_STATE_INITED;
		if (!send)
			cmd_complete(cmd_mgr, next,
				     cmd_mgr->state == AICWF_CMD_MGR_STATE_CRASHED ?
				     -EPIPE : -ESHUTDOWN);
		spin_unlock_bh(&cmd_mgr->lock);

		if (send)
			aicwf_set_cmd_tx(sdiodev, next->a2e_msg,
					 AICWF_CMD_A2EMSG_LEN(next->a2e_msg));
		kfree(next->a2e_msg);
		next->a2e_msg = NULL;
		cmd_mgr_wait_complete(cmd_mgr, next);

		if (nonblock)
			aicwf_cmd_free(cmd_mgr, next);
		else
			/* Last worker access; the caller may now return its CFM. */
			complete(&next->work_complete);
	}
}

static int cmd_mgr_run_callback(struct aicwf_hw *aicwf_hw, struct aicwf_cmd *cmd,
				struct aicwf_cmd_e2amsg *msg, msg_cb_fct cb)
{
	int res;

	if (!cb)
		return 0;

	res = cb(aicwf_hw, cmd, msg);

	return res;
}

static int cmd_mgr_msgind(struct aicwf_cmd_mgr *cmd_mgr,
			  struct aicwf_cmd_e2amsg *msg, msg_cb_fct cb)
{
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	struct aicwf_hw *aicwf_hw = sdiodev->aicwf_hw;
	struct aicwf_cmd *cmd, *pos;
	bool found = false;

	if (msg->param_len > AICWF_CMD_E2AMSG_LEN_MAX)
		return -EMSGSIZE;

	spin_lock_bh(&cmd_mgr->lock);
	if (cmd_mgr->state == AICWF_CMD_MGR_STATE_STOPPING ||
	    cmd_mgr->state == AICWF_CMD_MGR_STATE_DEINIT) {
		spin_unlock_bh(&cmd_mgr->lock);
		return 0;
	}
	list_for_each_entry_safe(cmd, pos, &cmd_mgr->cmds, list) {
		if (cmd->reqid == msg->id &&
		    (cmd->flags & AICWF_CMD_FLAG_WAIT_CFM) &&
		    !(cmd->flags & AICWF_CMD_FLAG_WAIT_PUSH)) {
			if (cmd->e2a_msg && msg->param_len > cmd->e2a_msg_len) {
				spin_unlock_bh(&cmd_mgr->lock);
				dev_err_ratelimited(sdiodev->dev,
						    "oversized confirmation %#x: %u bytes\n",
						    msg->id, msg->param_len);
				return -EMSGSIZE;
			}

			if (msg->id == MM_GET_MAC_ADDR_CFM &&
			    msg->param_len < sizeof(struct mm_get_mac_addr_cfm)) {
				cmd_complete(cmd_mgr, cmd, -EBADMSG);
				spin_unlock_bh(&cmd_mgr->lock);
				dev_err_ratelimited(sdiodev->dev,
						    "short MAC address confirmation\n");
				return -EBADMSG;
			}

			if (msg->id == MM_GET_STA_INFO_CFM &&
			    msg->param_len < offsetofend(struct mm_get_sta_info_cfm, rssi)) {
				cmd_complete(cmd_mgr, cmd, -EBADMSG);
				spin_unlock_bh(&cmd_mgr->lock);
				dev_err_ratelimited(sdiodev->dev,
						    "short station information confirmation\n");
				return -EBADMSG;
			}

			if (msg->id == MM_GET_FW_VERSION_CFM) {
				const struct mm_get_fw_version_cfm *cfm =
					(const void *)msg->param;
				size_t hdr_len = offsetof(struct mm_get_fw_version_cfm,
							  fw_version);

				if (msg->param_len < hdr_len ||
				    cfm->fw_version_len > sizeof(cfm->fw_version) ||
				    cfm->fw_version_len > msg->param_len - hdr_len) {
					cmd_complete(cmd_mgr, cmd, -EBADMSG);
					spin_unlock_bh(&cmd_mgr->lock);
					dev_err_ratelimited(sdiodev->dev,
							    "invalid firmware version confirmation\n");
					return -EBADMSG;
				}
			}

			if (!cmd_mgr_run_callback(aicwf_hw, cmd, msg, cb)) {
				found = true;
				cmd->flags &= ~AICWF_CMD_FLAG_WAIT_CFM;
				if (cmd->e2a_msg && msg->param_len)
					memcpy(cmd->e2a_msg, &msg->param, msg->param_len);

				if (AICWF_CMD_WAIT_COMPLETE(cmd->flags))
					cmd_complete(cmd_mgr, cmd, 0);

				break;
			}
		}
	}
	spin_unlock_bh(&cmd_mgr->lock);

	if (!found)
		cmd_mgr_run_callback(aicwf_hw, NULL, msg, cb);

	return 0;
}

static void cmd_mgr_print(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct aicwf_cmd *cur;

	spin_lock_bh(&cmd_mgr->lock);
	pr_debug("q_sz/max: %2d / %2d - next tkn: %d\n", cmd_mgr->queue_sz,
		 cmd_mgr->max_queue_sz, cmd_mgr->next_tkn);
	list_for_each_entry(cur, &cmd_mgr->cmds, list) {
		cmd_dump(cur);
	}
	spin_unlock_bh(&cmd_mgr->lock);
}

static void cmd_mgr_drain(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct aicwf_cmd *cur, *nxt;
	bool pending, nonblock;

	spin_lock_bh(&cmd_mgr->lock);
	list_for_each_entry_safe(cur, nxt, &cmd_mgr->cmds, list) {
		pending = cur->flags & AICWF_CMD_FLAG_WAIT_PUSH;
		nonblock = cur->flags & AICWF_CMD_FLAG_NONBLOCK;
		if (pending) {
			kfree(cur->a2e_msg);
			cur->a2e_msg = NULL;
		}
		cmd_complete(cmd_mgr, cur, -ESHUTDOWN);
		if (!pending)
			continue;
		/* No worker owns a request still marked WAIT_PUSH. */
		if (nonblock)
			aicwf_cmd_free(cmd_mgr, cur);
		else
			complete(&cur->work_complete);
	}
	spin_unlock_bh(&cmd_mgr->lock);
}

int aicwf_cmd_mgr_init(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct aic_sdio_dev *sdiodev =
		container_of(cmd_mgr, struct aic_sdio_dev, cmd_mgr);
	struct device *dev = sdiodev->dev;

	INIT_LIST_HEAD(&cmd_mgr->cmds);
	cmd_mgr->state = AICWF_CMD_MGR_STATE_DEINIT;
	spin_lock_init(&cmd_mgr->lock);
	aicwf_cmd_pool_init(cmd_mgr);
	cmd_mgr->max_queue_sz = AICWF_CMD_MAX_QUEUED;
	cmd_mgr->queue = &cmd_mgr_queue;
	cmd_mgr->print = &cmd_mgr_print;
	cmd_mgr->drain = &cmd_mgr_drain;
	cmd_mgr->llind = &cmd_mgr_llind;
	cmd_mgr->msgind = &cmd_mgr_msgind;

	INIT_WORK(&cmd_mgr->cmd_work, cmd_mgr_task_process);
	cmd_mgr->cmd_wq = create_singlethread_workqueue("cmd_wq");
	if (!cmd_mgr->cmd_wq) {
		dev_err(dev, "insufficient memory to create cmd workqueue\n");
		return -ENOMEM;
	}
	cmd_mgr->state = AICWF_CMD_MGR_STATE_INITED;
	return 0;
}

void aicwf_cmd_mgr_stop(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct workqueue_struct *wq = READ_ONCE(cmd_mgr->cmd_wq);

	/* Also covers cleanup before init, and repeated teardown. */
	if (!wq)
		return;
	spin_lock_bh(&cmd_mgr->lock);
	cmd_mgr->state = AICWF_CMD_MGR_STATE_STOPPING;
	spin_unlock_bh(&cmd_mgr->lock);
	cmd_mgr->drain(cmd_mgr);
	/* A direct sender may still submit or queue work before its last put. */
	wait_event(cmd_mgr->users_wait, cmd_mgr_idle(cmd_mgr));
	flush_workqueue(wq);
}

void aicwf_cmd_mgr_deinit(struct aicwf_cmd_mgr *cmd_mgr)
{
	struct workqueue_struct *wq = READ_ONCE(cmd_mgr->cmd_wq);

	if (!wq)
		return;
	aicwf_cmd_mgr_stop(cmd_mgr);
	destroy_workqueue(wq);
	WRITE_ONCE(cmd_mgr->cmd_wq, NULL);
	cmd_mgr->state = AICWF_CMD_MGR_STATE_DEINIT;
}

void aicwf_set_cmd_tx(void *dev, struct lmac_msg *msg, uint len)
{
	u8 *buffer = NULL;
	u16 index = 0;
	struct aic_sdio_dev *sdiodev = (struct aic_sdio_dev *)dev;
	struct aicwf_bus *bus = sdiodev->bus_if;

	buffer = bus->cmd_buf;

	memset(buffer, 0, CMD_BUF_MAX);
	buffer[0] = (len + 4) & 0x00ff;
	buffer[1] = ((len + 4) >> 8) & 0x0f;
	buffer[2] = 0x11;

	buffer[3] = aic_chip_cmd_hdr_checksum(sdiodev->aicwf_hw, &buffer[0], 3);

	index += 4;
	/* there is a dummy word */
	index += 4;

	/* make sure little endian */
	put_u16(&buffer[index], msg->id);
	index += 2;
	put_u16(&buffer[index], msg->dest_id);
	index += 2;
	put_u16(&buffer[index], msg->src_id);
	index += 2;
	put_u16(&buffer[index], msg->param_len);
	index += 2;
	memcpy(&buffer[index], (u8 *)msg->param, msg->param_len);

	aicwf_bus_txmsg(bus, buffer, len + 8);
}
