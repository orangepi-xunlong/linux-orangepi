 /*
 * Copyright (c) CompanyNameMagicTag 2022-2029. All rights reserved.
 * Description: For Wing USB Controller
 * Author: AuthorNameMagicTag
 * Create: 2022.09.01
 */

#ifndef _WING_USB_PROC_H_
#define _WING_USB_PROC_H_

#include <linux/device.h>
#include <linux/kernel.h>
#include "wing_usb.h"

int wing_usb_create_proc_entry(struct device *dev, struct wing_usb *wusb);
void wing_usb_remove_proc_entry(struct device *dev, struct wing_usb *wusb);

#endif /* _WING_USB_PROC_H_ */
