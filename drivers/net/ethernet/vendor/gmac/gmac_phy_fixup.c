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

#include <securec.h>
#include <linux/of.h>
#include "gmac_mdio.h"
#include "gmac_phy_fixup.h"

#ifdef CONFIG_GMAC_HAS_INTERNAL_PHY
#define HIGMAC_INTERNAL_PHY_TRIM
#endif /* CONFIG_GMAC_HAS_INTERNAL_PHY */

#ifdef HIGMAC_INTERNAL_PHY_TRIM
#define REG_LD_AM		0x3050
#define LD_AM_MASK		GENMASK(4, 0) /* 4 */
#define REG_LDO_AM		0x3051
#define LDO_AM_MASK		GENMASK(2, 0) /* 2 */
#define REG_R_TUNING		0x3052
#define R_TUNING_MASK		GENMASK(5, 0) /* 5 */
#define REG_WR_DONE		0x3053
#define REG_DEF_ATE		0x3057
#define DEF_LD_AM		0x0f
#define DEF_LDO_AM		0x7
#define DEF_R_TUNING		0x15

static inline int gmac_phy_expanded_read(struct mii_bus *bus, int phyaddr,
					   u32 reg_addr)
{
	int ret;

	gmac_mdio_write(bus, phyaddr, MII_EXPMA, reg_addr);
	ret = gmac_mdio_read(bus, phyaddr, MII_EXPMD);

	return ret;
}

static inline int gmac_phy_expanded_write(struct mii_bus *bus, int phyaddr,
					    u32 reg_addr, u16 val)
{
	int ret;

	gmac_mdio_write(bus, phyaddr, MII_EXPMA, reg_addr);
	ret = gmac_mdio_write(bus, phyaddr, MII_EXPMD, val);

	return ret;
}

void gmac_use_default_trim(struct mii_bus *bus, int phyaddr)
{
	unsigned short v;
	int timeout = 3; /* 3 */

	pr_info("No OTP data, festa PHY use default ATE parameters!\n");

	do {
		msleep(250); /* 250:Function arguments */
		v = gmac_phy_expanded_read(bus, phyaddr, REG_DEF_ATE);
		v &= BIT(0);
	} while (!v && --timeout);
	WARN(!timeout, "festa PHY 0x3057 wait bit0 timeout!\n");

	mdelay(5); /* 5:Function arguments */
}

void gmac_internal_fephy_trim(struct mii_bus *bus, int phyaddr,
				u32 trim_params)
{
	unsigned short ld_amptlitude;
	unsigned short ldo_amptlitude;
	unsigned short r_tuning_val;
	unsigned short v;
	int timeout = 3000; /* 3000 */

	ld_amptlitude = DEF_LD_AM;
	ldo_amptlitude = DEF_LDO_AM;
	r_tuning_val = DEF_R_TUNING;

	if (!trim_params) {
		gmac_use_default_trim(bus, phyaddr);
		return;
	}

	ld_amptlitude = trim_params & LD_AM_MASK;
	ldo_amptlitude = (trim_params >> 8) & LDO_AM_MASK; /* 8:right shift value */
	r_tuning_val = (trim_params >> 16) & R_TUNING_MASK; /* 16:right shift value */

	v = gmac_phy_expanded_read(bus, phyaddr, REG_LD_AM);
	v = (v & ~LD_AM_MASK) | (ld_amptlitude & LD_AM_MASK);
	gmac_phy_expanded_write(bus, phyaddr, REG_LD_AM, v);

	v = gmac_phy_expanded_read(bus, phyaddr, REG_LDO_AM);
	v = (v & ~LDO_AM_MASK) | (ldo_amptlitude & LDO_AM_MASK);
	gmac_phy_expanded_write(bus, phyaddr, REG_LDO_AM, v);

	v = gmac_phy_expanded_read(bus, phyaddr, REG_R_TUNING);
	v = (v & ~R_TUNING_MASK) | (r_tuning_val & R_TUNING_MASK);
	gmac_phy_expanded_write(bus, phyaddr, REG_R_TUNING, v);

	v = gmac_phy_expanded_read(bus, phyaddr, REG_WR_DONE);
	WARN(v & BIT(1), "festa PHY 0x3053 bit1 CFG_ACK value: 1\n");
	v = v | BIT(0);
	gmac_phy_expanded_write(bus, phyaddr, REG_WR_DONE, v);

	do {
		usleep_range(100, 150); /* 100,150:function arguments */
		v = gmac_phy_expanded_read(bus, phyaddr, REG_WR_DONE);
		v &= BIT(1);
	} while (!v && --timeout);
	WARN(!timeout, "festa PHY 0x3053 wait bit1 CFG_ACK timeout!\n");

	mdelay(5); /* 5:function arguments */

	pr_info("FEPHY:addr=%d, la_am=0x%x, ldo_am=0x%x, r_tuning=0x%x\n",
	    phyaddr,
	    gmac_phy_expanded_read(bus, phyaddr, REG_LD_AM),
	    gmac_phy_expanded_read(bus, phyaddr, REG_LDO_AM),
	    gmac_phy_expanded_read(bus, phyaddr, REG_R_TUNING));
}
#else
void gmac_internal_fephy_trim(struct mii_bus *bus, int phyaddr,
				u32 trim_params)
{
}
#endif /* HIGMAC_INTERNAL_PHY_TRIM */


static int gmac_phy_mmd_read(struct phy_device *phy_dev, u32 mmd_device, u32 regnum)
{
	phy_write(phy_dev, MACR, mmd_device); /* function = 00 address */
	phy_write(phy_dev, MAADR, regnum);
	phy_write(phy_dev, MACR, 0x4000 | mmd_device); /* function = 01 data */

	return phy_read(phy_dev, MAADR);
}

static int gmac_phy_mmd_write(struct phy_device *phy_dev, u32 mmd_device, u32 regnum, u16 val)
{
	phy_write(phy_dev, MACR, mmd_device); /* function = 00 address */
	phy_write(phy_dev, MAADR, regnum);
	phy_write(phy_dev, MACR, 0x4000 | mmd_device); /* function = 01 data */

	return phy_write(phy_dev, MAADR, val);
}

static int ksz8051mnl_phy_fix(struct phy_device *phy_dev)
{
	u32 v;
	int ret;

	if (phy_dev->interface != PHY_INTERFACE_MODE_RMII)
		return 0;

	ret = phy_read(phy_dev, 0x1F);
	if (ret < 0)
		return ret;
	v = ret;
	v |= (1 << 7); /* set bit 7, phy RMII 50MHz clk; */
	phy_write(phy_dev, 0x1F, v);

	ret = phy_read(phy_dev, 0x16);
	if (ret < 0)
		return ret;
	v = ret;
	v |= (1 << 1); /* set phy RMII override; */
	phy_write(phy_dev, 0x16, v);

	return 0;
}

static int ksz8081rnb_phy_fix(struct phy_device *phy_dev)
{
	u32 v;
	int ret;

	if (phy_dev->interface != PHY_INTERFACE_MODE_RMII)
		return 0;

	ret = phy_read(phy_dev, 0x1F);
	if (ret < 0)
		return ret;
	v = ret;
	v |= (1 << 7); /* set bit 7, phy RMII 50MHz clk; */
	phy_write(phy_dev, 0x1F, v);

	return 0;
}

static int unknown_phy_fix(struct phy_device *phy_dev)
{
	u32 v;
	int ret;

	if (phy_dev->interface != PHY_INTERFACE_MODE_RMII)
		return 0;

	ret = phy_read(phy_dev, 0x1F);
	if (ret < 0)
		return ret;
	v = ret;
	v |= (1 << 7); /* set bit 7, phy RMII 50MHz clk; */
	phy_write(phy_dev, 0x1F, v);

	return 0;
}

static int ksz9031rnx_phy_fix(struct phy_device *phy_dev)
{
	u32 v;

	/* RX_CLK Pad Skew: 1_1101(+0.84) */
	v = (u32)gmac_phy_mmd_read(phy_dev, 0x2, 0x8);
	v = (v & ~0x1F) | 0x1D;
	gmac_phy_mmd_write(phy_dev, 0x2, 0x8, v);

	return 0;
}

static int at803x_phy_debug_read(struct phy_device *phy_dev, u32 reg_addr)
{
	int ret;

	phy_write(phy_dev, MII_ATH_DEBUG_ADDR, reg_addr);
	ret = phy_read(phy_dev, MII_ATH_DEBUG_DATA);

	return ret;
}

static int at803x_phy_debug_write(struct phy_device *phy_dev, u32 reg_addr, u16 val)
{
	int ret;

	phy_write(phy_dev, MII_ATH_DEBUG_ADDR, reg_addr);
	ret = phy_write(phy_dev, MII_ATH_DEBUG_DATA, val);

	return ret;
}

static int at803x_phy_fix(struct phy_device *phy_dev)
{
	/* PHY-AR8035 */
	u16 tx_delay;
	int ret;

	/* enable rgmii tx clock delay */
	tx_delay = (u16)at803x_phy_debug_read(phy_dev, 0x05);
	tx_delay |= BIT(8); /* bit8 */
	ret = at803x_phy_debug_write(phy_dev, 0x05, tx_delay);

	return ret;
}

static int rtl8211e_phy_fix(struct phy_device *phy_dev)
{
	u32 v;
	int ret;

	/* select Extension page */
	phy_write(phy_dev, 0x1f, 0x7);
	/* switch ExtPage 164 */
	phy_write(phy_dev, 0x1e, 0xa4);

	/* config RGMII rx pin io driver max */
	ret = phy_read(phy_dev, 0x1c);
	if (ret < 0)
		return ret;
	v = ret;
	v = (v & 0xff03) | 0xfc;
	phy_write(phy_dev, 0x1c, v);

	/* select to page 0 */
	phy_write(phy_dev, 0x1f, 0);

	return 0;
}

#define RTL8211F_PAGE_SELECT	0x1f
#define RTL8211F_TX_DELAY	BIT(8)
static int rtl8211f_phy_fix(struct phy_device *phy_dev)
{
	u16 reg;
	int val;

	printk("%s in\n", __func__);
	/*switch to extension page 0xd04*/
	phy_write(phy_dev, 31, 0xd04);
	/*set led1(yellow) act*/
	/*set led2(green) link*/
	val = 0xc160;
	phy_write(phy_dev, 16, val);
	val = 0x0;
	phy_write(phy_dev, 17, val);
	phy_write(phy_dev, 31, 0x00);

	if (phy_dev->interface != PHY_INTERFACE_MODE_RGMII)
		return 0;

	/* enable TXDLY */
	phy_write(phy_dev, RTL8211F_PAGE_SELECT, 0xd08);
	reg = (u16)phy_read(phy_dev, 0x11);
	reg |= RTL8211F_TX_DELAY;
	phy_write(phy_dev, 0x11, reg);
	/* restore to default page 0 */
	phy_write(phy_dev, RTL8211F_PAGE_SELECT, 0x0);

	return 0;
}

static int general_phy_fixup(struct phy_device *phy_dev)
{
	struct net_device *netdev = phy_dev->attached_dev;
	struct gmac_netdev_local *priv;
	int i, j;
	struct gmac_phy_fixup_entry *entry;

	if (netdev == NULL)
		return 0;
	priv = netdev_priv(netdev);

	printk("phy_fixup_id:0x%x\n", phy_dev->phy_id);
	for (i = 0; i < priv->phy_fixup_phycnt; i++) {
		if (phy_dev->phy_id != priv->phy_fixup_id[i])
			continue;

		entry = priv->phy_fixup_entry[i];
		printk("phy_fixup_entry_cnt:0x%x\n", priv->phy_fixup_entry_cnt[i]);
		for (j = 0; j < priv->phy_fixup_entry_cnt[i]; j++) {
			phy_write(phy_dev, entry[j].reg, entry[j].val);
			if (entry[j].delay != 0) {
				msleep(entry[j].delay);
			}
		}
	}
	return 0;
}

void gmac_phy_register_fixups(struct gmac_netdev_local *priv)
{
	int ret, i;
	char phy_fixup_name[PHY_FIXUP_NAME_SIZE];
	struct device_node *np = priv->phy_node;

	phy_register_fixup_for_uid(PHY_ID_UNKNOWN, DEFAULT_PHY_MASK, unknown_phy_fix);
	phy_register_fixup_for_uid(PHY_ID_KSZ8051MNL, DEFAULT_PHY_MASK, ksz8051mnl_phy_fix);
	phy_register_fixup_for_uid(PHY_ID_KSZ8081RNB, DEFAULT_PHY_MASK, ksz8081rnb_phy_fix);
	phy_register_fixup_for_uid(PHY_ID_KSZ9031RNX, DEFAULT_PHY_MASK, ksz9031rnx_phy_fix);
	phy_register_fixup_for_uid(ATH8035_PHY_ID, ATH_PHY_ID_MASK, at803x_phy_fix);
	phy_register_fixup_for_uid(REALTEK_PHY_ID_8211E, REALTEK_PHY_MASK, rtl8211e_phy_fix);
	phy_register_fixup_for_uid(PHY_ID_RTL8211F, PHY_ID_MASK_RTL8211F, rtl8211f_phy_fix);

	ret = of_property_count_u32_elems(np, PHY_FIXUP_ID_STR);
	if (ret < 0) {
		return;
	}
	priv->phy_fixup_phycnt = (unsigned int)(ret > MAX_FIXUP_PHY_CNT ? MAX_FIXUP_PHY_CNT : ret);

	ret = of_property_read_u32_array(np, PHY_FIXUP_ID_STR, (u32 *)priv->phy_fixup_id, priv->phy_fixup_phycnt);
	if (ret < 0) {
		printk("gmac: of_property_read_u32_array %s fail!\n",  PHY_FIXUP_ID_STR);
		priv->phy_fixup_phycnt = 0;
		return;
	}

	for (i = 0; i < priv->phy_fixup_phycnt; i++) {
		ret = snprintf_s(phy_fixup_name, PHY_FIXUP_NAME_SIZE, PHY_FIXUP_NAME_SIZE - 1, "phy_fixup%d", i);
		if (ret == -1) {
			printk("gmac: snprintf_s fail!\n");
			break;
		}

		ret = of_property_count_u16_elems(np, phy_fixup_name);
		if (ret < 0) {
			printk("gmac: of_property_count_u16_elems %s fail!\n", phy_fixup_name);
			break;
		}

		priv->phy_fixup_entry_cnt[i] = (unsigned int)(ret > MAX_FIXUP_ENTRY_ARR_SIZE ? MAX_FIXUP_ENTRY_ARR_SIZE : ret);

		ret = of_property_read_u16_array(np, phy_fixup_name, (u16 *)priv->phy_fixup_entry[i], priv->phy_fixup_entry_cnt[i]);
		if (ret < 0) {
			printk("gmac: of_property_read_u16_array %s fail!\n", phy_fixup_name);
			break;
		}
		priv->phy_fixup_entry_cnt[i] /= sizeof(struct gmac_phy_fixup_entry) / sizeof(u16);
		phy_register_fixup_for_uid(priv->phy_fixup_id[i], ANY_PHY_ID_MASK, general_phy_fixup);
	}

	priv->phy_fixup_phycnt = i;
}

void gmac_phy_unregister_fixups(struct gmac_netdev_local *priv)
{
	int i;

	phy_unregister_fixup_for_uid(PHY_ID_UNKNOWN, DEFAULT_PHY_MASK);
	phy_unregister_fixup_for_uid(PHY_ID_KSZ8051MNL, DEFAULT_PHY_MASK);
	phy_unregister_fixup_for_uid(PHY_ID_KSZ8081RNB, DEFAULT_PHY_MASK);
	phy_unregister_fixup_for_uid(PHY_ID_KSZ9031RNX, DEFAULT_PHY_MASK);
	phy_unregister_fixup_for_uid(ATH8035_PHY_ID, ATH_PHY_ID_MASK);
	phy_unregister_fixup_for_uid(REALTEK_PHY_ID_8211E, REALTEK_PHY_MASK);
	phy_unregister_fixup_for_uid(PHY_ID_RTL8211F, PHY_ID_MASK_RTL8211F);

	for (i = 0; i < priv->phy_fixup_phycnt; i++) {
		if (priv->phy_fixup_id[i] != 0) {
			phy_unregister_fixup_for_uid(priv->phy_fixup_id[i], ANY_PHY_ID_MASK);
		}
	}
}
