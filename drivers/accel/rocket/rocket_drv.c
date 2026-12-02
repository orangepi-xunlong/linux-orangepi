// SPDX-License-Identifier: GPL-2.0-only
/* Copyright 2024-2025 Tomeu Vizoso <tomeu@tomeuvizoso.net> */

#include <drm/drm_accel.h>
#include <drm/drm_drv.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_print.h>
#include <drm/rocket_accel.h>
#include <linux/clk.h>
#include <linux/err.h>
#include <linux/iommu.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include "rocket_device.h"
#include "rocket_devfreq.h"
#include "rocket_drv.h"
#include "rocket_gem.h"
#include "rocket_job.h"

/*
 * Facade device, used to expose a single DRM device to userspace, that
 * schedules jobs to any RKNN cores in the system.
 */
static struct platform_device *drm_dev;
static struct rocket_device *rdev;

static void
rocket_vm_destroy(struct kref *kref)
{
	struct rocket_vm *vm = container_of(kref, struct rocket_vm, kref);

	drm_mm_takedown(&vm->mm);
	mutex_destroy(&vm->lock);
	iommu_domain_free(vm->domain);
	vm->domain = NULL;
	kfree(vm);
}

static struct rocket_vm *
rocket_vm_create(struct device *dev)
{
	struct rocket_vm *vm = kmalloc_obj(*vm);
	u64 start, end;
	void *err;

	if (!vm)
		return ERR_PTR(-ENOMEM);

	vm->domain = iommu_paging_domain_alloc(dev);
	if (IS_ERR(vm->domain)) {
		err = ERR_CAST(vm->domain);
		kfree(vm);
		return err;
	}

	start = vm->domain->geometry.aperture_start;
	end = vm->domain->geometry.aperture_end;
	drm_mm_init(&vm->mm, start, end - start + 1);
	mutex_init(&vm->lock);
	kref_init(&vm->kref);

	return vm;
}

struct rocket_vm *
rocket_vm_get(struct rocket_file_priv *rocket_priv)
{
	kref_get(&rocket_priv->vm->kref);
	return rocket_priv->vm;
}

void
rocket_vm_put(struct rocket_vm *vm)
{
	kref_put(&vm->kref, rocket_vm_destroy);
}

static struct rocket_core *rocket_first_live_core(struct rocket_device *rdev)
{
	for (unsigned int core = 0; core < rdev->max_cores; core++)
		if (rdev->cores[core].dev)
			return &rdev->cores[core];

	return NULL;
}

static int
rocket_open(struct drm_device *dev, struct drm_file *file)
{
	struct rocket_device *rdev = to_rocket_device(dev);
	struct rocket_file_priv *rocket_priv;
	struct rocket_core *core;
	int ret;

	if (!try_module_get(THIS_MODULE))
		return -EINVAL;

	rocket_priv = kzalloc_obj(*rocket_priv);
	if (!rocket_priv) {
		ret = -ENOMEM;
		goto err_put_mod;
	}

	/*
	 * Any bound core will do for the domain: it is attached to the group
	 * of whichever core runs a job, and the NPU IOMMUs are all the same.
	 */
	core = rocket_first_live_core(rdev);
	if (!core) {
		ret = -ENODEV;
		goto err_free;
	}

	rocket_priv->rdev = rdev;
	rocket_priv->vm = rocket_vm_create(core->dev);
	if (IS_ERR(rocket_priv->vm)) {
		ret = PTR_ERR(rocket_priv->vm);
		goto err_free;
	}

	file->driver_priv = rocket_priv;

	ret = rocket_job_open(rocket_priv);
	if (ret)
		goto err_vm_put;

	return 0;

err_vm_put:
	rocket_vm_put(rocket_priv->vm);
err_free:
	kfree(rocket_priv);
err_put_mod:
	module_put(THIS_MODULE);
	return ret;
}

static void
rocket_postclose(struct drm_device *dev, struct drm_file *file)
{
	struct rocket_file_priv *rocket_priv = file->driver_priv;

	rocket_job_close(rocket_priv);
	rocket_vm_put(rocket_priv->vm);
	kfree(rocket_priv);
	module_put(THIS_MODULE);
}

static int
rocket_ioctl_get_param(struct drm_device *dev, void *data, struct drm_file *file)
{
	struct rocket_device *rdev = to_rocket_device(dev);
	struct drm_rocket_get_param *args = data;
	const struct rocket_soc_data *soc;
	struct rocket_core *core;

	if (args->reserved != 0) {
		drm_dbg(dev, "Reserved field in drm_rocket_get_param struct should be 0.\n");
		return -EINVAL;
	}

	core = rocket_first_live_core(rdev);
	if (!core)
		return -ENODEV;

	soc = READ_ONCE(core->soc);
	if (!soc)
		return -ENODEV;

	switch (args->param) {
	case DRM_ROCKET_PARAM_HW_VERSION:
		args->value = soc->hw_version;
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct drm_ioctl_desc rocket_drm_driver_ioctls[] = {
#define ROCKET_IOCTL(n, func) \
	DRM_IOCTL_DEF_DRV(ROCKET_##n, rocket_ioctl_##func, 0)

	ROCKET_IOCTL(CREATE_BO, create_bo),
	ROCKET_IOCTL(SUBMIT, submit),
	ROCKET_IOCTL(PREP_BO, prep_bo),
	ROCKET_IOCTL(FINI_BO, fini_bo),
	ROCKET_IOCTL(GET_PARAM, get_param),
};

DEFINE_DRM_ACCEL_FOPS(rocket_accel_driver_fops);

/*
 * Rocket driver version:
 * - 1.0 - initial interface
 */
static const struct drm_driver rocket_drm_driver = {
	.driver_features	= DRIVER_COMPUTE_ACCEL | DRIVER_GEM,
	.open			= rocket_open,
	.postclose		= rocket_postclose,
	.gem_create_object	= rocket_gem_create_object,
	.ioctls			= rocket_drm_driver_ioctls,
	.num_ioctls		= ARRAY_SIZE(rocket_drm_driver_ioctls),
	.fops			= &rocket_accel_driver_fops,
	.name			= "rocket",
	.desc			= "rocket DRM",
};

/*
 * The extra bit that rocket_job_hw_submit() sets in the S_POINTER registers
 * is the hardware number of the core, which is its position among the core
 * nodes in the devicetree: a disabled core keeps its number. The slot a core
 * takes in rdev->cores[] is the order the cores happened to bind in, and the
 * two only agree while the cores that bind are a prefix of those nodes, in
 * devicetree order. Every task submitted to a core whose slot is not its
 * hardware number then times out.
 */
static int rocket_core_hw_index(struct device *dev)
{
	struct device_node *np;
	int index = 0;

	for_each_matching_node(np, dev->driver->of_match_table) {
		if (np == dev->of_node) {
			of_node_put(np);
			return index;
		}
		index++;
	}

	return -ENODEV;
}

static int rocket_probe(struct platform_device *pdev)
{
	const struct rocket_soc_data *soc = of_device_get_match_data(&pdev->dev);
	int index = rocket_core_hw_index(&pdev->dev);
	int ret;

	if (!soc) {
		dev_err(&pdev->dev, "no match data for this device\n");
		return -ENODEV;
	}

	if (index < 0)
		return index;

	if (rdev == NULL) {
		/* First core probing, initialize DRM device. */
		rdev = rocket_device_init(drm_dev, &rocket_drm_driver);
		if (IS_ERR(rdev)) {
			int err = PTR_ERR(rdev);

			dev_err(&pdev->dev, "failed to initialize rocket device\n");
			rdev = NULL;
			return err;
		}
	}

	unsigned int core;

	dev_set_drvdata(&pdev->dev, rdev);

	/*
	 * Take the first free slot: cores can unbind and rebind in any
	 * order. The scan-then-claim relies on platform probes running
	 * sequentially; revisit if the driver ever enables async probe.
	 */
	for (core = 0; core < rdev->max_cores; core++)
		if (!rdev->cores[core].dev)
			break;
	if (WARN_ON(core == rdev->max_cores))
		return -ENXIO;

	rdev->cores[core].rdev = rdev;
	rdev->cores[core].dev = &pdev->dev;
	rdev->cores[core].soc = soc;
	rdev->cores[core].index = index;

	rdev->num_cores++;

	ret = rocket_core_init(&rdev->cores[core]);
	if (ret)
		goto err_core;

	/*
	 * Every core described in the devicetree has to be bound before the
	 * devfreq device goes up. A rate change resumes all of them and keeps
	 * them resumed, and a core that had not probed yet would come up later
	 * underneath a raised clock.
	 */
	if (soc->has_npu_devfreq && rdev->num_cores == rdev->max_cores) {
		ret = rocket_devfreq_init(rdev);
		if (ret) {
			rocket_core_fini(&rdev->cores[core]);
			goto err_core;
		}
	}

	return 0;

err_core:
	rdev->cores[core].dev = NULL;
	rdev->num_cores--;

	if (rdev->num_cores == 0) {
		rocket_device_fini(rdev);
		rdev = NULL;
	}

	return ret;
}

static int find_core_for_dev(struct device *dev);

static void rocket_remove(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	int core = find_core_for_dev(dev);

	if (WARN_ON(core < 0))
		return;

	/* The devfreq device drives every core, so it goes before any of them. */
	rocket_devfreq_fini(rdev);

	rocket_core_fini(&rdev->cores[core]);
	rdev->cores[core].dev = NULL;
	rdev->num_cores--;

	if (rdev->num_cores == 0) {
		/* Last core removed, deinitialize DRM device. */
		rocket_device_fini(rdev);
		rdev = NULL;
	}
}

static const struct rocket_soc_data rk3588_soc_data = {
	.num_clks = 4,
	.num_resets = 2,
	.task_con_16bit = false,
	.has_npu_devfreq = true,
	.hw_version = DRM_ROCKET_HW_RK3588,
};

static const struct rocket_soc_data rk3576_soc_data = {
	.num_clks = 6,
	.num_resets = 1,
	.task_con_16bit = true,
	.hw_version = DRM_ROCKET_HW_RK3576,
};

const struct of_device_id rocket_dt_match[] = {
	{ .compatible = "rockchip,rk3588-rknn-core", .data = &rk3588_soc_data },
	{ .compatible = "rockchip,rk3576-rknn-core", .data = &rk3576_soc_data },
	{}
};
MODULE_DEVICE_TABLE(of, rocket_dt_match);

static int find_core_for_dev(struct device *dev)
{
	struct rocket_device *rdev = dev_get_drvdata(dev);

	for (unsigned int core = 0; core < rdev->max_cores; core++) {
		if (dev == rdev->cores[core].dev)
			return core;
	}

	return -1;
}

/*
 * Put the compute clock back where the bootloader had it. The cores share
 * this clock, so this is only correct once none of them is running any more.
 *
 * Lowering the rate is safe with the power islands down as long as the boot
 * rate is one the firmware serves from GPLL, which on the RK3588 is the
 * 200 MHz the devicetree pins: for that rate the firmware touches only the
 * CRU clock selectors, none of the NPU's own registers.
 */
static void rocket_npu_restore_boot_rate(struct rocket_core *core)
{
	struct rocket_device *rdev = core->rdev;
	int err;

	if (!rdev->npu_boot_rate)
		return;

	/*
	 * Go through the OPP core once there is a table, never behind its
	 * back: it caches the OPP it last applied and skips a request for that
	 * same OPP, so a raw clk_set_rate() here would make the next request
	 * for the raised rate a silent no-op, with sysfs reporting a rate the
	 * hardware was not running.
	 */
	if (rdev->devfreq.owner)
		err = rocket_devfreq_set_boot_rate(rdev);
	else
		err = clk_set_rate(core->clks[2].clk, rdev->npu_boot_rate);

	if (err)
		dev_warn(core->dev,
			 "failed to restore the NPU boot rate of %lu Hz: %d\n",
			 rdev->npu_boot_rate, err);
}

static int rocket_device_runtime_resume(struct device *dev)
{
	struct rocket_device *rdev = dev_get_drvdata(dev);
	int core = find_core_for_dev(dev);
	int err = 0;

	if (core < 0)
		return -ENODEV;

	err = clk_bulk_prepare_enable(rdev->cores[core].soc->num_clks, rdev->cores[core].clks);
	if (err) {
		dev_err(dev, "failed to enable (%d) clocks for core %d\n", err, core);
		return err;
	}

	atomic_inc(&rdev->active_cores);

	return 0;
}

static int rocket_device_runtime_suspend(struct device *dev)
{
	struct rocket_device *rdev = dev_get_drvdata(dev);
	int core = find_core_for_dev(dev);

	if (core < 0)
		return -ENODEV;

	if (!rocket_job_is_idle(&rdev->cores[core]))
		return -EBUSY;

	clk_bulk_disable_unprepare(rdev->cores[core].soc->num_clks, rdev->cores[core].clks);

	if (atomic_dec_and_test(&rdev->active_cores))
		rocket_npu_restore_boot_rate(&rdev->cores[core]);

	return 0;
}

static int rocket_device_suspend(struct device *dev)
{
	struct rocket_device *rdev = dev_get_drvdata(dev);

	/*
	 * pm_runtime_force_suspend() below powers this core down whatever the
	 * runtime PM usage count says, so the references taken while the clock
	 * is raised do not hold it off. Put the rate back first; the call is a
	 * no-op on every core after the first.
	 */
	rocket_devfreq_suspend(rdev);

	return pm_runtime_force_suspend(dev);
}

EXPORT_GPL_DEV_PM_OPS(rocket_pm_ops) = {
	RUNTIME_PM_OPS(rocket_device_runtime_suspend, rocket_device_runtime_resume, NULL)
	SYSTEM_SLEEP_PM_OPS(rocket_device_suspend, pm_runtime_force_resume)
};

/*
 * A kexec hands the next kernel whatever rate is set here, and that kernel
 * will power the islands up before it looks at the clock.
 *
 * Take the devfreq device down before restoring the rate rather than after.
 * Nothing freezes workqueues on this path, so a governor tick that landed
 * after the restore would raise the clock straight back up and hand on exactly
 * what this is here to prevent.
 *
 * The hook runs once per core. After the first call the devfreq device is
 * gone, and each later restore asks the clock for the rate it already has,
 * which the clock framework drops before it reaches the firmware.
 */
static void rocket_shutdown(struct platform_device *pdev)
{
	struct rocket_device *rdev = dev_get_drvdata(&pdev->dev);
	int core;

	if (!rdev)
		return;

	rocket_devfreq_fini(rdev);

	core = find_core_for_dev(&pdev->dev);
	if (core >= 0)
		rocket_npu_restore_boot_rate(&rdev->cores[core]);
}

static struct platform_driver rocket_driver = {
	.probe = rocket_probe,
	.remove = rocket_remove,
	.shutdown = rocket_shutdown,
	.driver	 = {
		.name = "rocket",
		.pm = pm_ptr(&rocket_pm_ops),
		.of_match_table = rocket_dt_match,
	},
};

static int __init rocket_register(void)
{
	drm_dev = platform_device_register_simple("rknn", -1, NULL, 0);
	if (IS_ERR(drm_dev))
		return PTR_ERR(drm_dev);

	return platform_driver_register(&rocket_driver);
}

static void __exit rocket_unregister(void)
{
	platform_driver_unregister(&rocket_driver);

	platform_device_unregister(drm_dev);
}

module_init(rocket_register);
module_exit(rocket_unregister);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("DRM driver for the Rockchip NPU IP");
MODULE_AUTHOR("Tomeu Vizoso");
