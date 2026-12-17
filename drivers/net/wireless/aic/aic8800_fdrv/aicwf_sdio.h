/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_SDMMC_H_
#define _AICWF_SDMMC_H_

#include "aicwf_cmds.h"
#include <linux/ieee80211.h>
#include <linux/if_ether.h>
#include <linux/semaphore.h>
#include <linux/skbuff.h>
#include <linux/mmc/card.h>
#include <linux/mmc/host.h>
#include <linux/mmc/sdio.h>
#include <linux/mmc/sdio_func.h>
#include <linux/mmc/sdio_ids.h>
#include <linux/wait.h>

#define AICWF_SDIO_NAME         "aicwf_sdio"
#define SDIOWIFI_FUNC_BLOCKSIZE 512

#define SDIOWIFI_BYTEMODE_LEN_REG    0x02
#define SDIOWIFI_INTR_CONFIG_REG     0x04
#define SDIOWIFI_SLEEP_REG           0x05
#define SDIOWIFI_WAKEUP_REG          0x09
#define SDIOWIFI_FLOW_CTRL_REG       0x0A
#define SDIOWIFI_REGISTER_BLOCK      0x0B
#define SDIOWIFI_BYTEMODE_ENABLE_REG 0x11
#define SDIOWIFI_BLOCK_CNT_REG       0x12
#define SDIOWIFI_FLOWCTRL_MASK_REG   0x7F
#define SDIOWIFI_WR_FIFO_ADDR        0x07
#define SDIOWIFI_RD_FIFO_ADDR        0x08

#define SDIOWIFI_INTR_ENABLE_REG_V3      0x00
#define SDIOWIFI_INTR_PENDING_REG_V3     0x01
#define SDIOWIFI_INTR_TO_DEVICE_REG_V3   0x02
#define SDIOWIFI_FLOW_CTRL_Q1_REG_V3     0x03
#define SDIOWIFI_MISC_INT_STATUS_REG_V3  0x04
#define SDIOWIFI_BYTEMODE_LEN_REG_V3     0x05
#define SDIOWIFI_BYTEMODE_LEN_MSB_REG_V3 0x06
#define SDIOWIFI_BYTEMODE_ENABLE_REG_V3  0x07
#define SDIOWIFI_MISC_CTRL_REG_V3        0x08
#define SDIOWIFI_FLOW_CTRL_Q2_REG_V3     0x09
#define SDIOWIFI_CLK_TEST_RESULT_REG_V3  0x0A
#define SDIOWIFI_RD_FIFO_ADDR_V3         0x0F
#define SDIOWIFI_WR_FIFO_ADDR_V3         0x10

#define SDIOCLK_FREE_RUNNING_BIT BIT(6)

#define SDIOWIFI_CLOCK_V3 150000000 /* target SDIO clock rate, SDIO v3 chips */

#define SDIOWIFI_PWR_CTRL_INTERVAL 30
#define FLOW_CTRL_RETRY_COUNT      50
#define BUFFER_SIZE                1536
#define TAIL_LEN                   4
#define TXQLEN                     (2048 * 4)

#define SDIO_SLEEP_ST  0
#define SDIO_ACTIVE_ST 1

#define DATA_FLOW_CTRL_THRESH 2

/* SDIO Device ID */
#define SDIO_VENDOR_ID_AIC8800D80 0xc8a1
#define SDIO_VENDOR_ID_AIC8800D80N 0xc8a1

#define SDIO_DEVICE_ID_AIC8800D80 0x0082
#define SDIO_DEVICE_ID_AIC8800D80N  0x9081
#define SDIO_DEVICE_ID_AIC8800D80LN 0x9082
#define SDIO_DEVICE_ID_AIC8800D40N  0x9084
#define SDIO_DEVICE_ID_AIC8800D40LN 0x9085

enum sdio_type {
	SDIO_TYPE_DATA = 0X00,
	SDIO_TYPE_CFG = 0X10,
	SDIO_TYPE_CFG_CMD_RSP = 0X11,
	SDIO_TYPE_CFG_DATA_CFM = 0X12,
	SDIO_TYPE_CFG_PRINT = 0X13
};

enum AICWF_IC {
	PRODUCT_ID_AIC8800D80 = 3,
	PRODUCT_ID_AIC8800D80N = 4,
};

struct aicwf_hw;
struct wakeup_source;
struct aic_sdio_chip_hw;

struct aic_sdio_reg {
	u8 bytemode_len_reg;
	u8 intr_config_reg;
	u8 sleep_reg;
	u8 wakeup_reg;
	u8 flow_ctrl_reg;
	u8 register_block;
	u8 bytemode_enable_reg;
	u8 block_cnt_reg;
	u8 misc_int_status_reg;
	u8 rd_fifo_addr;
	u8 wr_fifo_addr;
};

struct aic_sdio_dev {
	struct aicwf_hw *aicwf_hw;
	/* Platform of this device, %NULL until platform init has succeeded */
	struct aicwf_plat *plat;
	struct sdio_func *func;
	struct sdio_func *func2;
	struct device *dev;
	struct aicwf_bus *bus_if;
	struct aicwf_cmd_mgr cmd_mgr;

	struct aicwf_rx_priv *rx_priv;
	struct aicwf_tx_priv *tx_priv;
	u32 state;
	bool irq_claimed;
	bool quiesced;

	/* for sdio pwr ctrl */
	struct timer_list timer;
	uint active_duration;
	struct completion pwrctrl_trgg;
	struct task_struct *pwrctl_tsk;
	/* lock for pwrctl */
	spinlock_t pwrctl_lock;
	struct semaphore pwrctl_wakeup_sema;
	/* The firmware has been booted; until then the bootrom answers. */
	bool fw_running;
	u16 chipid;
	/* Properties of the chip, selected from @chipid at probe time */
	const struct aic_sdio_chip_hw *chip_hw;
	struct aic_sdio_reg sdio_reg;

	/* lock for ws */
	spinlock_t wslock;
	atomic_t suspending;
	atomic_t activity_count;
	wait_queue_head_t activity_waitq;

};

int aicwf_sdio_readb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 *val);
int aicwf_sdio_writeb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 val);
void aicwf_sdio_hal_irqhandler(struct sdio_func *func);
bool aicwf_sdio_activity_get(struct aicwf_hw *aicwf_hw,
			     struct wakeup_source *ws);
void aicwf_sdio_activity_put(struct aicwf_hw *aicwf_hw,
			     struct wakeup_source *ws);
bool aicwf_sdio_scan_activity_get(struct aicwf_hw *aicwf_hw);
void aicwf_sdio_scan_activity_put(struct aicwf_hw *aicwf_hw);
int aicwf_sdio_func2_readb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 *val);
int aicwf_sdio_func2_writeb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 val);

struct sk_buff *aicwf_sdio_readframes(struct aic_sdio_dev *sdiodev);

void aicwf_sdio_pwrctl_timer(struct aic_sdio_dev *sdiodev, uint duration);
int aicwf_sdio_pwr_stctl(struct aic_sdio_dev *sdiodev, uint target);
int aicwf_sdio_sleep_allow(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_wakeup(struct aic_sdio_dev *sdiodev);

void aicwf_sdio_reg_init(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_func_init(struct aic_sdio_dev *sdiodev);
int aicwf_sdiov3_func_init(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_fw_started(struct aic_sdio_dev *sdiodev);
void aicwf_sdio_func_deinit(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_flow_ctrl(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_flow_ctrl_msg(struct aic_sdio_dev *sdiodev);
int aicwf_sdio_recv_pkt(struct aic_sdio_dev *sdiodev, struct sk_buff *skbbuf,
			u32 size);
int aicwf_sdio_send_pkt(struct aic_sdio_dev *sdiodev, u8 *buf, uint count);
void *aicwf_sdio_bus_init(struct aic_sdio_dev *sdiodev);
void aicwf_sdio_quiesce(struct aic_sdio_dev *sdiodev);
void aicwf_sdio_release(struct aic_sdio_dev *sdiodev);
void aicwf_sdio_exit(void);
int aicwf_sdio_register(void);
int aicwf_sdio_txpkt(struct aic_sdio_dev *sdiodev, struct sk_buff *pkt);
int sdio_bustx_thread(void *data);
int sdio_busrx_thread(void *data);
int aicwf_sdio_aggr(struct aicwf_tx_priv *tx_priv, struct sk_buff *pkt);
int aicwf_sdio_send(struct aicwf_tx_priv *tx_priv, u8 txnow);
void aicwf_sdio_aggr_send(struct aicwf_tx_priv *tx_priv);
void aicwf_sdio_aggrbuf_reset(struct aicwf_tx_priv *tx_priv);

u8 crc8_ponl_107(u8 *p_buffer, uint16_t cal_size);

#endif /*_AICWF_SDMMC_H_*/
