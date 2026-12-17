/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2024 AIC semiconductor.
 *
 * SDIO bus lifecycle and data/command transmission operations.
 */

#ifndef _AIC_BUS_H_
#define _AIC_BUS_H_

#include <linux/device.h>
#include <linux/skbuff.h>
#include <linux/types.h>

/* Bus operational state */
enum aicwf_bus_state { BUS_DOWN_ST, BUS_UP_ST };

struct aicwf_bus {
	struct aic_sdio_dev *sdiodev;
	struct device *dev;
	const struct aicwf_bus_ops *ops;
	enum aicwf_bus_state state;
	u8 *cmd_buf;
	struct completion bustx_trgg;
	struct completion busrx_trgg;
	struct task_struct *bustx_thread;
	struct task_struct *busrx_thread;
};

/* ================================================================
 *  Bus-level operation vectors
 *
 *  Every transport provides one instance of this struct.  The
 *  bus-private device pointer is carried inside struct aicwf_bus so
 *  that ops callbacks can retrieve it via bus->sdiodev.
 * ================================================================
 */

struct aicwf_bus_ops {
	/* ----- Lifecycle ----- */
	int  (*start)(struct device *dev);
	void (*stop)(struct device *dev);

	/* ----- Data / message transmission ----- */
	int (*txdata)(struct device *dev, struct sk_buff *skb);
	int (*txmsg)(struct device *dev, u8 *msg, uint len);
};

/* ================================================================
 *  Inline wrappers – upper layers call these instead of touching
 *  the transport internals.
 * ================================================================
 */

static inline int aicwf_bus_start(struct aicwf_bus *bus)
{
	return bus->ops->start(bus->dev);
}

static inline void aicwf_bus_stop(struct aicwf_bus *bus)
{
	bus->ops->stop(bus->dev);
}

static inline int aicwf_bus_txdata(struct aicwf_bus *bus, struct sk_buff *skb)
{
	return bus->ops->txdata(bus->dev, skb);
}

static inline int aicwf_bus_txmsg(struct aicwf_bus *bus, u8 *msg, uint len)
{
	return bus->ops->txmsg(bus->dev, msg, len);
}

/* ================================================================
 *  Bus-level init / deinit (shared across transports)
 * ================================================================
 */

int aicwf_bus_init(uint bus_hdrlen, struct device *dev);
void aicwf_bus_deinit(struct device *dev);

#endif /* _AIC_BUS_H_ */
