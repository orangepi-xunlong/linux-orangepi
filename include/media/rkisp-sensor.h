/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _RKISP_SENSOR_H
#define _RKISP_SENSOR_H

#include <linux/compat.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/rk-camera-module.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-rect.h>
#include <media/v4l2-subdev.h>

/* CIF crops the transmitted frame. Mainline sensors may report array bounds. */
static inline int rkisp_sensor_get_output_crop(struct v4l2_subdev *sd,
					       struct v4l2_subdev_selection *sel)
{
	struct v4l2_subdev_format fmt = {
		.which = sel->which,
		.pad = sel->pad,
		.stream = sel->stream,
	};
	struct v4l2_rect frame = {};
	int ret;

	ret = v4l2_subdev_call_state_active(sd, pad, get_selection, sel);
	if (ret)
		return ret;
	ret = v4l2_subdev_call_state_active(sd, pad, get_fmt, &fmt);
	if (ret)
		return ret;

	frame.width = fmt.format.width;
	frame.height = fmt.format.height;
	return v4l2_rect_enclosed(&sel->r, &frame) ? 0 : -ERANGE;
}

/* Fixed-bus mainline sensors describe their bus in the firmware endpoint. */
static inline int rkisp_sensor_get_mbus_config(struct v4l2_subdev *sd,
					     unsigned int pad,
					     struct v4l2_mbus_config *config)
{
	struct v4l2_fwnode_endpoint vep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *ep;
	int ret;

	ret = v4l2_subdev_call(sd, pad, get_mbus_config, pad, config);
	if (ret != -ENOIOCTLCMD)
		return ret;
	if (!sd || sd->entity.function != MEDIA_ENT_F_CAM_SENSOR)
		return ret;

	ep = fwnode_graph_get_next_endpoint(dev_fwnode(sd->dev), NULL);
	if (!ep)
		return -ENODEV;
	ret = v4l2_fwnode_endpoint_parse(ep, &vep);
	fwnode_handle_put(ep);
	if (ret)
		return ret;
	if (vep.bus_type != V4L2_MBUS_CSI2_DPHY)
		return -EINVAL;
	config->type = vep.bus_type;
	config->bus.mipi_csi2 = vep.bus.mipi_csi2;
	return 0;
}
/* Only BSP camera modules with explicit firmware metadata use the RKAIQ ABI. */
static inline void rkisp_sensor_set_name(struct v4l2_subdev *sd, const char *sensor)
{
	const char *facing;
	u32 index;

	if (!IS_ENABLED(CONFIG_VIDEO_ROCKCHIP_ISP) ||
	    device_property_read_u32(sd->dev, "rockchip,camera-module-index", &index) ||
	    device_property_read_string(sd->dev, "rockchip,camera-module-facing", &facing))
		return;

	snprintf(sd->name, sizeof(sd->name), "m%02u_%c_%s %s", index,
		 !strcmp(facing, "back") ? 'b' : 'f', sensor, dev_name(sd->dev));
}

static inline long rkisp_sensor_ioctl(struct v4l2_subdev *sd, unsigned int cmd,
				     void *arg, const char *sensor)
{
	struct rkmodule_inf *info = arg;
	const char *name;

	if (!IS_ENABLED(CONFIG_VIDEO_ROCKCHIP_ISP) ||
	    !device_property_present(sd->dev, "rockchip,camera-module-index") ||
	    cmd != RKMODULE_GET_MODULE_INFO)
		return -ENOIOCTLCMD;

	memset(info, 0, sizeof(*info));
	strscpy(info->base.sensor, sensor, sizeof(info->base.sensor));
	if (!device_property_read_string(sd->dev, "rockchip,camera-module-name", &name))
		strscpy(info->base.module, name, sizeof(info->base.module));
	if (!device_property_read_string(sd->dev, "rockchip,camera-module-lens-name", &name))
		strscpy(info->base.lens, name, sizeof(info->base.lens));
	return 0;
}

#ifdef CONFIG_COMPAT
static inline long rkisp_sensor_compat_ioctl32(struct v4l2_subdev *sd,
					      unsigned int cmd, unsigned long arg)
{
	struct rkmodule_inf *info;
	long ret;

	if (cmd != RKMODULE_GET_MODULE_INFO)
		return -ENOIOCTLCMD;
	info = kzalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	ret = v4l2_subdev_call(sd, core, ioctl, cmd, info);
	if (!ret && copy_to_user(compat_ptr(arg), info, sizeof(*info)))
		ret = -EFAULT;
	kfree(info);
	return ret;
}
#endif
#endif
