// SPDX-License-Identifier: GPL-2.0-only
/* Standalone one-shot test. Never bind over sun4i or publish a modifier. */
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include <drm/drm_prime.h>
#include <linux/dma-mapping.h>
#include <linux/file.h>
#include <linux/iopoll.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <drm/drm_auth.h>
#include <drm/drm_crtc.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>
#include <drm/drm_vblank.h>
#include "sun60i_de35_tfbd.h"
#include "sun60i_de35_rcq.h"
#include "tfbd_test.h"

#define DE_TOP 0x05008000
#define WB 0x11000
#define VI 0x101000
#define TFBD (0x100000 + SUN60I_TFBD_BASE)
#define W 3840
#define H 2160
#define OUT ((W - 1) | ((H - 1) << 16))
#define SURFACE (W * H * 4)

struct state {
	void __iomem *top, *wb, *vi;
	void *buf;
	dma_addr_t dma;
	struct drm_crtc *crtc;
};

static void append(struct state *s, int i, unsigned int reg, const void *data,
		   u32 n)
{
	struct sun60i_de35_rcq_head *head = s->buf;
	unsigned int off = 256 * (1 + i);
	dma_addr_t addr = s->dma + off;

	memcpy(s->buf + off, data, n);
	head[i].low_addr = cpu_to_le32(lower_32_bits(addr));
	head[i].dw0 = cpu_to_le32(n | upper_32_bits(addr) << 24);
	head[i].dirty = cpu_to_le32(1);
	head[i].reg_offset = cpu_to_le32(reg);
}

static int submit(struct state *s, int n)
{
	void __iomem *t = s->top;
	u32 v;

	if (readl_poll_timeout(t + 0x110, v, !(v & 1), 50, 50000))
		return -EBUSY;
	dma_wmb();
	writel(4, t + 0x104);
	writel(lower_32_bits(s->dma), t + 0x114);
	writel(upper_32_bits(s->dma), t + 0x118);
	writel(n * sizeof(struct sun60i_de35_rcq_head), t + 0x11c);
	writel(1, t + 0x110);
	return readl_poll_timeout(t + 0x104, v, v & 4, 50, 100000);
}

static int capture(struct state *s, struct test_frame *f)
{
	u32 wb[0xd0 / 4] = {};
	u32 crop = (f->crop_w - 1) | ((f->crop_h - 1) << 16);
	dma_addr_t dest = s->dma + PAGE_SIZE;
	u32 status;
	int ret;

	wb[0] = 0x10000001;
	wb[1] = OUT;
	wb[2] = f->x | (f->y << 16);
	wb[3] = crop;
	wb[4] = lower_32_bits(dest);
	wb[7] = upper_32_bits(dest);
	wb[0x30 / 4] = f->crop_w * 4;
	wb[0x44 / 4] = 5;
	wb[0x50 / 4] = 32;
	wb[0x80 / 4] = wb[0x84 / 4] = crop;
	wb[0x88 / 4] = wb[0x8c / 4] = 1 << 20;
	writel(0x10000000, s->wb);
	writel(0x71, s->wb + 0x4c);
	append(s, 0, WB, wb, sizeof(wb));
	ret = submit(s, 1);
	if (!ret)
		ret = readl_poll_timeout(s->wb + 0x4c, status, status & 0x70,
					 100, 100000);
	status = readl(s->wb + 0x4c);
	writel(0x20000010, s->wb);
	if (ret || (status & 0x70) != 0x10) {
		pr_err("tfbd: WB ret %d status %x\n", ret, status);
		return -EIO;
	}
	dma_rmb();
	return 0;
}

static int probe_frame(struct state *s, struct test_frame *f,
		       struct sun60i_tfbd_regs *regs, bool *safe)
{
	u32 save[3], v, attr, zero = 0, wb_mux;
	int ret = 0, i;
	void __iomem *t = s->top;

	/* Both the display and writeback gates must already be on. */
	if ((readl(t) & 0x10001) != 0x10001 ||
	    (readl(t + 4) & 0x10001) != 0x10001 || !(readl(t + 0x100) & 1) ||
	    readl(t + 0x108) != OUT || (readl(t + 0x110) & 1) ||
	    (readl(t + 0x20) & 0x10))
		return -ENODEV;
	if (readl(s->wb + 0x4c) & BIT(8) || readl(s->wb) & 1)
		return -EBUSY;
	attr = readl(s->vi);
	if (!(attr & 1) || readl(s->vi + 4) != OUT ||
	    readl(s->vi + 12) != W * 4)
		return -EINVAL;

	wb_mux = readl(t + 0x24);
	for (i = 0; i < 3; i++)
		save[i] = readl(t + 0x114 + 4 * i);
	writel(wb_mux & ~7, t + 0x24);
	if (f->src) {
		append(s, 0, VI, &zero, 4);
		append(s, 1, TFBD, regs, sizeof(*regs));
		ret = submit(s, 2);
	}
	if (!ret) {
		drm_crtc_wait_one_vblank(s->crtc);
		drm_crtc_wait_one_vblank(s->crtc);
		f->start_ns = ktime_get_ns();
		if (f->hold_ms)
			msleep(f->hold_ms);
		f->end_ns = ktime_get_ns();
		if (f->capture)
			ret = capture(s, f);
	}
	if (f->src) {
		if (readl_poll_timeout(t + 0x110, v, !(v & 1), 50, 50000))
			goto hang;
		append(s, 0, TFBD, &zero, 4);
		append(s, 1, VI, &attr, 4);
		if (submit(s, 2))
			goto hang;
		drm_crtc_wait_one_vblank(s->crtc);
	}
	if (readl_poll_timeout(t + 0x110, v, !(v & 1), 50, 50000) ||
	    readl_poll_timeout(s->wb + 0x4c, v, !(v & BIT(8)), 50, 50000))
		goto hang;
	for (i = 0; i < 3; i++)
		writel(save[i], t + 0x114 + 4 * i);
	writel(wb_mux, t + 0x24);
	return ret;
hang:
	*safe = false;
	pr_err("tfbd: DMA not idle, retaining buffers\n");
	return -ETIMEDOUT;
}

static long probe_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct test_frame f;
	struct device *display, *planes;
	struct drm_device *drm;
	struct drm_file *priv;
	struct drm_gem_object *obj = NULL;
	struct dma_buf *db = NULL;
	struct dma_buf_attachment *attach = NULL;
	struct sg_table *sgt = NULL;
	struct drm_crtc *crtc;
	struct sun60i_tfbd_regs regs;
	struct file *fp;
	struct state s = {};
	size_t len, header, offset;
	bool safe = true;
	int ret = -EINVAL;

	if (cmd != TRY_TFBD || !capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (copy_from_user(&f, (void __user *)arg, sizeof(f)))
		return -EFAULT;
	if (!f.width || !f.height || f.src > INT_MAX || !f.capture ||
	    f.hold_ms > 4000 || !f.crop_w || !f.crop_h || f.crop_w > 2048 ||
	    f.crop_h > H || f.x > W - f.crop_w || f.y > H - f.crop_h ||
	    f.length > SURFACE + SURFACE / 32 || f.width > W || f.height > H)
		return -EINVAL;
	fp = fget(f.fd);
	if (!fp)
		return -EBADF;
	display = bus_find_device_by_name(&platform_bus_type, NULL,
					  "display-engine");
	planes = bus_find_device_by_name(&platform_bus_type, NULL,
					 "5100000.planes");
	if (!display || !planes ||
	    !of_device_is_compatible(planes->of_node,
				     "allwinner,sun60i-a733-de35-planes"))
		goto out;
	drm = dev_get_drvdata(display);
	if (!drm || fp->f_op != drm->driver->fops)
		goto out;
	priv = fp->private_data;
	if (priv->minor->dev != drm || !drm_is_current_master(priv))
		goto out;
	obj = drm_gem_object_lookup(priv, f.handle);
	if (!obj || obj->import_attach)
		goto out;
	len = PAGE_ALIGN(SURFACE) + PAGE_SIZE;
	s.buf = dma_alloc_coherent(planes, len, &s.dma, GFP_KERNEL);
	if (!s.buf) {
		ret = -ENOMEM;
		goto out;
	}
	if (f.src) {
		db = dma_buf_get(f.src - 1);
		if (IS_ERR(db)) {
			ret = PTR_ERR(db);
			goto out;
		}
		attach = dma_buf_attach(db, planes);
		if (IS_ERR(attach)) {
			ret = PTR_ERR(attach);
			goto out;
		}
		sgt = dma_buf_map_attachment_unlocked(attach, DMA_TO_DEVICE);
		if (IS_ERR(sgt)) {
			ret = PTR_ERR(sgt);
			goto out;
		}
		header = ALIGN(f.width * f.height / 8, 256);
		offset = ALIGN(header, 4096) - header;
		ret = -ERANGE;
		if (f.length != header + f.width * f.height * 4 ||
		    db->size < offset + f.length ||
		    drm_prime_get_contiguous_size(sgt) < offset + f.length)
			goto out;
	}
	s.top = ioremap(DE_TOP, SZ_4K);
	s.wb = ioremap(0x5000000 + WB, SZ_4K);
	s.vi = ioremap(0x5000000 + VI, SZ_4K);
	ret = -ENXIO;
	if (!s.top || !s.wb || !s.vi)
		goto out;
	ret = -EBUSY;
	drm_modeset_lock_all(drm);
	drm_for_each_crtc(crtc, drm) {
		struct drm_plane_state *ps = crtc->primary->state;

		if (drm_crtc_index(crtc) || !crtc->state->active || !ps->fb ||
		    ps->fb->obj[0] != obj || ps->crtc != crtc ||
		    (ps->fb->format->format != DRM_FORMAT_ABGR8888 &&
		     ps->fb->format->format != DRM_FORMAT_ABGR2101010) ||
		    ps->fb->modifier ||
		    crtc->state->plane_mask != drm_plane_mask(crtc->primary))
			continue;
		if (f.src) {
			ret = sun60i_tfbd_prepare(
				&regs, ps->fb->format->format, f.width,
				f.height, W, H,
				sg_dma_address(sgt->sgl) + offset, f.length);
			if (ret)
				break;
		}
		s.crtc = crtc;
		ret = probe_frame(&s, &f, &regs, &safe);
		break;
	}
	drm_modeset_unlock_all(drm);
	if (!ret && copy_to_user((void __user *)arg, &f, sizeof(f)))
		ret = -EFAULT;
	if (!ret && f.capture &&
	    copy_to_user(u64_to_user_ptr(f.capture), s.buf + PAGE_SIZE,
			 f.crop_w * f.crop_h * 4))
		ret = -EFAULT;
out:
	if (s.vi)
		iounmap(s.vi);
	if (s.wb)
		iounmap(s.wb);
	if (s.top)
		iounmap(s.top);
	if (safe && !IS_ERR_OR_NULL(sgt))
		dma_buf_unmap_attachment_unlocked(attach, sgt, DMA_TO_DEVICE);
	if (safe && !IS_ERR_OR_NULL(attach))
		dma_buf_detach(db, attach);
	if (safe && !IS_ERR_OR_NULL(db))
		dma_buf_put(db);
	if (s.buf && safe)
		dma_free_coherent(planes, len, s.buf, s.dma);
	if (obj)
		drm_gem_object_put(obj);
	put_device(display);
	put_device(planes);
	fput(fp);
	return ret;
}

static const struct file_operations ops = { .owner = THIS_MODULE,
					    .unlocked_ioctl = probe_ioctl };
static struct miscdevice probe_dev = { .minor = MISC_DYNAMIC_MINOR,
				       .name = "tfbd-test",
				       .fops = &ops,
				       .mode = 0600 };
module_misc_device(probe_dev);
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("DMA_BUF");
MODULE_DESCRIPTION("DE352 isolated TFBD scanout comparison");
