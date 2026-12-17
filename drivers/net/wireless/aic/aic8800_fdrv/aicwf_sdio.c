// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * SDIO function declarations
 *
 */

#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/pm.h>
#include <linux/semaphore.h>

#include "aicwf_sdio.h"
#include "aicwf_txrxif.h"
#include "aicwf_defs.h"
#include "aicwf_msg_tx.h"
#include "aicwf_main.h"
#include "aicwf_platform.h"
#include "sdio_host.h"
#include "aicwf_chip_ops.h"

/*
 * Wakeup sources report PM events; they are not a driver-side completion
 * mechanism. Track SDIO work explicitly so suspend can quiesce it without
 * inspecting wakeup-source internals.
 */
bool aicwf_sdio_activity_get(struct aicwf_hw *aicwf_hw,
			     struct wakeup_source *ws)
{
	struct aic_sdio_dev *sdiodev;

	if (!aicwf_hw || !ws)
		return false;

	sdiodev = aicwf_hw->sdiodev;
	if (!sdiodev || READ_ONCE(sdiodev->quiesced) ||
	    unlikely(atomic_read(&sdiodev->suspending)))
		return false;

	atomic_inc(&sdiodev->activity_count);
	/* Order the activity increment before checking the suspend gate. */
	smp_mb__after_atomic();
	if (READ_ONCE(sdiodev->quiesced) ||
	    unlikely(atomic_read(&sdiodev->suspending))) {
		if (atomic_dec_and_test(&sdiodev->activity_count))
			wake_up_all(&sdiodev->activity_waitq);
		return false;
	}

	__pm_stay_awake(ws);
	return true;
}

void aicwf_sdio_activity_put(struct aicwf_hw *aicwf_hw,
			     struct wakeup_source *ws)
{
	struct aic_sdio_dev *sdiodev;

	if (!aicwf_hw || !ws)
		return;

	sdiodev = aicwf_hw->sdiodev;
	if (!sdiodev)
		return;

	__pm_relax(ws);
	/*
	 * Keep the PM release before exposing count == 0 to a suspend waiter.
	 * atomic_add_unless() prevents a bad duplicate put from underflowing the
	 * accounting and making all later suspend attempts time out.
	 */
	if (WARN_ON_ONCE(!atomic_add_unless(&sdiodev->activity_count, -1, 0)))
		return;

	if (atomic_read(&sdiodev->activity_count) == 0)
		wake_up_all(&sdiodev->activity_waitq);
}

bool aicwf_sdio_scan_activity_get(struct aicwf_hw *aicwf_hw)
{
	if (!aicwf_hw)
		return false;

	/* Reserve the terminal put before taking the shared wakeup source. */
	if (WARN_ON_ONCE(atomic_cmpxchg(&aicwf_hw->scan_activity_held, 0, 1)))
		return false;

	if (!aicwf_sdio_activity_get(aicwf_hw, aicwf_hw->ws_scan)) {
		atomic_set(&aicwf_hw->scan_activity_held, 0);
		return false;
	}

	return true;
}

void aicwf_sdio_scan_activity_put(struct aicwf_hw *aicwf_hw)
{
	if (aicwf_hw && atomic_xchg(&aicwf_hw->scan_activity_held, 0))
		aicwf_sdio_activity_put(aicwf_hw, aicwf_hw->ws_scan);
}

#define AICWF_SDIO_TX_AGGR_MAX 32

int aicwf_sdio_readb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 *val)
{
	int ret;

	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}
	sdio_claim_host(sdiodev->func);
	*val = sdio_readb(sdiodev->func, regaddr, &ret);
	sdio_release_host(sdiodev->func);
	return ret;
}

int aicwf_sdio_writeb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 val)
{
	int ret;

	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}
	sdio_claim_host(sdiodev->func);
	sdio_writeb(sdiodev->func, val, regaddr, &ret);
	sdio_release_host(sdiodev->func);
	return ret;
}

int aicwf_sdio_func2_readb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 *val)
{
	int ret;

	sdio_claim_host(sdiodev->func2);
	*val = sdio_readb(sdiodev->func2, regaddr, &ret);
	sdio_release_host(sdiodev->func2);
	return ret;
}

int aicwf_sdio_func2_writeb(struct aic_sdio_dev *sdiodev, uint regaddr, u8 val)
{
	int ret;

	sdio_claim_host(sdiodev->func2);
	sdio_writeb(sdiodev->func2, val, regaddr, &ret);
	sdio_release_host(sdiodev->func2);
	return ret;
}

int aicwf_sdio_flow_ctrl_msg(struct aic_sdio_dev *sdiodev)
{
	int ret = -1;
	u8 fc_reg = 0;
	u32 count = 0;

	while (true) {
		ret =
			aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.flow_ctrl_reg, &fc_reg);
		if (ret)
			return -1;

		if (sdiodev->chip_hw->need_flowctrl_mask)
			fc_reg &= SDIOWIFI_FLOWCTRL_MASK_REG;

		if (fc_reg != 0) {
			ret = fc_reg;
			if (ret > AICWF_SDIO_TX_AGGR_MAX)
				ret = AICWF_SDIO_TX_AGGR_MAX;
			return ret;
		}
		if (count >= FLOW_CTRL_RETRY_COUNT) {
			ret = -fc_reg;
			break;
		}
		count++;
		if (count < 30)
			usleep_range(50, 100);
		else if (count < 40)
			usleep_range(2000, 2500);
		else
			usleep_range(10000, 12000);
	}

	return ret;
}

int aicwf_sdio_flow_ctrl(struct aic_sdio_dev *sdiodev)
{
	int ret = -1;
	u8 fc_reg = 0;
	u32 count = 0;

	while (true) {
		ret =
			aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.flow_ctrl_reg, &fc_reg);
		if (ret)
			return -1;

		if (sdiodev->chip_hw->need_flowctrl_mask)
			fc_reg &= SDIOWIFI_FLOWCTRL_MASK_REG;

		if (fc_reg > DATA_FLOW_CTRL_THRESH) {
			ret = fc_reg;
			if (ret > AICWF_SDIO_TX_AGGR_MAX)
				ret = AICWF_SDIO_TX_AGGR_MAX;
			return ret;
		}
		if (count >= FLOW_CTRL_RETRY_COUNT) {
			ret = -fc_reg;
			break;
		}
		count++;
		if (count < 30)
			usleep_range(50, 50);
		else if (count < 40)
			usleep_range(2000, 2500);
		else
			usleep_range(10000, 12000);
	}

	return ret;
}

int aicwf_sdio_send_pkt(struct aic_sdio_dev *sdiodev, u8 *buf, uint count)
{
	int ret = 0;

	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}

	sdio_claim_host(sdiodev->func);
	ret =
		sdio_writesb(sdiodev->func, sdiodev->sdio_reg.wr_fifo_addr, buf, count);
	sdio_release_host(sdiodev->func);

	return ret;
}

int aicwf_sdio_recv_pkt(struct aic_sdio_dev *sdiodev, struct sk_buff *skbbuf,
			u32 size)
{
	int ret;

	if (!skbbuf || !size || size > skb_tailroom(skbbuf))
		return -EINVAL;
	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return -ENODEV;
	}

	sdio_claim_host(sdiodev->func);
	ret = sdio_readsb(sdiodev->func, skb_tail_pointer(skbbuf),
			  sdiodev->sdio_reg.rd_fifo_addr, size);
	sdio_release_host(sdiodev->func);

	if (ret < 0)
		return ret;
	skb_put(skbbuf, size);

	return ret;
}

/*
 * Power-cycle the chip through the host's mmc-pwrseq so the firmware stops
 * and the chip is back in bootrom for the next probe. Only function 1 is
 * bound, so the MMC core resets the card directly instead of rescanning it.
 *
 * mmc-pwrseq-simple takes a single reset GPIO as a shared reset control, so
 * when the Bluetooth driver holds the same line deasserted the chip is not
 * actually reset or powered off here.
 */
static void aicwf_sdio_hw_reset(struct sdio_func *func)
{
	int ret;

	sdio_claim_host(func);
	ret = mmc_hw_reset(func->card);
	sdio_release_host(func);
	if (ret < 0)
		dev_warn(&func->dev, "chip reset failed: %d\n", ret);
}

static int aicwf_sdio_probe(struct sdio_func *func,
			    const struct sdio_device_id *id)
{
	struct aic_sdio_dev *sdiodev;
	struct aicwf_bus *bus_if;
	int err = -ENODEV;
	u16 chipid;

	dev_dbg(&func->dev, "%d\n", func->num);
	dev_dbg(&func->dev, "class=%x\n", func->class);
	dev_dbg(&func->dev, "sdio vendor ID: 0x%04x\n", func->vendor);
	dev_dbg(&func->dev, "sdio device ID: 0x%04x\n", func->device);
	dev_dbg(&func->dev, "function#: %d\n", func->num);

	if (func->num != 1)
		return err;

	bus_if =
		kzalloc_obj(*bus_if, GFP_KERNEL);
	if (!bus_if) {
		dev_err(&func->dev, "alloc bus fail\n");
		return -ENOMEM;
	}

	sdiodev =
		kzalloc_obj(*sdiodev, GFP_KERNEL);
	if (!sdiodev) {
		dev_err(&func->dev, "alloc sdiodev fail\n");
		kfree(bus_if);
		return -ENOMEM;
	}

	err = aicwf_sdio_chipmatch(func->vendor, func->device, &chipid);
	if (err) {
		dev_err(&func->dev, "unsupported SDIO device %04x:%04x\n",
			func->vendor, func->device);
		kfree(sdiodev);
		kfree(bus_if);
		return err;
	}
	sdiodev->chipid = chipid;
	sdiodev->chip_hw = aic_sdio_get_props(chipid);

	sdiodev->func = func;
	sdiodev->bus_if = bus_if;
	bus_if->sdiodev = sdiodev;

	dev_set_drvdata(&func->dev, bus_if);
	sdiodev->dev = &func->dev;

	if (sdiodev->chip_hw->use_func2)
		sdiodev->func2 = func->card->sdio_func[1];

	/* sdio func init start */
	if (!sdiodev->chip_hw->use_sdiov3_func)
		err = aicwf_sdio_func_init(sdiodev);
	else
		err = aicwf_sdiov3_func_init(sdiodev);

	if (err < 0) {
		dev_err(&func->dev, "sdio func init fail\n");
		goto fail;
	}
	/* sdio func init end */

	if (!aicwf_sdio_bus_init(sdiodev)) {
		dev_err(&func->dev, "sdio bus init fail\n");
		err = -ENODEV;
		goto fail;
	}

	err = aicwf_sdio_platform_init(sdiodev);
	if (err) {
		dev_err_probe(&func->dev, err, "platform init fail\n");
		goto fail_release;
	}
	device_disable_async_suspend(sdiodev->dev);

	return 0;
fail_release:
	aicwf_sdio_release(sdiodev);
	aicwf_sdio_func_deinit(sdiodev);
	aicwf_sdio_hw_reset(func);
	goto fail_free;
fail:
	aicwf_sdio_func_deinit(sdiodev);
fail_free:
	dev_set_drvdata(&func->dev, NULL);
	kfree(sdiodev);
	kfree(bus_if);
	return err;
}

static void aicwf_sdio_remove(struct sdio_func *func)
{
	struct aicwf_bus *bus_if = NULL;
	struct aic_sdio_dev *sdiodev = NULL;

	bus_if = dev_get_drvdata(&func->dev);
	if (!bus_if)
		return;

	sdiodev = bus_if->sdiodev;
	if (!sdiodev)
		return;

	aicwf_sdio_release(sdiodev);
	aicwf_sdio_func_deinit(sdiodev);
	aicwf_sdio_hw_reset(func);
	kfree(sdiodev->plat);
	dev_set_drvdata(&sdiodev->func->dev, NULL);
	kfree(sdiodev);
	kfree(bus_if);
}

static int aicwf_sdio_suspend(struct device *dev)
{
	int ret = 0;
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;
	mmc_pm_flag_t sdio_flags;
	struct aicwf_vif *aicwf_vif, *tmp;
	int sus_abort = 0;

	/* Check host PM support before changing network or chip state. */
	sdio_flags = sdio_get_host_pm_caps(sdiodev->func);
	if (!(sdio_flags & MMC_PM_KEEP_POWER))
		return -EINVAL;
	ret = sdio_set_host_pm_flags(sdiodev->func, MMC_PM_KEEP_POWER);
	if (ret)
		return ret;

	list_for_each_entry_safe(aicwf_vif, tmp, &sdiodev->aicwf_hw->vifs, list) {
		if (aicwf_vif->ndev)
			netif_device_detach(aicwf_vif->ndev);
	}

	aicwf_sdio_pwr_stctl(sdiodev, SDIO_ACTIVE_ST);
	if (sdiodev->chip_hw->auto_ps_support) {
		dev_dbg(dev, "auto_ps enter\n");
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x8);
		if (ret)
			dev_err(dev, "sdio enter auto_ps fail\n");
	}

	atomic_set(&sdiodev->suspending, 1);
	/* Publish the suspend gate before checking outstanding activity. */
	smp_mb__after_atomic();
	if (!wait_event_timeout(sdiodev->activity_waitq,
				atomic_read(&sdiodev->activity_count) == 0,
				msecs_to_jiffies(600)))
		sus_abort = 1;
	if (sus_abort) {
		atomic_set(&sdiodev->suspending, 0);
		dev_dbg(dev, "ws active dont suspend\n");

		aicwf_sdio_pwr_stctl(sdiodev, SDIO_ACTIVE_ST);
		if (sdiodev->chip_hw->auto_ps_support) {
			dev_dbg(dev, "auto_ps abort\n");
			ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x8);
			if (ret)
				dev_err(dev, "sdio exit auto_ps fail\n");
		}
		list_for_each_entry_safe(aicwf_vif, tmp, &sdiodev->aicwf_hw->vifs, list) {
			if (aicwf_vif->ndev) {
				dev_dbg(dev, "suspend restore\n");
				netif_device_attach(aicwf_vif->ndev);
			}
		}
		return -EBUSY;
	}

	aicwf_sdio_pwr_stctl(sdiodev, SDIO_SLEEP_ST);

	return 0;
}

static int aicwf_sdio_resume(struct device *dev)
{
	int ret;
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;
	struct aicwf_vif *aicwf_vif, *tmp;

	list_for_each_entry_safe(aicwf_vif, tmp, &sdiodev->aicwf_hw->vifs, list) {
		if (aicwf_vif->ndev) {
			dev_dbg(dev, "resume netif_attach\n");
			netif_device_attach(aicwf_vif->ndev);
		}
	}

	aicwf_sdio_pwr_stctl(sdiodev, SDIO_ACTIVE_ST);

	if (sdiodev->chip_hw->auto_ps_support) {
		dev_dbg(dev, "auto_ps exit\n");
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x8);
		if (ret)
			dev_err(dev, "sdio exit auto_ps fail\n");
	}

	atomic_set(&sdiodev->suspending, 0);

	return 0;
}

static const struct sdio_device_id aicwf_sdmmc_ids[] = {
	{SDIO_DEVICE(SDIO_VENDOR_ID_AIC8800D80, SDIO_DEVICE_ID_AIC8800D80)},
	{SDIO_DEVICE(SDIO_VENDOR_ID_AIC8800D80N, SDIO_DEVICE_ID_AIC8800D80N)},
	{SDIO_DEVICE(SDIO_VENDOR_ID_AIC8800D80N, SDIO_DEVICE_ID_AIC8800D80LN)},
	{SDIO_DEVICE(SDIO_VENDOR_ID_AIC8800D80N, SDIO_DEVICE_ID_AIC8800D40N)},
	{SDIO_DEVICE(SDIO_VENDOR_ID_AIC8800D80N, SDIO_DEVICE_ID_AIC8800D40LN)},
	{},
};

MODULE_DEVICE_TABLE(sdio, aicwf_sdmmc_ids);

static DEFINE_SIMPLE_DEV_PM_OPS(aicwf_sdio_pm_ops, aicwf_sdio_suspend,
			       aicwf_sdio_resume);

static struct sdio_driver aicwf_sdio_driver = {
	.probe = aicwf_sdio_probe,
	.remove = aicwf_sdio_remove,
	.name = AICWF_SDIO_NAME,
	.id_table = aicwf_sdmmc_ids,
	.drv = {
		.pm = pm_sleep_ptr(&aicwf_sdio_pm_ops),
	},
};

int aicwf_sdio_register(void)
{
	return sdio_register_driver(&aicwf_sdio_driver);
}

void aicwf_sdio_exit(void)
{
	sdio_unregister_driver(&aicwf_sdio_driver);
}

/*
 * Until the firmware is running the bootrom answers the power handshake:
 * it acknowledges a wakeup request in the sleep register and is put back
 * to sleep through the same register.
 */
static int aicwf_sdio_bootrom_wakeup(struct aic_sdio_dev *sdiodev)
{
	int ret = 0;
	int read_retry;
	int write_retry = 20;
	u8 val;

	while (write_retry) {
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg,
					sdiodev->chip_hw->wakeup_reg_val);
		if (ret) {
			dev_err(sdiodev->dev, "sdio wakeup fail\n");
			ret = -1;
		} else {
			read_retry = 10;
			while (read_retry) {
				ret = aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.sleep_reg,
						       &val);
				if (ret == 0 && val & 0x10)
					break;
				read_retry--;
				usleep_range(30, 50);
			}
			if (read_retry != 0)
				break;
		}
		dev_dbg(sdiodev->dev, "write retry:  %d\n", write_retry);
		write_retry--;
		usleep_range(30, 50);
	}

	sdiodev->state = SDIO_ACTIVE_ST;
	aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);

	return ret;
}

static int aicwf_sdio_bootrom_sleep_allow(struct aic_sdio_dev *sdiodev)
{
	int ret = 0;

	if (sdiodev->state == SDIO_ACTIVE_ST) {
		dev_dbg(sdiodev->dev, "s\n");
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.sleep_reg, 0x10);
		if (ret)
			dev_err(sdiodev->dev, "write sleep fail\n");
		sdiodev->state = SDIO_SLEEP_ST;
		aicwf_sdio_pwrctl_timer(sdiodev, 0);
	} else {
		aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);
	}

	return ret;
}

int aicwf_sdio_wakeup(struct aic_sdio_dev *sdiodev)
{
	int ret = 0;
	int read_retry;
	int write_retry = 1;
	int wakeup_reg_val = 0;

	if (!sdiodev->fw_running)
		return aicwf_sdio_bootrom_wakeup(sdiodev);

	wakeup_reg_val = sdiodev->chip_hw->wakeup_reg_val;

	if (sdiodev->state == SDIO_SLEEP_ST) {
		dev_dbg(sdiodev->dev, "w\n");

		while (write_retry) {
			ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg,
						wakeup_reg_val);
			if (ret) {
				dev_err(sdiodev->dev, "sdio wakeup fail\n");
				ret = -1;
			} else {
				read_retry = 50;
				while (read_retry) {
					u8 val;

					ret = aicwf_sdio_readb(sdiodev,
							       sdiodev->sdio_reg.wakeup_reg,
							       &val);
					if (ret < 0)
						dev_err(sdiodev->dev, "sdio wakeup read fail\n");
					else if ((val & 0x1) == 0)
						break;
					read_retry--;
					usleep_range(50, 60);
				}
				if (read_retry != 0)
					break;
			}
			dev_dbg(sdiodev->dev, "write retry:  %d\n", write_retry);
			write_retry--;
			usleep_range(40, 50);
		}

		sdiodev->state = SDIO_ACTIVE_ST;
		aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);
	}
	return ret;
}

int aicwf_sdio_sleep_allow(struct aic_sdio_dev *sdiodev)
{
	int ret = 0;
	struct aicwf_bus *bus_if = sdiodev->bus_if;
	struct aicwf_hw *aicwf_hw = sdiodev->aicwf_hw;
	u8 read_retry;
	u8 val;

	if (bus_if->state == BUS_DOWN_ST) {
		ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.sleep_reg, 0x10);
		if (ret)
			dev_err(sdiodev->dev, "write sleep fail\n");
		aicwf_sdio_pwrctl_timer(sdiodev, 0);
		return ret;
	}

	if (!sdiodev->fw_running)
		return aicwf_sdio_bootrom_sleep_allow(sdiodev);

	dev_dbg(sdiodev->dev, "sleep: %d, %d\n", sdiodev->state, aicwf_hw->scanning);
	if (sdiodev->state == SDIO_ACTIVE_ST && !aicwf_hw->scanning &&
	    (int)(atomic_read(&sdiodev->tx_priv->tx_pktcnt) <= 0) &&
	    !sdiodev->tx_priv->cmd_txstate &&
	    (int)(atomic_read(&sdiodev->rx_priv->rx_cnt) == 0)) {
		dev_dbg(sdiodev->dev, "s\n");
		if (!sdiodev->chip_hw->use_func2) {
			if (aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x02) < 0)
				dev_err(sdiodev->dev, "reg:%d write failed\n",
					sdiodev->sdio_reg.wakeup_reg);
		} else {
			if (aicwf_sdio_func2_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x2) < 0)
				dev_err(sdiodev->dev, "reg:%d write failed\n",
					sdiodev->sdio_reg.wakeup_reg);
			read_retry = 100;
			while (read_retry) {
				val = 0;
				if (aicwf_sdio_func2_readb(sdiodev,
							   sdiodev->sdio_reg.wakeup_reg,
							   &val) < 0)
					dev_err(sdiodev->dev, "reg %d read fail\n",
						sdiodev->sdio_reg.wakeup_reg);
				else if ((val & 0x2) == 0)
					break;
				dev_err(sdiodev->dev, "val:%d\n", val);
				read_retry--;
				if (read_retry < 90)
					dev_dbg(sdiodev->dev, "warning: read cnt %d\n", read_retry);
				usleep_range(50, 60);
			}
		}
		sdiodev->state = SDIO_SLEEP_ST;
		aicwf_sdio_pwrctl_timer(sdiodev, 0);
	} else {
		aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);
	}

	return ret;
}

int aicwf_sdio_pwr_stctl(struct aic_sdio_dev *sdiodev, uint target)
{
	int ret = 0;

	if (sdiodev->bus_if->state == BUS_DOWN_ST)
		return -1;

	down(&sdiodev->pwrctl_wakeup_sema);

	if (sdiodev->state == target) {
		if (target == SDIO_ACTIVE_ST)
			aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);
		up(&sdiodev->pwrctl_wakeup_sema);
		return ret;
	}

	switch (target) {
	case SDIO_ACTIVE_ST:
		aicwf_sdio_wakeup(sdiodev);
		break;
	case SDIO_SLEEP_ST:
		aicwf_sdio_sleep_allow(sdiodev);
		break;
	}

	up(&sdiodev->pwrctl_wakeup_sema);
	return ret;
}

int aicwf_sdio_txpkt(struct aic_sdio_dev *sdiodev, struct sk_buff *pkt)
{
	int ret = 0;
	u32 len = 0;
	struct aicwf_bus *bus_if = dev_get_drvdata(sdiodev->dev);

	if (bus_if->state == BUS_DOWN_ST) {
		dev_dbg(sdiodev->dev, "tx bus is down\n");
		return -EINVAL;
	}

	len = pkt->len;
	len = (len + SDIOWIFI_FUNC_BLOCKSIZE - 1) / SDIOWIFI_FUNC_BLOCKSIZE *
		  SDIOWIFI_FUNC_BLOCKSIZE;

	ret = aicwf_sdio_send_pkt(sdiodev, pkt->data, len);
	if (ret)
		dev_err(sdiodev->dev, "aicwf_sdio_send_pkt fail%d\n", ret);
	return ret;
}

static int aicwf_sdio_intr_get_len_bytemode(struct aic_sdio_dev *sdiodev,
					    u8 *byte_len)
{
	int ret = 0;

	if (!byte_len)
		return -EBADE;

	if (sdiodev->bus_if->state == BUS_DOWN_ST) {
		*byte_len = 0;
	} else {
		ret = aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.bytemode_len_reg,
				       byte_len);
		sdiodev->rx_priv->data_len = (*byte_len) * 4;
	}

	return ret;
}

static void aicwf_sdio_bus_stop(struct device *dev)
{
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;
	int ret = 0;

	aicwf_sdio_pwrctl_timer(sdiodev, 0);

	bus_if->state = BUS_DOWN_ST;
	if (sdiodev->tx_priv) {
		ret = down_interruptible(&sdiodev->tx_priv->txctl_sema);
		if (ret)
			dev_err(dev, "down txctl_sema fail\n");
	}

	aicwf_sdio_pwr_stctl(sdiodev, SDIO_SLEEP_ST);

	if (sdiodev->tx_priv) {
		if (!ret)
			up(&sdiodev->tx_priv->txctl_sema);
		aicwf_frame_queue_flush(&sdiodev->tx_priv->txq);
	}
}

struct sk_buff *aicwf_sdio_readframes(struct aic_sdio_dev *sdiodev)
{
	int ret = 0;
	u32 size = 0;
	struct sk_buff *skb = NULL;
	struct aicwf_bus *bus_if = dev_get_drvdata(sdiodev->dev);

	if (bus_if->state == BUS_DOWN_ST) {
		dev_dbg(sdiodev->dev, "bus down\n");
		return NULL;
	}

	size = sdiodev->rx_priv->data_len;
	skb = __dev_alloc_skb(size, GFP_KERNEL);
	if (!skb)
		return NULL;

	ret = aicwf_sdio_recv_pkt(sdiodev, skb, size);
	if (ret) {
		dev_kfree_skb(skb);
		skb = NULL;
	}

	return skb;
}

static int aicwf_sdio_tx_msg(struct aic_sdio_dev *sdiodev)
{
	int err = 0;
	u16 len;
	u8 *payload = sdiodev->tx_priv->cmd_buf;
	u16 payload_len = sdiodev->tx_priv->cmd_len;
	u8 adjust_str[4] = {0, 0, 0, 0};
	int adjust_len = 0;
	int buffer_cnt = 0;
	u8 retry = 0;

	len = payload_len;
	if ((len % TX_ALIGNMENT) != 0) {
		adjust_len = roundup(len, TX_ALIGNMENT);
		memcpy(payload + payload_len, adjust_str, (adjust_len - len));
		payload_len += (adjust_len - len);
	}
	len = payload_len;

	/* link tail is necessary */
	if ((len % SDIOWIFI_FUNC_BLOCKSIZE) != 0) {
		memset(payload + payload_len, 0, TAIL_LEN);
		payload_len += TAIL_LEN;
		len = (payload_len / SDIOWIFI_FUNC_BLOCKSIZE + 1) *
			  SDIOWIFI_FUNC_BLOCKSIZE;
	} else {
		len = payload_len;
	}

	if (sdiodev->chip_hw->use_flowctrl_msg) {
		buffer_cnt = aicwf_sdio_flow_ctrl_msg(sdiodev);
		while ((buffer_cnt <= 0 ||
			(buffer_cnt > 0 && len > (buffer_cnt * BUFFER_SIZE))) &&
			   retry < 10) {
			retry++;
			buffer_cnt = aicwf_sdio_flow_ctrl_msg(sdiodev);
			dev_dbg(sdiodev->dev, "buffer_cnt = %d\n", buffer_cnt);
		}
	}
	down(&sdiodev->tx_priv->cmd_txsema);

	if (sdiodev->chip_hw->use_flowctrl_msg) {
		if (buffer_cnt > 0 && len <= (buffer_cnt * BUFFER_SIZE)) {
			err = aicwf_sdio_send_pkt(sdiodev, payload, len);
			if (err)
				dev_err(sdiodev->dev, "aicwf_sdio_send_pkt fail%d\n", err);
		} else {
			dev_err(sdiodev->dev, "tx msg fc retry fail:%d, %d\n", buffer_cnt, len);
			err = buffer_cnt < 0 ? -EIO : -ETIMEDOUT;
			goto out;
		}
	} else {
		err = aicwf_sdio_send_pkt(sdiodev, payload, len);
		if (err)
			dev_err(sdiodev->dev, "aicwf_sdio_send_pkt fail%d\n", err);
	}

out:
	sdiodev->tx_priv->cmd_txstate = false;
	if (!err)
		sdiodev->tx_priv->cmd_tx_succ = true;
	else
		sdiodev->tx_priv->cmd_tx_succ = false;

	up(&sdiodev->tx_priv->cmd_txsema);

	return err;
}

static void aicwf_sdio_tx_process(struct aic_sdio_dev *sdiodev)
{
	if (sdiodev->bus_if->state == BUS_DOWN_ST) {
		dev_err(sdiodev->dev, "bus is down\n");
		return;
	}

	aicwf_sdio_pwr_stctl(sdiodev, SDIO_ACTIVE_ST);

	/* config */
	if (sdiodev->tx_priv->cmd_txstate) {
		if (down_interruptible(&sdiodev->tx_priv->txctl_sema)) {
			dev_err(sdiodev->dev, "txctl down bus->txctl_sema fail\n");
			return;
		}
		if (sdiodev->state != SDIO_ACTIVE_ST) {
			dev_err(sdiodev->dev, "state err\n");
			up(&sdiodev->tx_priv->txctl_sema);
			dev_err(sdiodev->dev, "txctl up bus->txctl_sema fail\n");
			return;
		}

		if (aicwf_sdio_tx_msg(sdiodev))
			dev_err(sdiodev->dev, "failed to send command\n");
		up(&sdiodev->tx_priv->txctl_sema);
		/* Only wake up if someone is actually waiting */
		if (waitqueue_active(&sdiodev->tx_priv->cmd_txdone_wait))
			wake_up(&sdiodev->tx_priv->cmd_txdone_wait);
	}

	/* data */
	if (down_interruptible(&sdiodev->tx_priv->txctl_sema)) {
		dev_err(sdiodev->dev, "txdata down bus->txctl_sema\n");
		return;
	}

	if (sdiodev->state != SDIO_ACTIVE_ST) {
		dev_err(sdiodev->dev, "sdio state err\n");
		up(&sdiodev->tx_priv->txctl_sema);
		return;
	}

	if (!aicwf_is_framequeue_empty(&sdiodev->tx_priv->txq))
		sdiodev->tx_priv->fw_avail_bufcnt = aicwf_sdio_flow_ctrl(sdiodev);
	while (!aicwf_is_framequeue_empty(&sdiodev->tx_priv->txq)) {
		if (sdiodev->bus_if->state == BUS_DOWN_ST)
			break;
		if (sdiodev->tx_priv->fw_avail_bufcnt <= DATA_FLOW_CTRL_THRESH) {
			if (sdiodev->tx_priv->cmd_txstate)
				break;
			sdiodev->tx_priv->fw_avail_bufcnt = aicwf_sdio_flow_ctrl(sdiodev);
		} else {
			if (sdiodev->tx_priv->cmd_txstate) {
				aicwf_sdio_send(sdiodev->tx_priv, 1);
				break;
			}
			aicwf_sdio_send(sdiodev->tx_priv, 0);
		}
	}

	up(&sdiodev->tx_priv->txctl_sema);
}

static int aicwf_sdio_bus_txdata(struct device *dev, struct sk_buff *pkt)
{
	uint prio;
	int ret = -EBADE;
	struct aicwf_txhdr *txhdr = NULL;
	int headroom = 0;
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;

	if (bus_if->state == BUS_DOWN_ST) {
		dev_err(dev, "bus_if stopped\n");
		txhdr = (struct aicwf_txhdr *)pkt->data;
		headroom = txhdr->sw_hdr->headroom;
		kmem_cache_free(txhdr->sw_hdr->aicwf_vif->aicwf_hw->sw_txhdr_cache,
				txhdr->sw_hdr);
		skb_pull(pkt, headroom);
		consume_skb(pkt);
		return -1;
	}

	prio = (pkt->priority & 0x7);
	spin_lock_bh(&sdiodev->tx_priv->txqlock);
	if (!aicwf_frame_enq(sdiodev->dev, &sdiodev->tx_priv->txq, pkt, prio)) {
		txhdr = (struct aicwf_txhdr *)pkt->data;
		headroom = txhdr->sw_hdr->headroom;
		kmem_cache_free(txhdr->sw_hdr->aicwf_vif->aicwf_hw->sw_txhdr_cache,
				txhdr->sw_hdr);
		skb_pull(pkt, headroom);
		consume_skb(pkt);
		spin_unlock_bh(&sdiodev->tx_priv->txqlock);
		return -ENOSR;
	}
	ret = 0;

	atomic_inc(&sdiodev->tx_priv->tx_pktcnt);
	spin_unlock_bh(&sdiodev->tx_priv->txqlock);
	complete(&bus_if->bustx_trgg);

	return ret;
}

static int aicwf_sdio_bus_txmsg(struct device *dev, u8 *msg, uint msglen)
{
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;

	down(&sdiodev->tx_priv->cmd_txsema);
	sdiodev->tx_priv->cmd_txstate = true;
	sdiodev->tx_priv->cmd_tx_succ = false;
	sdiodev->tx_priv->cmd_buf = msg;
	sdiodev->tx_priv->cmd_len = msglen;
	up(&sdiodev->tx_priv->cmd_txsema);

	if (bus_if->state != BUS_UP_ST) {
		dev_err(dev, "bus has stop\n");
		return -1;
	}

	complete(&bus_if->bustx_trgg);
	return 0;
}

int aicwf_sdio_send(struct aicwf_tx_priv *tx_priv, u8 txnow)
{
	struct sk_buff *pkt;
	struct aic_sdio_dev *sdiodev = tx_priv->sdiodev;
	u32 aggr_len = 0;

	aggr_len = (tx_priv->tail - tx_priv->head);
	if (((atomic_read(&tx_priv->aggr_count) == 0) && aggr_len != 0) ||
	    ((atomic_read(&tx_priv->aggr_count) != 0) && aggr_len == 0)) {
		if (aggr_len > 0)
			aicwf_sdio_aggrbuf_reset(tx_priv);
		return 0;
	}

	if (atomic_read(&tx_priv->aggr_count) ==
	    (tx_priv->fw_avail_bufcnt - DATA_FLOW_CTRL_THRESH)) {
		if (atomic_read(&tx_priv->aggr_count) > 0) {
			tx_priv->fw_avail_bufcnt -= atomic_read(&tx_priv->aggr_count);
			aicwf_sdio_aggr_send(tx_priv); /* send and check the next pkt; */
		}
		return 0;
	}
	spin_lock_bh(&sdiodev->tx_priv->txqlock);
	pkt = aicwf_frame_dequeue(&sdiodev->tx_priv->txq);
	if (!pkt) {
		dev_err(sdiodev->dev, "txq no pkt\n");
		spin_unlock_bh(&sdiodev->tx_priv->txqlock);
		return 0;
	}
	spin_unlock_bh(&sdiodev->tx_priv->txqlock);

	if (!tx_priv || !tx_priv->tail || !pkt)
		dev_err(sdiodev->dev, "null error\n");
	if (aicwf_sdio_aggr(tx_priv, pkt)) {
		aicwf_sdio_aggrbuf_reset(tx_priv);
		dev_err(sdiodev->dev, "add aggr pkts failed\n");
		atomic_dec(&sdiodev->tx_priv->tx_pktcnt);
		return 0;
	}

	/* when aggr finish or there is cmd to send, just send this aggr pkt to fw */
	if ((int)atomic_read(&sdiodev->tx_priv->tx_pktcnt) == 1 ||
	    txnow || (atomic_read(&tx_priv->aggr_count) ==
	    (tx_priv->fw_avail_bufcnt - DATA_FLOW_CTRL_THRESH))) {
		tx_priv->fw_avail_bufcnt -= atomic_read(&tx_priv->aggr_count);
		aicwf_sdio_aggr_send(tx_priv);
		atomic_dec(&sdiodev->tx_priv->tx_pktcnt);
		return 0;
	}
	atomic_dec(&sdiodev->tx_priv->tx_pktcnt);
	return 0;
}

int aicwf_sdio_aggr(struct aicwf_tx_priv *tx_priv, struct sk_buff *pkt)
{
	struct aicwf_txhdr *txhdr = (struct aicwf_txhdr *)pkt->data;
	u8 *start_ptr = tx_priv->tail;
	u8 sdio_header[4];
	u8 adjust_str[4] = {0, 0, 0, 0};
	u32 curr_len = 0;
	int allign_len = 0;
	int headroom;

	sdio_header[0] =
		((pkt->len - txhdr->sw_hdr->headroom + sizeof(struct txdesc_api)) &
		 0xff);
	sdio_header[1] =
		(((pkt->len - txhdr->sw_hdr->headroom + sizeof(struct txdesc_api)) >>
		  8) &
		 0x0f);
	sdio_header[2] = 0x01; /* data */
	if (!tx_priv->sdiodev->chip_hw->use_hdr_checksum)
		sdio_header[3] = 0; /* reserved */
	else if (tx_priv->sdiodev->chip_hw->use_hdr_checksum)
		sdio_header[3] = crc8_ponl_107(&sdio_header[0], 3); /* crc8 */

	memcpy(tx_priv->tail, (u8 *)&sdio_header, sizeof(sdio_header));
	tx_priv->tail += sizeof(sdio_header);
	/* payload */
	memcpy(tx_priv->tail, (u8 *)(long)&txhdr->sw_hdr->desc,
	       sizeof(struct txdesc_api));
	tx_priv->tail += sizeof(struct txdesc_api); /* hostdesc */
	memcpy(tx_priv->tail, (u8 *)((u8 *)txhdr + txhdr->sw_hdr->headroom),
	       pkt->len - txhdr->sw_hdr->headroom);
	tx_priv->tail += (pkt->len - txhdr->sw_hdr->headroom);

	/* word alignment */
	curr_len = tx_priv->tail - tx_priv->head;
	if (curr_len & (TX_ALIGNMENT - 1)) {
		allign_len = roundup(curr_len, TX_ALIGNMENT) - curr_len;
		memcpy(tx_priv->tail, adjust_str, allign_len);
		tx_priv->tail += allign_len;
	}

	if (tx_priv->sdiodev->chip_hw->need_fix_hdr_len) {
		start_ptr[0] = ((tx_priv->tail - start_ptr - 4) & 0xff);
		start_ptr[1] = (((tx_priv->tail - start_ptr - 4) >> 8) & 0x0f);
	}
	tx_priv->aggr_buf->dev = pkt->dev;

	if (!txhdr->sw_hdr->need_cfm) {
		headroom = txhdr->sw_hdr->headroom;
		kmem_cache_free(txhdr->sw_hdr->aicwf_vif->aicwf_hw->sw_txhdr_cache,
				txhdr->sw_hdr);
		skb_pull(pkt, headroom);
		consume_skb(pkt);
	}

	atomic_inc(&tx_priv->aggr_count);
	return 0;
}

void aicwf_sdio_aggr_send(struct aicwf_tx_priv *tx_priv)
{
	struct sk_buff *tx_buf = tx_priv->aggr_buf;
	int ret = 0;
	int curr_len = 0;

	/* link tail is necessary */
	curr_len = tx_priv->tail - tx_priv->head;
	if ((curr_len % TXPKT_BLOCKSIZE) != 0) {
		memset(tx_priv->tail, 0, TAIL_LEN);
		tx_priv->tail += TAIL_LEN;
	}

	tx_buf->len = tx_priv->tail - tx_priv->head;
	ret = aicwf_sdio_txpkt(tx_priv->sdiodev, tx_buf);
	if (ret < 0)
		dev_err(tx_priv->sdiodev->dev, "fail to send aggr pkt\n");

	aicwf_sdio_aggrbuf_reset(tx_priv);
}

void aicwf_sdio_aggrbuf_reset(struct aicwf_tx_priv *tx_priv)
{
	struct sk_buff *aggr_buf = tx_priv->aggr_buf;

	tx_priv->tail = tx_priv->head;
	aggr_buf->len = 0;
	atomic_set(&tx_priv->aggr_count, 0);
}

static int aicwf_sdio_bus_start(struct device *dev)
{
	struct aicwf_bus *bus_if = dev_get_drvdata(dev);
	struct aic_sdio_dev *sdiodev = bus_if->sdiodev;
	int ret = 0;

	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}

	sdio_claim_host(sdiodev->func);
	ret = sdio_claim_irq(sdiodev->func, aicwf_sdio_hal_irqhandler);
	if (ret) {
		sdio_release_host(sdiodev->func);
		dev_err(dev, "claim irq fail %d\n", ret);
		return ret;
	}
	sdiodev->irq_claimed = true;
	if (sdiodev->chip_hw->need_func0_intr) {
		sdio_f0_writeb(sdiodev->func, 0x07, 0x04, &ret);
		if (ret)
			dev_err(dev, "set func0 int en fail %d\n", ret);
	}
	sdio_release_host(sdiodev->func);

	/* enable sdio interrupt */
	ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.intr_config_reg, 0x07);
	if (ret != 0) {
		dev_err(dev, "intr register failed:%d\n", ret);
		return ret;
	}

	bus_if->state = BUS_UP_ST;

	return ret;
}

int sdio_bustx_thread(void *data)
{
	struct aicwf_bus *bus = (struct aicwf_bus *)data;
	struct aic_sdio_dev *sdiodev = bus->sdiodev;

	pr_debug("the policy of current thread is:%d\n",
		 current->policy);
	pr_debug("the rt_priority of current thread is:%d\n",
		 current->rt_priority);
	pr_debug("the current pid is:%d\n", current->pid);

	while (1) {
		if (kthread_should_stop()) {
			dev_err(sdiodev->dev, "sdio bustx thread stop\n");
			break;
		}

		if (!wait_for_completion_interruptible(&bus->bustx_trgg)) {
			if (sdiodev->bus_if->state == BUS_DOWN_ST)
				continue;

			if (!aicwf_sdio_activity_get(sdiodev->aicwf_hw,
						     sdiodev->aicwf_hw->ws_tx))
				continue;
			if ((int)(atomic_read(&sdiodev->tx_priv->tx_pktcnt) > 0) ||
			    sdiodev->tx_priv->cmd_txstate)
				aicwf_sdio_tx_process(sdiodev);
			aicwf_sdio_activity_put(sdiodev->aicwf_hw,
						sdiodev->aicwf_hw->ws_tx);
		}
	}

	return 0;
}

int sdio_busrx_thread(void *data)
{
	struct aicwf_rx_priv *rx_priv = (struct aicwf_rx_priv *)data;
	struct aicwf_bus *bus_if = rx_priv->sdiodev->bus_if;

	pr_debug("the policy of current thread is:%d\n",
		 current->policy);
	pr_debug("the rt_priority of current thread is:%d\n",
		 current->rt_priority);
	pr_debug("the current pid is:%d\n", current->pid);

	while (1) {
		if (kthread_should_stop()) {
			dev_err(bus_if->dev, "sdio busrx thread stop\n");
			break;
		}
		if (!wait_for_completion_interruptible(&bus_if->busrx_trgg)) {
			if (bus_if->state == BUS_DOWN_ST)
				continue;
			if (!aicwf_sdio_activity_get(rx_priv->sdiodev->aicwf_hw,
						     rx_priv->sdiodev->aicwf_hw->ws_rx))
				continue;
			aicwf_process_rxframes(rx_priv);
			aicwf_sdio_activity_put(rx_priv->sdiodev->aicwf_hw,
						rx_priv->sdiodev->aicwf_hw->ws_rx);
		}
	}
	return 0;
}

static int aicwf_sdio_pwrctl_thread(void *data)
{
	struct aic_sdio_dev *sdiodev = (struct aic_sdio_dev *)data;

	while (1) {
		if (kthread_should_stop()) {
			pr_debug("sdio pwrctl thread stop\n");
			break;
		}
		if (!wait_for_completion_interruptible(&sdiodev->pwrctrl_trgg)) {
			if (sdiodev->bus_if->state == BUS_DOWN_ST)
				continue;

			if (!aicwf_sdio_activity_get(sdiodev->aicwf_hw,
						     sdiodev->aicwf_hw->ws_pwrctrl))
				continue;

			if ((int)(atomic_read(&sdiodev->tx_priv->tx_pktcnt) <= 0) &&
			    !sdiodev->tx_priv->cmd_txstate &&
				atomic_read(&sdiodev->rx_priv->rx_cnt) == 0)
				aicwf_sdio_pwr_stctl(sdiodev, SDIO_SLEEP_ST);
			else
				aicwf_sdio_pwrctl_timer(sdiodev, sdiodev->active_duration);

			aicwf_sdio_activity_put(sdiodev->aicwf_hw,
						sdiodev->aicwf_hw->ws_pwrctrl);
		}
	}

	return 0;
}

static void aicwf_sdio_bus_pwrctl(struct timer_list *t)
{
	struct aic_sdio_dev *sdiodev = timer_container_of(sdiodev, t, timer);

	if (sdiodev->bus_if->state == BUS_DOWN_ST) {
		dev_err(sdiodev->dev, "bus down\n");
		return;
	}

	if (sdiodev->pwrctl_tsk)
		complete(&sdiodev->pwrctrl_trgg);
}

static void aicwf_sdio_enq_rxpkt(struct aic_sdio_dev *sdiodev,
				 struct sk_buff *pkt)
{
	struct aicwf_rx_priv *rx_priv = sdiodev->rx_priv;
	unsigned long flags = 0;

	spin_lock_irqsave(&rx_priv->rxqlock, flags);
	if (!aicwf_rxframe_enqueue(sdiodev->dev, &rx_priv->rxq, pkt)) {
		spin_unlock_irqrestore(&rx_priv->rxqlock, flags);
		aicwf_dev_skb_free(pkt);
		return;
	}
	spin_unlock_irqrestore(&rx_priv->rxqlock, flags);

	atomic_inc(&rx_priv->rx_cnt);
}

#define SDIO_OTHER_INTERRUPT BIT(7)

void aicwf_sdio_hal_irqhandler(struct sdio_func *func)
{
	struct aicwf_bus *bus_if = NULL;
	struct aic_sdio_dev *sdiodev = NULL;
	u8 intstatus = 0;
	u8 byte_len = 0;
	struct sk_buff *pkt = NULL;
	int ret;
	unsigned int retries;

	if (!func) {
		pr_err("func is null\n");
		return;
	}

	bus_if = dev_get_drvdata(&func->dev);
	if (!bus_if || READ_ONCE(bus_if->state) != BUS_UP_ST)
		return;
	sdiodev = bus_if->sdiodev;
	if (!sdiodev || !sdiodev->aicwf_hw)
		return;
	if (!aicwf_sdio_activity_get(sdiodev->aicwf_hw,
				     sdiodev->aicwf_hw->ws_irqrx))
		return;

	if (sdiodev->chip_hw->use_func2) {
		for (retries = 0; retries < 16; retries++) {
			ret = aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.block_cnt_reg,
					       &intstatus);
			if (!ret && !(intstatus & SDIO_OTHER_INTERRUPT))
				break;
		}
		if (ret || (intstatus & SDIO_OTHER_INTERRUPT)) {
			dev_err_ratelimited(&func->dev, "IRQ status unavailable: %d/%#x\n",
					    ret, intstatus);
			goto out_activity;
		}
		sdiodev->rx_priv->data_len = intstatus * SDIOWIFI_FUNC_BLOCKSIZE;

		if (intstatus > 0) {
			if (intstatus < 64) {
				pkt = aicwf_sdio_readframes(sdiodev);
			} else {
				/* byte_len must<= 128 */
				aicwf_sdio_intr_get_len_bytemode(sdiodev, &byte_len);
				dev_dbg(&func->dev, "byte mode len=%d\n", byte_len);
				pkt = aicwf_sdio_readframes(sdiodev);
			}
		}

		if (pkt)
			aicwf_sdio_enq_rxpkt(sdiodev, pkt);

		if (atomic_read(&sdiodev->rx_priv->rx_cnt) == 1)
			complete(&bus_if->busrx_trgg);

	} else {
		for (retries = 0; retries < 16; retries++) {
			ret = aicwf_sdio_readb(sdiodev,
					       sdiodev->sdio_reg.misc_int_status_reg,
					       &intstatus);
			if (!ret)
				break;
		}
		if (ret) {
			dev_err_ratelimited(&func->dev, "IRQ status read failed: %d\n", ret);
			goto out_activity;
		}
		if (intstatus & SDIO_OTHER_INTERRUPT) {
			u8 int_pending;

			ret = aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.sleep_reg,
					       &int_pending);
			if (ret < 0)
				goto out_activity;
			int_pending &= ~0x01; /* dev to host soft irq */
			ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.sleep_reg,
						int_pending);
			if (ret < 0)
				dev_err(&func->dev, "reg:%d write failed\n",
					sdiodev->sdio_reg.sleep_reg);
		}

		if (intstatus > 0) {
			u8 intmaskf2 = intstatus | BIT(3);

			if (intmaskf2 > 120U) {      /* func2 */
				if (intmaskf2 == 127U) { /* byte mode */
					/* byte_len must<= 128 */
					aicwf_sdio_intr_get_len_bytemode(sdiodev,
									 &byte_len);
					dev_dbg(&func->dev, "byte mode len=%d\n", byte_len);
					pkt = aicwf_sdio_readframes(sdiodev);
				} else { /* block mode */
					sdiodev->rx_priv->data_len =
						(intstatus & 0x7U) * SDIOWIFI_FUNC_BLOCKSIZE;
					pkt = aicwf_sdio_readframes(sdiodev);
				}
			} else {                     /* func1 */
				if (intstatus == 120U) { /* byte mode */
					/* byte_len must<= 128 */
					aicwf_sdio_intr_get_len_bytemode(sdiodev, &byte_len);
					dev_dbg(&func->dev, "byte mode len=%d\n", byte_len);
					pkt = aicwf_sdio_readframes(sdiodev);
				} else { /* block mode */
					sdiodev->rx_priv->data_len =
						(intstatus & 0x7FU) * SDIOWIFI_FUNC_BLOCKSIZE;
					pkt = aicwf_sdio_readframes(sdiodev);
				}
			}
		}

		if (pkt)
			aicwf_sdio_enq_rxpkt(sdiodev, pkt);

		if (atomic_read(&sdiodev->rx_priv->rx_cnt) == 1)
			complete(&bus_if->busrx_trgg);
	}

out_activity:
	aicwf_sdio_activity_put(sdiodev->aicwf_hw,
				sdiodev->aicwf_hw->ws_irqrx);
}

void aicwf_sdio_pwrctl_timer(struct aic_sdio_dev *sdiodev, uint duration)
{
	uint timeout;

	if (sdiodev->bus_if->state == BUS_DOWN_ST && duration)
		return;

	spin_lock_bh(&sdiodev->pwrctl_lock);
	if (!duration) {
		if (timer_pending(&sdiodev->timer))
			timer_delete_sync(&sdiodev->timer);
	} else {
		sdiodev->active_duration = duration;
		timeout = msecs_to_jiffies(sdiodev->active_duration);
		mod_timer(&sdiodev->timer, jiffies + timeout);
	}
	spin_unlock_bh(&sdiodev->pwrctl_lock);
}

static const struct aicwf_bus_ops aicwf_sdio_bus_ops = {
	.start = aicwf_sdio_bus_start,
	.stop = aicwf_sdio_bus_stop,
	.txdata = aicwf_sdio_bus_txdata,
	.txmsg = aicwf_sdio_bus_txmsg,
};

/* Called with hardware state alive, after interfaces have been closed. */
void aicwf_sdio_quiesce(struct aic_sdio_dev *sdiodev)
{
	struct aicwf_bus *bus_if = sdiodev->bus_if;
	int ret;

	if (sdiodev->quiesced)
		return;
	WRITE_ONCE(sdiodev->quiesced, true);

	if (sdiodev->aicwf_hw && bus_if->state == BUS_UP_ST)
		aicwf_sdio_pwr_stctl(sdiodev, SDIO_SLEEP_ST);
	aicwf_cmd_mgr_stop(&sdiodev->cmd_mgr);
	WRITE_ONCE(bus_if->state, BUS_DOWN_ST);

	if (sdiodev->irq_claimed) {
		sdio_claim_host(sdiodev->func);
		ret = aicwf_sdio_writeb(sdiodev,
					sdiodev->sdio_reg.intr_config_reg, 0);
		if (ret)
			dev_err(sdiodev->dev, "failed to disable SDIO interrupt: %d\n",
				ret);
		sdio_release_irq(sdiodev->func);
		sdio_release_host(sdiodev->func);
		sdiodev->irq_claimed = false;
	}

	timer_shutdown_sync(&sdiodev->timer);
	if (sdiodev->pwrctl_tsk) {
		complete_all(&sdiodev->pwrctrl_trgg);
		kthread_stop(sdiodev->pwrctl_tsk);
		sdiodev->pwrctl_tsk = NULL;
	}

	/* No MMC host claim may be held while waiting for the bus threads. */
	if (bus_if->bustx_thread) {
		sched_set_normal(bus_if->bustx_thread, 0);
		complete_all(&bus_if->bustx_trgg);
		kthread_stop(bus_if->bustx_thread);
		bus_if->bustx_thread = NULL;
	}
	if (sdiodev->rx_priv) {
		aicwf_rx_deinit(sdiodev->rx_priv);
		sdiodev->rx_priv = NULL;
	}
	aicwf_bus_stop(bus_if);
}

void aicwf_sdio_release(struct aic_sdio_dev *sdiodev)
{
	if (sdiodev->aicwf_hw && sdiodev->aicwf_hw->plat->enabled)
		aicwf_platform_deinit(sdiodev->aicwf_hw);

	aicwf_sdio_quiesce(sdiodev);
	aicwf_cmd_mgr_deinit(&sdiodev->cmd_mgr);
	aicwf_bus_deinit(sdiodev->dev);
	aicwf_tx_deinit(sdiodev->tx_priv);
	sdiodev->tx_priv = NULL;
}

void aicwf_sdio_reg_init(struct aic_sdio_dev *sdiodev)
{
	if (sdiodev->chip_hw->use_func2) {
		sdiodev->sdio_reg.bytemode_len_reg = SDIOWIFI_BYTEMODE_LEN_REG;
		sdiodev->sdio_reg.intr_config_reg = SDIOWIFI_INTR_CONFIG_REG;
		sdiodev->sdio_reg.sleep_reg = SDIOWIFI_SLEEP_REG;
		sdiodev->sdio_reg.wakeup_reg = SDIOWIFI_WAKEUP_REG;
		sdiodev->sdio_reg.flow_ctrl_reg = SDIOWIFI_FLOW_CTRL_REG;
		sdiodev->sdio_reg.register_block = SDIOWIFI_REGISTER_BLOCK;
		sdiodev->sdio_reg.bytemode_enable_reg = SDIOWIFI_BYTEMODE_ENABLE_REG;
		sdiodev->sdio_reg.block_cnt_reg = SDIOWIFI_BLOCK_CNT_REG;
		sdiodev->sdio_reg.rd_fifo_addr = SDIOWIFI_RD_FIFO_ADDR;
		sdiodev->sdio_reg.wr_fifo_addr = SDIOWIFI_WR_FIFO_ADDR;
	} else {
		sdiodev->sdio_reg.bytemode_len_reg = SDIOWIFI_BYTEMODE_LEN_REG_V3;
		sdiodev->sdio_reg.intr_config_reg = SDIOWIFI_INTR_ENABLE_REG_V3;
		sdiodev->sdio_reg.sleep_reg = SDIOWIFI_INTR_PENDING_REG_V3;
		sdiodev->sdio_reg.wakeup_reg = SDIOWIFI_INTR_TO_DEVICE_REG_V3;
		sdiodev->sdio_reg.flow_ctrl_reg = SDIOWIFI_FLOW_CTRL_Q1_REG_V3;
		sdiodev->sdio_reg.bytemode_enable_reg = SDIOWIFI_BYTEMODE_ENABLE_REG_V3;
		sdiodev->sdio_reg.misc_int_status_reg = SDIOWIFI_MISC_INT_STATUS_REG_V3;
		sdiodev->sdio_reg.rd_fifo_addr = SDIOWIFI_RD_FIFO_ADDR_V3;
		sdiodev->sdio_reg.wr_fifo_addr = SDIOWIFI_WR_FIFO_ADDR_V3;
	}
}

int aicwf_sdio_func_init(struct aic_sdio_dev *sdiodev)
{
	struct mmc_host *host;
	u8 block_bit0 = 0x1;
	u8 byte_mode_disable = 0x1; /* 1: no byte mode */
	int ret = 0;

	aicwf_sdio_reg_init(sdiodev);
	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}

	host = sdiodev->func->card->host;

	sdio_claim_host(sdiodev->func);
	ret = sdio_set_block_size(sdiodev->func, SDIOWIFI_FUNC_BLOCKSIZE);
	if (ret < 0) {
		dev_err(sdiodev->dev, "set blocksize fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	ret = sdio_enable_func(sdiodev->func);
	if (ret < 0) {
		sdio_release_host(sdiodev->func);
		dev_err(sdiodev->dev, "enable func fail %d\n", ret);
		return ret;
	}

	if (sdiodev->chip_hw->sdio_clock > 0) {
		host->ios.clock = sdiodev->chip_hw->sdio_clock;
		host->ops->set_ios(host, &host->ios);
		dev_dbg(sdiodev->dev, "set SDIO Clock %d MHz\n", host->ios.clock / 1000000);
	}

	sdio_release_host(sdiodev->func);

	if (sdiodev->chip_hw->use_func2) {
		sdio_claim_host(sdiodev->func2);
		/* set sdio blocksize */
		ret = sdio_set_block_size(sdiodev->func2, SDIOWIFI_FUNC_BLOCKSIZE);
		if (ret < 0) {
			dev_err(sdiodev->dev, "set func2 blocksize fail %d\n", ret);
			sdio_release_host(sdiodev->func2);
			return ret;
		}

		/* set sdio enable func */
		ret = sdio_enable_func(sdiodev->func2);
		if (ret < 0) {
			sdio_release_host(sdiodev->func2);
			dev_err(sdiodev->dev, "enable func2 fail %d\n", ret);
			return ret;
		}

		sdio_release_host(sdiodev->func2);

		ret = aicwf_sdio_func2_writeb(sdiodev,
					      sdiodev->sdio_reg.register_block, block_bit0);
		if (ret < 0) {
			dev_err(sdiodev->dev, "reg:%d write failed\n",
				sdiodev->sdio_reg.register_block);
			return ret;
		}

		/* 1: no byte mode */
		ret = aicwf_sdio_func2_writeb(sdiodev, sdiodev->sdio_reg.bytemode_enable_reg,
					      byte_mode_disable);
		if (ret < 0) {
			dev_err(sdiodev->dev, "reg:%d write failed\n",
				sdiodev->sdio_reg.bytemode_enable_reg);
			return ret;
		}
	}

	ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.register_block, block_bit0);
	if (ret < 0) {
		dev_err(sdiodev->dev, "reg:%d write failed\n", sdiodev->sdio_reg.register_block);
		return ret;
	}

	/* 1: no byte mode */
	ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.bytemode_enable_reg, byte_mode_disable);
	if (ret < 0) {
		dev_err(sdiodev->dev, "reg:%d write failed\n",
			sdiodev->sdio_reg.bytemode_enable_reg);
		return ret;
	}

	mdelay(10);
	return ret;
}

int aicwf_sdiov3_func_init(struct aic_sdio_dev *sdiodev)
{
	struct mmc_host *host;
	u8 byte_mode_disable = 0x1; /* 1: no byte mode */
	int ret = 0;
	u8 val1 = 0;
	int val;

	aicwf_sdio_reg_init(sdiodev);

	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return 0;
	}

	host = sdiodev->func->card->host;

	sdio_claim_host(sdiodev->func);
	sdiodev->func->card->quirks |= MMC_QUIRK_LENIENT_FN0;

	ret = sdio_set_block_size(sdiodev->func, SDIOWIFI_FUNC_BLOCKSIZE);
	if (ret < 0) {
		dev_err(sdiodev->dev, "set blocksize fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	ret = sdio_enable_func(sdiodev->func);
	if (ret < 0) {
		sdio_release_host(sdiodev->func);
		dev_err(sdiodev->dev, "enable func fail %d\n", ret);
		return ret;
	}

	sdio_f0_writeb(sdiodev->func, 0x7F, 0xF2, &ret);
	if (ret) {
		dev_err(sdiodev->dev, "set fn0 0xF2 fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	if (host->ios.timing == MMC_TIMING_UHS_DDR50)
		val = 0x20;
	else
		val = 0x00;
	val |= SDIOCLK_FREE_RUNNING_BIT;
	sdio_f0_writeb(sdiodev->func, val, 0xF0, &ret);
	if (ret) {
		dev_err(sdiodev->dev, "set iopad ctrl fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	sdio_f0_writeb(sdiodev->func, 0x0, 0xF8, &ret);
	if (ret) {
		dev_err(sdiodev->dev, "set iopad delay2 fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	sdio_f0_writeb(sdiodev->func, 0x00, 0xF1, &ret);
	if (ret) {
		dev_err(sdiodev->dev, "set iopad delay1 fail %d\n", ret);
		sdio_release_host(sdiodev->func);
		return ret;
	}
	usleep_range(1000, 1500);

	/*
	 * The card's output delay has changed since the initial CMD19.
	 * Let the MMC core retune before the next transfer, while the
	 * device is still quiescent.
	 */
	if (host->ios.timing == MMC_TIMING_UHS_SDR104 ||
	    host->ios.timing == MMC_TIMING_UHS_SDR50)
		mmc_retune_needed(host);
	sdio_release_host(sdiodev->func);

	/* 1: no byte mode */
	ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.bytemode_enable_reg,
				byte_mode_disable);
	if (ret < 0) {
		dev_err(sdiodev->dev, "reg:%d write failed\n",
			sdiodev->sdio_reg.bytemode_enable_reg);
		return ret;
	}

	ret = aicwf_sdio_writeb(sdiodev, sdiodev->sdio_reg.wakeup_reg, 0x11);
	if (ret < 0) {
		dev_err(sdiodev->dev, "reg:%d write failed\n",
			sdiodev->sdio_reg.wakeup_reg);
		return ret;
	}

	mdelay(5);
	ret = aicwf_sdio_readb(sdiodev, sdiodev->sdio_reg.sleep_reg, &val1);
	if (ret < 0) {
		dev_err(sdiodev->dev, "reg:%d read failed\n",
			sdiodev->sdio_reg.sleep_reg);
		return ret;
	}

	if (!(val1 & 0x10))
		dev_err(sdiodev->dev, "wakeup fail\n");
	else
		dev_dbg(sdiodev->dev, "sdio ready\n");

	return ret;
}

/**
 * aicwf_sdio_fw_started() - Hand the SDIO function over to the firmware
 * @sdiodev: SDIO device whose firmware has just been started
 *
 * Redo the SDIO function setup against the running firmware and switch the
 * power control from the bootrom handshake to the firmware one.  The next
 * transfer wakes the firmware up again.
 *
 * Return: 0 on success, or a negative error code.
 */
int aicwf_sdio_fw_started(struct aic_sdio_dev *sdiodev)
{
	int ret;

	down(&sdiodev->pwrctl_wakeup_sema);
	if (sdiodev->chip_hw->use_sdiov3_func)
		ret = aicwf_sdiov3_func_init(sdiodev);
	else
		ret = aicwf_sdio_func_init(sdiodev);
	sdiodev->fw_running = true;
	sdiodev->state = SDIO_SLEEP_ST;
	up(&sdiodev->pwrctl_wakeup_sema);

	return ret;
}

void aicwf_sdio_func_deinit(struct aic_sdio_dev *sdiodev)
{
	if (!sdiodev->func) {
		dev_warn(sdiodev->dev, "null sdio func\n");
		return;
	}

	sdio_claim_host(sdiodev->func);
	sdio_disable_func(sdiodev->func);
	sdio_release_host(sdiodev->func);

	if (sdiodev->chip_hw->use_func2) {
		sdio_claim_host(sdiodev->func2);
		sdio_disable_func(sdiodev->func2);
		sdio_release_host(sdiodev->func2);
	}
}

void *aicwf_sdio_bus_init(struct aic_sdio_dev *sdiodev)
{
	int ret;
	struct aicwf_bus *bus_if;
	struct aicwf_rx_priv *rx_priv;
	struct aicwf_tx_priv *tx_priv;

	spin_lock_init(&sdiodev->pwrctl_lock);
	sema_init(&sdiodev->pwrctl_wakeup_sema, 1);
	timer_setup(&sdiodev->timer, aicwf_sdio_bus_pwrctl, 0);
	init_completion(&sdiodev->pwrctrl_trgg);

	bus_if = sdiodev->bus_if;
	bus_if->dev = sdiodev->dev;
	bus_if->ops = &aicwf_sdio_bus_ops;
	bus_if->state = BUS_DOWN_ST;
	sdiodev->state = SDIO_SLEEP_ST;
	sdiodev->active_duration = SDIOWIFI_PWR_CTRL_INTERVAL;

	rx_priv = aicwf_rx_init(sdiodev);
	if (!rx_priv) {
		dev_err(sdiodev->dev, "rx init fail\n");
		goto fail;
	}
	sdiodev->rx_priv = rx_priv;

	tx_priv = aicwf_tx_init(sdiodev);
	if (!tx_priv) {
		dev_err(sdiodev->dev, "tx init fail\n");
		goto fail;
	}
	sdiodev->tx_priv = tx_priv;
	aicwf_frame_queue_init(&tx_priv->txq, 8, TXQLEN);
	spin_lock_init(&tx_priv->txqlock);
	sema_init(&tx_priv->txctl_sema, 1);
	sema_init(&tx_priv->cmd_txsema, 1);
	init_waitqueue_head(&tx_priv->cmd_txdone_wait);
	atomic_set(&tx_priv->tx_pktcnt, 0);

	sdiodev->pwrctl_tsk =
		kthread_run(aicwf_sdio_pwrctl_thread, sdiodev, "aicwf_pwrctl");
	if (IS_ERR(sdiodev->pwrctl_tsk)) {
		sdiodev->pwrctl_tsk = NULL;
		goto fail;
	}

	atomic_set(&sdiodev->suspending, 0);
	atomic_set(&sdiodev->activity_count, 0);
	init_waitqueue_head(&sdiodev->activity_waitq);
	ret = aicwf_bus_init(0, sdiodev->dev);
	if (ret < 0) {
		dev_err(sdiodev->dev, "bus init fail\n");
		goto fail;
	}

	return sdiodev;

fail:
	aicwf_sdio_release(sdiodev);
	return NULL;
}

u8 crc8_ponl_107(u8 *p_buffer, uint16_t cal_size)
{
	u8 i;
	u8 crc = 0;

	if (cal_size == 0)
		return crc;
	while (cal_size--) {
		for (i = 0x80; i > 0; i /= 2) {
			if (crc & 0x80) {
				crc *= 2;
				crc ^= 0x07; /* polynomial X8 + X2 + X + 1,(0x107) */
			} else {
				crc *= 2;
			}
			if ((*p_buffer) & i)
				crc ^= 0x07;
		}
		p_buffer++;
	}

	return crc;
}
