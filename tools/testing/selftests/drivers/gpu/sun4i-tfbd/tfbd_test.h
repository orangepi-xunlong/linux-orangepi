/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SUN4I_TFBD_TEST_H
#define SUN4I_TFBD_TEST_H

#include <linux/types.h>
#include <linux/ioctl.h>
struct test_frame {
	__u32 fd, handle, width, height, length, hold_ms;
	/* src is a DMA-BUF fd plus one. Zero selects linear control. */
	__u64 src, capture;
	__u64 start_ns, end_ns;
	__u32 x, y, crop_w, crop_h;
};
#define TRY_TFBD _IOWR('T', 197, struct test_frame)
#endif
