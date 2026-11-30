// SPDX-License-Identifier: GPL-2.0
/* VM149C lens actuator, based on the Rockchip VM149C protocol. */
// Copyright (c) 2018 Fuzhou Rockchip Electronics Co., Ltd.

#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>

#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>

#define VM149C_MAX_POSITION	1023
#define VM149C_STEP_MODE	0x04

struct vm149c {
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler controls;
	u16 position;
};

static int vm149c_write_position(struct i2c_client *client, u16 position)
{
	__be16 data = cpu_to_be16((position << 4) | VM149C_STEP_MODE);
	int ret;

	ret = i2c_master_send(client, (const char *)&data, sizeof(data));
	if (ret < 0)
		return ret;

	return ret == sizeof(data) ? 0 : -EIO;
}

static int vm149c_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct vm149c *vcm = container_of(ctrl->handler, struct vm149c, controls);
	int ret;

	ret = vm149c_write_position(v4l2_get_subdevdata(&vcm->sd), ctrl->val);
	if (!ret)
		vcm->position = ctrl->val;

	return ret;
}

static int vm149c_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	return pm_runtime_resume_and_get(sd->dev);
}

static int vm149c_close(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	pm_runtime_put(sd->dev);
	return 0;
}

static int vm149c_suspend(struct device *dev)
{
	return vm149c_write_position(to_i2c_client(dev), 0);
}

static int vm149c_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct vm149c *vcm = container_of(sd, struct vm149c, sd);

	return vm149c_write_position(to_i2c_client(dev), vcm->position);
}

static const struct v4l2_ctrl_ops vm149c_ctrl_ops = {
	.s_ctrl = vm149c_set_ctrl,
};

static const struct v4l2_subdev_ops vm149c_subdev_ops;

static const struct v4l2_subdev_internal_ops vm149c_internal_ops = {
	.open = vm149c_open,
	.close = vm149c_close,
};

static int vm149c_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct vm149c *vcm;
	__be16 position;
	int ret;

	vcm = devm_kzalloc(dev, sizeof(*vcm), GFP_KERNEL);
	if (!vcm)
		return -ENOMEM;

	ret = devm_regulator_get_enable(dev, "vcc");
	if (ret)
		return dev_err_probe(dev, ret, "cannot enable lens supply\n");

	ret = i2c_master_recv(client, (char *)&position, sizeof(position));
	if (ret != sizeof(position))
		return dev_err_probe(dev, ret < 0 ? ret : -EIO,
				     "lens actuator did not respond\n");
	vcm->position = (be16_to_cpu(position) >> 4) & VM149C_MAX_POSITION;

	v4l2_i2c_subdev_init(&vcm->sd, client, &vm149c_subdev_ops);
	vcm->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	vcm->sd.internal_ops = &vm149c_internal_ops;
	vcm->sd.entity.function = MEDIA_ENT_F_LENS;

	v4l2_ctrl_handler_init(&vcm->controls, 1);
	v4l2_ctrl_new_std(&vcm->controls, &vm149c_ctrl_ops,
			  V4L2_CID_FOCUS_ABSOLUTE, 0, VM149C_MAX_POSITION, 1,
			  vcm->position);
	ret = vcm->controls.error;
	if (ret)
		goto err_controls;
	vcm->sd.ctrl_handler = &vcm->controls;

	ret = media_entity_pads_init(&vcm->sd.entity, 0, NULL);
	if (ret)
		goto err_controls;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	ret = v4l2_async_register_subdev(&vcm->sd);
	if (ret)
		goto err_pm;

	pm_runtime_idle(dev);
	return 0;

err_pm:
	pm_runtime_disable(dev);
	media_entity_cleanup(&vcm->sd.entity);
err_controls:
	v4l2_ctrl_handler_free(&vcm->controls);
	return ret;
}

static void vm149c_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);

	v4l2_async_unregister_subdev(sd);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		vm149c_write_position(client, 0);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
	media_entity_cleanup(&sd->entity);
}

static const struct dev_pm_ops vm149c_pm_ops = {
	SET_RUNTIME_PM_OPS(vm149c_suspend, vm149c_resume, NULL)
};

static const struct of_device_id vm149c_of_match[] = {
	{ .compatible = "silicon-touch,vm149c" },
	{ }
};
MODULE_DEVICE_TABLE(of, vm149c_of_match);

static const struct i2c_device_id vm149c_i2c_ids[] = {
	{ "vm149c" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, vm149c_i2c_ids);

static struct i2c_driver vm149c_driver = {
	.driver = {
		.name = "vm149c",
		.of_match_table = vm149c_of_match,
		.pm = &vm149c_pm_ops,
	},
	.probe = vm149c_probe,
	.remove = vm149c_remove,
	.id_table = vm149c_i2c_ids,
};
module_i2c_driver(vm149c_driver);

MODULE_DESCRIPTION("Silicon Touch VM149C camera lens actuator");
MODULE_LICENSE("GPL");
