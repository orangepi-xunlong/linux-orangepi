/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_CMDS_H_
#define _AICWF_CMDS_H_

#include "lmac_msg.h"
#include "ipc_shared.h"
#include <linux/completion.h>
#include <linux/module.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

#define AICWF_80211_CMD_TIMEOUT_MS 6000

#define AICWF_CMD_FLAG_NONBLOCK  BIT(0)
#define AICWF_CMD_FLAG_REQ_CFM   BIT(1)
#define AICWF_CMD_FLAG_WAIT_PUSH BIT(2)
#define AICWF_CMD_FLAG_WAIT_ACK  BIT(3)
#define AICWF_CMD_FLAG_WAIT_CFM  BIT(4)
#define AICWF_CMD_FLAG_DONE      BIT(5)
/* ATM IPC design makes it possible to get the CFM before the ACK,
 * otherwise this could have simply been a state enum
 */
#define AICWF_CMD_WAIT_COMPLETE(flags)                                          \
	(!((flags) & (AICWF_CMD_FLAG_WAIT_ACK | AICWF_CMD_FLAG_WAIT_CFM)))

#define AICWF_CMD_MAX_QUEUED 16

/* Number of commands that can be in flight at the same time */
#define AICWF_CMD_ARRAY_SIZE      20
#define AICWF_CMD_HIGH_WATER_SIZE (AICWF_CMD_ARRAY_SIZE / 2)

#define aicwf_cmd_e2amsg         ipc_e2a_msg
#define aicwf_cmd_a2emsg         lmac_msg
#define AICWF_CMD_A2EMSG_LEN(m)  (sizeof(struct lmac_msg) + (m)->param_len)
#define AICWF_CMD_E2AMSG_LEN_MAX (IPC_E2A_MSG_PARAM_SIZE * 4)

#define WAKE_CMD_WORK(_cmd_mgr)							\
	do {									\
		struct aicwf_cmd_mgr *__mgr = (_cmd_mgr);                        \
		queue_work((__mgr)->cmd_wq, &__mgr->cmd_work);		        \
	} while (0)

struct aicwf_hw;
struct aicwf_cmd;
typedef int (*msg_cb_fct)(struct aicwf_hw *aicwf_hw, struct aicwf_cmd *cmd,
			  struct aicwf_cmd_e2amsg *msg);

enum aicwf_cmd_mgr_state {
	AICWF_CMD_MGR_STATE_DEINIT,
	AICWF_CMD_MGR_STATE_INITED,
	AICWF_CMD_MGR_STATE_CRASHED,
	AICWF_CMD_MGR_STATE_STOPPING,
};

struct aicwf_cmd {
	struct list_head list;
	lmac_msg_id_t id;
	lmac_msg_id_t reqid;
	struct aicwf_cmd_a2emsg *a2e_msg;
	char *e2a_msg;
	size_t e2a_msg_len;
	u32 tkn;
	u16 flags;

	struct completion complete;
	/* The deferred worker has finished using this command. */
	struct completion work_complete;
	int result;
	u8 used;
	int array_id;
};

struct aicwf_cmd_mgr {
	enum aicwf_cmd_mgr_state state;
	/* Protects manager state, the command queue and command completion flags. */
	spinlock_t lock;
	u32 next_tkn;
	u32 queue_sz;
	u32 max_queue_sz;

	struct list_head cmds;

	int (*queue)(struct aicwf_cmd_mgr *mgr, struct aicwf_cmd *cmd);
	int (*llind)(struct aicwf_cmd_mgr *mgr, struct aicwf_cmd *cmd);
	int (*msgind)(struct aicwf_cmd_mgr *mgr, struct aicwf_cmd_e2amsg *msg, msg_cb_fct cb);
	void (*print)(struct aicwf_cmd_mgr *mgr);
	void (*drain)(struct aicwf_cmd_mgr *mgr);

	struct work_struct cmd_work;
	struct workqueue_struct *cmd_wq;

	/* Commands are taken from this pool */
	struct aicwf_cmd pool[AICWF_CMD_ARRAY_SIZE];
	/* Protects the @used flag of every entry of @pool and @users. */
	spinlock_t pool_lock;
	/* Send callers and borrowed commands must exit before device teardown. */
	unsigned int users;
	wait_queue_head_t users_wait;
};

static inline void put_u16(u8 *buf, u16 data)
{
	buf[0] = (u8)(data & 0x00ff);
	buf[1] = (u8)((data >> 8) & 0x00ff);
}

int aicwf_cmd_mgr_init(struct aicwf_cmd_mgr *cmd_mgr);
int aicwf_cmd_mgr_get(struct aicwf_cmd_mgr *cmd_mgr);
void aicwf_cmd_mgr_put(struct aicwf_cmd_mgr *cmd_mgr);
void aicwf_cmd_mgr_stop(struct aicwf_cmd_mgr *cmd_mgr);
void aicwf_cmd_mgr_deinit(struct aicwf_cmd_mgr *cmd_mgr);
int cmd_mgr_queue_force_defer(struct aicwf_cmd_mgr *cmd_mgr,
			      struct aicwf_cmd *cmd);
void aicwf_set_cmd_tx(void *dev, struct lmac_msg *msg, uint len);
void cmd_mgr_task_process(struct work_struct *work);
struct aicwf_cmd *aicwf_cmd_malloc(struct aicwf_cmd_mgr *cmd_mgr);
void aicwf_cmd_free(struct aicwf_cmd_mgr *cmd_mgr, struct aicwf_cmd *cmd);

#endif /* _AICWF_CMDS_H_ */
