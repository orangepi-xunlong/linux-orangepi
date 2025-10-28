/*
 * Copyright (c) 2025 HiSilicon (Shanghai) Technologies Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

#include <linux/bitops.h>
#include <linux/phy.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/version.h>
#include "gmac.h"

#define RTL821X_WOL_CTRL			0x10
#define RTL821X_LED_CTRL			0x10
#define RTL821X_INTBCR				0x16
#define RTL821X_PHYCR1				0x18
#define RTL821X_PHYCR2				0x19
#define RTL821X_PAGE_SELECT			0x1f

#define RTL821X_PIN_PMEB_SELECT		BIT(5)
#define RTL821X_WOL_MAGIC_ENABLE	BIT(12)
#define RTL821X_WOL_UNICAST_ENABLE	BIT(10)

#define RTL821X_REG24_ALDPS_PLL_OFF_ENABLE	BIT(1)
#define RTL821X_REG24_ALDPS_ENABLE		BIT(2)
#define RTL821X_REG24_ALDPS_XTAL_OFF_ENABLE	BIT(12)

#define RTL821X_REG25_CLKOUT_ENABLE		BIT(0)
#define RTL821X_REG25_RSVD8			BIT(8)

#define RTL821X_WOL_PAGE			0xd8a
#define RTL821X_LED_PAGE			0xd04

#define RTL821X_LED_CTRL_DEFAULT	0x8170
#define NUM_8 8

#define MII_EXP_ADDR        0x1E
#define MII_EXP_DATA        0x1F
#define YT8521X_MACADDR_CFG1	0xa007
#define YT8521X_MACADDR_CFG2    0xa008
#define YT8521X_MACADDR_CFG3    0xa009
#define YT8521X_WOL_CFG			0xa00a
#define YT8521X_LED0_CFG		0xa00c
#define YT8521X_LED1_CFG		0xa00d
#define YT8521X_LED2_CFG		0xa00e

#define YT8521X_LED0_CFG_DEFAULT	0x1e00
#define YT8521X_LED1_CFG_DEFAULT	0x1800

#define YT8521X_PMEB_SEL		BIT(6)
#define YT8521X_WOL_ENA			BIT(3)
#define YT8521X_PME_N_LEVEL_TRIGGERD	BIT(0)

static int rtl821x_read_page(struct phy_device *phydev)
{
	return phy_read(phydev, RTL821X_PAGE_SELECT);
}

static int rtl821x_write_page(struct phy_device *phydev, int page)
{
	return phy_write(phydev, RTL821X_PAGE_SELECT, page);
}

static int rtl821x_set_wol_mac(struct phy_device *phydev, const u8 *mac)
{
	int oldpage = rtl821x_read_page(phydev);

	rtl821x_write_page(phydev, 0xd8c);
	phy_write(phydev, 0x10, mac[0] | (mac[1] << NUM_8));
	phy_write(phydev, 0x11, mac[2] | (mac[3] << NUM_8)); /* 2,3:mac addr array offset */
	phy_write(phydev, 0x12, mac[4] | (mac[5] << NUM_8)); /* 4,5:mac addr array offset */
	rtl821x_write_page(phydev, oldpage);
	return 0;
}

static int rtl821x_enter_pmeb_mode(struct phy_device *phydev)
{
	int oldpage = rtl821x_read_page(phydev);
	u32 val;

	rtl821x_write_page(phydev, 0xd40);
	val = (unsigned int)phy_read(phydev, RTL821X_INTBCR);
	val |= RTL821X_PIN_PMEB_SELECT;
	phy_write(phydev, RTL821X_INTBCR, val);
	rtl821x_write_page(phydev, oldpage);
	return 0;
}

static int rtl821x_wol_reset(struct phy_device *phydev)
{
	int oldpage = rtl821x_read_page(phydev);

	rtl821x_write_page(phydev, RTL821X_WOL_PAGE);
	phy_write(phydev, 0x11, 0x1fff);
	rtl821x_write_page(phydev, oldpage);
	return 0;
}


static int rtl821x_wol_waveform_config(struct phy_device *phydev)
{
#define PULSE_LOW_REGISTER 0x13 /* Interrupt Status Register */
	int oldpage = rtl821x_read_page(phydev);
	u32 val;

	rtl821x_write_page(phydev, RTL821X_WOL_PAGE);
	val = (u32)phy_read(phydev, PULSE_LOW_REGISTER);
	val |= 0x1;
	phy_write(phydev, PULSE_LOW_REGISTER, val);
	rtl821x_write_page(phydev, oldpage);
	return 0;
}

static int rtl821x_set_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	int oldpage;
	u16 wol_ctrl;
	struct net_device *netdev = phydev->attached_dev;
	struct gmac_netdev_local *priv = netdev_priv(netdev);

	oldpage = rtl821x_read_page(phydev);
	rtl821x_enter_pmeb_mode(phydev);
	rtl821x_wol_waveform_config(phydev);

	/* Set mac address */
	rtl821x_set_wol_mac(phydev, (const u8 *)netdev->dev_addr);

	/* Set max packet length */
	rtl821x_write_page(phydev, RTL821X_WOL_PAGE);
	phy_write(phydev, 0x11, 0x9fff);

	/* Enable wol events */
	wol_ctrl = (u16)phy_read(phydev, RTL821X_WOL_CTRL);
	if (wol->wolopts & WAKE_MAGIC) {
		wol_ctrl |= RTL821X_WOL_MAGIC_ENABLE;
	} else {
		wol_ctrl &= ~RTL821X_WOL_MAGIC_ENABLE;
	}
	if (wol->wolopts & WAKE_UCAST) {
		wol_ctrl |= RTL821X_WOL_UNICAST_ENABLE;
	} else {
		wol_ctrl &= ~RTL821X_WOL_UNICAST_ENABLE;
	}
	phy_write(phydev, RTL821X_WOL_CTRL, wol_ctrl);

	rtl821x_wol_reset(phydev);
	rtl821x_write_page(phydev, oldpage);

	netdev->wol_enabled = !!wol->wolopts;
	priv->phy_wol_enable = !!wol->wolopts;

	return 0;
}

static void rtl821x_get_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	u32 val;
	int oldpage;

	wol->supported = WAKE_UCAST | WAKE_MAGIC;
	wol->wolopts = 0;

	oldpage = rtl821x_read_page(phydev);
	rtl821x_write_page(phydev, RTL821X_WOL_PAGE);
	val = (u32)phy_read(phydev, RTL821X_WOL_CTRL);
	if (val & RTL821X_WOL_UNICAST_ENABLE) {
		wol->wolopts |= WAKE_UCAST;
	}

	if (val & RTL821X_WOL_MAGIC_ENABLE) {
		wol->wolopts |= WAKE_MAGIC;
	}
	rtl821x_write_page(phydev, oldpage);
}

static int rtl821x_suspend(struct phy_device *phydev)
{
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };
	u32 oldpage;

	phy_ethtool_get_wol(phydev, &wol);
	if (wol.wolopts) {
		oldpage = (u32)rtl821x_read_page(phydev);
		/* Set max packet length */
		rtl821x_write_page(phydev, RTL821X_WOL_PAGE);
		phy_write(phydev, 0x11, 0x9fff);
		rtl821x_write_page(phydev, oldpage);

		return 0;
	}

	return genphy_suspend(phydev);
}

static int rtl821x_resume(struct phy_device *phydev)
{
	rtl821x_wol_reset(phydev);
	return genphy_resume(phydev);
}

static void rtl821x_disable_clkout(struct phy_device *phydev)
{
	int oldpage = rtl821x_read_page(phydev);
	u32 val;

	/* disalbe CLKOUT */
	rtl821x_write_page(phydev, 0xa43);
	val = (unsigned int)phy_read(phydev, RTL821X_PHYCR2);
	val &= ~RTL821X_REG25_CLKOUT_ENABLE;
	phy_write(phydev, RTL821X_PHYCR2, val);

	/* reset phy */
	rtl821x_write_page(phydev, 0x0);
	if (genphy_soft_reset(phydev) != 0)
		pr_err("rtl821x: phy_reset failed while disable_CLKOUT\n");

	rtl821x_write_page(phydev, oldpage);

	return;
}

static void rtl821x_set_aldps_mode(struct phy_device *phydev)
{
	int oldpage = rtl821x_read_page(phydev);
	u32 val;

	/* enable ALDPS: Advance Link Down Power Saving */
	rtl821x_write_page(phydev, 0xa43);
	val = (unsigned int)phy_read(phydev, RTL821X_PHYCR1);
	val |= RTL821X_REG24_ALDPS_ENABLE;
	phy_write(phydev, RTL821X_PHYCR1, val);

	/* more details about setting ALDPS */
	val |= RTL821X_REG24_ALDPS_XTAL_OFF_ENABLE;
	val |= RTL821X_REG24_ALDPS_PLL_OFF_ENABLE;
	phy_write(phydev, RTL821X_PHYCR1, val);

	val = (unsigned int)phy_read(phydev, RTL821X_PHYCR2);
	val |= RTL821X_REG25_RSVD8;
	phy_write(phydev, RTL821X_PHYCR2, val);

	rtl821x_write_page(phydev, oldpage);

	return;
}

static bool confirm_status_in_phy_dts(struct phy_device *phydev, char *name, char *status)
{
	struct device_node *node = phydev->mdio.dev.of_node;
	struct property *pp;
	char *value;

	if (name == NULL || status == NULL) {
		pr_err("Invalid NULL property name or status input!\n");
		return false;
	}

	pp = of_find_property(node, name, NULL);
	if (pp == NULL)
		return false;

	value = pp->value;

	return strncmp(value, status, strlen(status)) == 0 ? true : false;
}

static void rtl821x_phyled_set(struct phy_device *phydev)
{
	struct device_node *node = phydev->mdio.dev.of_node;
	unsigned int phyled_val = 0;

	if (of_property_read_u32(node, "led-cfg", &phyled_val) == 0) {
		rtl821x_write_page(phydev, RTL821X_LED_PAGE);
		phy_write(phydev, RTL821X_LED_CTRL, phyled_val);
	}
	return;
}

static int rtl821x_config_init(struct phy_device *phydev)
{
	int oldpage;
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };
	wol.wolopts |= WAKE_MAGIC;

	phy_ethtool_set_wol(phydev, &wol);

	rtl821x_disable_clkout(phydev); /* HW not support CLKOUT */
	if (confirm_status_in_phy_dts(phydev, "ALDPS", "enabled"))
		rtl821x_set_aldps_mode(phydev);

	oldpage = rtl821x_read_page(phydev);
	if (confirm_status_in_phy_dts(phydev, "phy-led", "enabled")) {
		rtl821x_phyled_set(phydev);
	} else {
		rtl821x_write_page(phydev, RTL821X_LED_PAGE);
		phy_write(phydev, RTL821X_LED_CTRL, RTL821X_LED_CTRL_DEFAULT);
	}
	rtl821x_write_page(phydev, oldpage);
	return 0;
}

static int yt8521x_phy_exp_write(struct phy_device *phydev, u32 regnum, u16 val)
{
	int ret;

	ret = phy_write(phydev, MII_EXP_ADDR, regnum);
	if (ret != 0)
		return ret;

	ret = phy_write(phydev, MII_EXP_DATA, val);
	if (ret != 0)
		return ret;
	return 0;
}

static int yt8521x_phy_exp_read(struct phy_device *phydev, u32 regnum)
{
	int ret;

	ret = phy_write(phydev, MII_EXP_ADDR, regnum);
	if (ret != 0)
		return ret;

	ret = phy_read(phydev, MII_EXP_DATA);
	if (ret != 0)
		return ret;
	return 0;
}

static void yt8521x_phyled_set(struct phy_device *phydev)
{
	struct device_node *node = phydev->mdio.dev.of_node;
	unsigned int phyled_val0 = 0;
	unsigned int phyled_val1 = 0;
	unsigned int phyled_val2 = 0;

	if (of_property_read_u32(node, "led-cfg", &phyled_val0) == 0)
		yt8521x_phy_exp_write(phydev, YT8521X_LED0_CFG, phyled_val0);

	if (of_property_read_u32(node, "led-cfg1", &phyled_val1) == 0)
		yt8521x_phy_exp_write(phydev, YT8521X_LED1_CFG, phyled_val1);

	if (of_property_read_u32(node, "led-cfg2", &phyled_val2) == 0)
		yt8521x_phy_exp_write(phydev, YT8521X_LED2_CFG, phyled_val2);

	return;
}

static int yt8521x_config_init(struct phy_device *phydev)
{
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };
	wol.wolopts |= WAKE_MAGIC;

	phy_ethtool_set_wol(phydev, &wol);
	if (confirm_status_in_phy_dts(phydev, "phy-led", "enabled")) {
		yt8521x_phyled_set(phydev);
	} else {
		yt8521x_phy_exp_write(phydev, YT8521X_LED0_CFG, YT8521X_LED0_CFG_DEFAULT);
		yt8521x_phy_exp_write(phydev, YT8521X_LED1_CFG, YT8521X_LED1_CFG_DEFAULT);
	}
	return 0;
}

static int yt8521x_set_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	struct net_device *netdev = phydev->attached_dev;
	u8 *mac = (u8 *)netdev->dev_addr;
	struct gmac_netdev_local *priv = netdev_priv(netdev);
	u16 wol_ctrl;

	/* Set mac address */
	yt8521x_phy_exp_write(phydev, YT8521X_MACADDR_CFG1, (mac[0] << NUM_8) | mac[1]);
	yt8521x_phy_exp_write(phydev, YT8521X_MACADDR_CFG2, (mac[2] << NUM_8) | mac[3]);
	yt8521x_phy_exp_write(phydev, YT8521X_MACADDR_CFG3, (mac[4] << NUM_8) | mac[5]);

	/* Enable wol events */
	wol_ctrl = yt8521x_phy_exp_read(phydev, YT8521X_WOL_CFG);
	wol_ctrl |= YT8521X_PMEB_SEL;
	wol_ctrl |= YT8521X_PME_N_LEVEL_TRIGGERD;
	if (wol->wolopts & WAKE_MAGIC) {
		wol_ctrl |= YT8521X_WOL_ENA;
	} else {
		wol_ctrl &= ~YT8521X_WOL_ENA;
	}
	yt8521x_phy_exp_write(phydev, YT8521X_WOL_CFG, wol_ctrl);

	netdev->wol_enabled = !!wol->wolopts;
	priv->phy_wol_enable = !!wol->wolopts;

	return 0;
}

static void yt8521x_get_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	u16 wol_ctrl;

	wol->supported = WAKE_MAGIC;
	wol->wolopts = 0;

	wol_ctrl = yt8521x_phy_exp_read(phydev, YT8521X_WOL_CFG);
	if (wol_ctrl & YT8521X_WOL_ENA) {
		wol->wolopts |= WAKE_MAGIC;
	}
}

static int yt8521x_suspend(struct phy_device *phydev)
{
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };

	phy_ethtool_get_wol(phydev, &wol);
	if (wol.wolopts) {
		return 0;
	}
	return genphy_suspend(phydev);
}

static int yt8521x_resume(struct phy_device *phydev)
{
	return genphy_resume(phydev);
}

struct hlphy_priv {
	__u32   wolopts;
};

static int hlphy_probe(struct phy_device *phydev)
{
	struct device *dev = &phydev->mdio.dev;
	struct hlphy_priv *priv;

	if (confirm_status_in_phy_dts(phydev, "hlphy-driver", "disabled"))
		return -1;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->wolopts = 0;
	phydev->priv = priv;

	return 0;
}

static int hlphy_config_init(struct phy_device *phydev)
{
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };
	wol.wolopts |= WAKE_MAGIC;

	phy_ethtool_set_wol(phydev, &wol);
	return 0;
}

static int hlphy_suspend(struct phy_device *phydev)
{
	struct ethtool_wolinfo wol = { .cmd = ETHTOOL_GWOL };

	phy_ethtool_get_wol(phydev, &wol);

	if (wol.wolopts != 0)
		return 0;
	else
		return genphy_suspend(phydev);
}

static int hlphy_set_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	struct net_device *netdev = phydev->attached_dev;
	struct gmac_netdev_local *mac_priv = netdev_priv(netdev);
	struct hlphy_priv *priv = phydev->priv;

	netdev->wol_enabled = !!wol->wolopts;
	mac_priv->phy_wol_enable = !!wol->wolopts;
	priv->wolopts = wol->wolopts;

	return 0;
}

static void hlphy_get_wol(struct phy_device *phydev, struct ethtool_wolinfo *wol)
{
	struct hlphy_priv *priv = phydev->priv;

	wol->supported = WAKE_MAGIC;

	if (priv->wolopts != 0)
		wol->wolopts = WAKE_MAGIC;
	else
		wol->wolopts = 0;
}

static int hlphy_match_phy_device(struct phy_device *phydev)
{
	return 1;
}

static struct phy_driver ext_phy_drvs[] = {
	{
		.phy_id     = 0x001cc916,
		.name       = "RTL8211F Gigabit Ethernet",
		.phy_id_mask    = 0x001fffff,
		.probe      = hlphy_probe,
		.config_init = rtl821x_config_init,
//		.soft_reset = genphy_no_soft_reset,
		.features   = PHY_GBIT_FEATURES,
		.aneg_done  = genphy_aneg_done,
		.suspend    = rtl821x_suspend,
		.resume     = rtl821x_resume,
		.set_loopback   = genphy_loopback,
		.set_wol = rtl821x_set_wol,
		.get_wol = rtl821x_get_wol,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 10, 0)
		.read_page	= rtl821x_read_page,
		.write_page	= rtl821x_write_page,
#endif
	},
	{
		.phy_id     = 0x0000011a,
		.name       = "YT8521 Gigabit Ethernet",
		.phy_id_mask    = 0x001fffff,
		.probe      = hlphy_probe,
		.config_init = yt8521x_config_init,
//		.soft_reset = genphy_no_soft_reset,
		.features   = PHY_GBIT_FEATURES,
		.aneg_done  = genphy_aneg_done,
		.suspend    = yt8521x_suspend,
		.resume     = yt8521x_resume,
		.set_loopback   = genphy_loopback,
		.set_wol = yt8521x_set_wol,
		.get_wol = yt8521x_get_wol,
	},
	{
		.phy_id     = 0xffffffff,
		.phy_id_mask    = 0xffffffff,
		.name       = "Generic PHY for HL",
		.probe      = hlphy_probe,
		.config_init    = hlphy_config_init,
		.features   = PHY_GBIT_FEATURES,
		.aneg_done  = genphy_aneg_done,
		.suspend    = hlphy_suspend,
		.resume     = genphy_resume,
		.set_loopback   = genphy_loopback,
		.set_wol = hlphy_set_wol,
		.get_wol = hlphy_get_wol,
		.match_phy_device = hlphy_match_phy_device,
	},
};
module_phy_driver(ext_phy_drvs);

static struct mdio_device_id __maybe_unused ext_phy_tbl[] = {
	{ 0x001cc916, 0x001fffff },
	{ }
};

MODULE_DEVICE_TABLE(mdio, ext_phy_tbl);

MODULE_AUTHOR("LBIN");
MODULE_DESCRIPTION("external phy driver");
MODULE_LICENSE("GPL v2");
