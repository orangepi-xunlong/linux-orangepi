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
#include <linux/version.h>
#include <linux/ethtool.h>

#include "gmac.h"
#include "gmac_pm.h"
#include "gmac_ethtool_ops.h"

static const char gmac_gstrings[][ETH_GSTRING_LEN] = {
	"RX OK Bytes Count",
	"RX Bad Bytes Count",
	"RX Unicast Frames",
	"RX Multicast Frames",
	"RX Broadcast Frames",
	"RX 64 Byte Frames",
	"RX 65 - 127 Byte Frames",
	"RX 128 - 255 Byte Frames",
	"RX 256 - 511 Bytes Frames",
	"RX 512 - 1023 Byte Frames",
	"RX 1024 - 1518 Byte Frames",
	"RX Greater 1518 Byte Frames",
	"RX FCS Errors",
	"RX Tagged Frames",
	"RX Data Errors",
	"RX Alignment Errors",
	"RX Too Long Errors",
	"RX Jabber Errors",
	"RX Pause Frames",
	"RX Unknown Pause Frames",
	"RX Very Long Errors",
	"RX Runt Errors",
	"RX Short Errors",
	"TX OK Bytes Count",
	"TX Bad Bytes Count",
	"TX Unicast Frames",
	"TX Multicast Frames",
	"TX Broadcast Frames",
	"TX 64 Byte Frames",
	"TX 65 - 127 Byte Frames",
	"TX 128 - 255 Byte Frames",
	"TX 256 - 511 Bytes Frames",
	"TX 512 - 1023 Byte Frames",
	"TX 1024 - 1518 Byte Frames",
	"TX Greater 1518 Byte Frames",
	"TX Underun Errors",
	"TX Tagged Frames",
	"TX FCS Errors",
	"TX Pause Frames",
	"Interrupt0 Count",
	"Interrupt1 Count",
	"Interrupt2 Count",
	"Interrupt3 Count",
};

static void gmac_get_drvinfo(struct net_device *net_dev, struct ethtool_drvinfo *info)
{
	if (info == NULL)
		return;
	if (strncpy_s(info->driver, sizeof(info->driver), "gmac driver", sizeof(info->driver)))
		printk("strncpy_s  err : %s %d.\n", __func__, __LINE__);
	if (strncpy_s(info->version, sizeof(info->version), "gmac v200", sizeof(info->version)))
		printk("strncpy_s  err : %s %d.\n", __func__, __LINE__);
	if (strncpy_s(info->bus_info, sizeof(info->bus_info), "platform", sizeof(info->bus_info)))
		printk("strncpy_s  err : %s %d.\n", __func__, __LINE__);
}

static unsigned int gmac_get_link(struct net_device *net_dev)
{
	struct gmac_netdev_local *ld = netdev_priv(net_dev);

	return ld->phy->link ? GMAC_LINKED : 0;
}

static void gmac_get_mac_wol(struct net_device *dev, struct ethtool_wolinfo *wol)
{
	wol->supported = WAKE_UCAST | WAKE_MAGIC;
	wol->wolopts = 0;
}

static void gmac_get_wol(struct net_device *dev, struct ethtool_wolinfo *wol)
{
	wol->supported = 0;
	wol->wolopts = 0;
	if (dev->phydev)
		phy_ethtool_get_wol(dev->phydev, wol);

	if (!wol->supported)
		gmac_get_mac_wol(dev, wol);
}

static int gmac_set_mac_wol(struct net_device *dev, const struct ethtool_wolinfo *wol)
{
	struct gmac_netdev_local *priv = netdev_priv(dev);

	struct pm_config mac_pm_config = { 0 };

	mac_pm_config.index = (unsigned int)priv->index;
	if (wol->wolopts & WAKE_UCAST)
		mac_pm_config.uc_pkts_enable = 1;

	if (wol->wolopts & WAKE_MAGIC)
		mac_pm_config.magic_pkts_enable = 1;

	pmt_config(dev, &mac_pm_config);
	priv->mac_wol_enable = true;

	return 0;
}

static int gmac_set_wol(struct net_device *dev, struct ethtool_wolinfo *wol)
{
	struct gmac_netdev_local *priv = netdev_priv(dev);
	int err = 0;

	if (dev->phydev) {
		err = phy_ethtool_set_wol(dev->phydev, wol);
		if (!err) {
			if (wol->wolopts) {
				priv->phy_wol_enable = true;
			} else {
				priv->phy_wol_enable = false;
			}
		}
	}

	err = gmac_set_mac_wol(dev, wol);
	if (!err)
		device_set_wakeup_enable(priv->dev, true);

	return err;
}

static void gmac_get_pauseparam(struct net_device *net_dev, struct ethtool_pauseparam *pause)
{
	struct gmac_netdev_local *ld = NULL;
	if (net_dev == NULL || pause == NULL)
		return;
	ld = netdev_priv(net_dev);

	pause->rx_pause = 0;
	pause->tx_pause = 0;
	pause->autoneg = ld->phy->autoneg;

	if (ld->phy->pause && (ld->flow_ctrl & FLOW_RX))
		pause->rx_pause = 1;
	if (ld->phy->pause && (ld->flow_ctrl & FLOW_TX))
		pause->tx_pause = 1;
}

static int gmac_set_pauseparam(struct net_device *net_dev, struct ethtool_pauseparam *pause)
{
	struct gmac_netdev_local *ld = netdev_priv(net_dev);
	struct phy_device *phy = ld->phy;
	unsigned int new_pause = FLOW_OFF;

	if (pause == NULL)
		return -ENOMEM;

	if (pause->rx_pause)
		new_pause |= FLOW_RX;
	if (pause->tx_pause)
		new_pause |= FLOW_TX;

	if (new_pause != ld->flow_ctrl)
		ld->flow_ctrl = new_pause;

	gmac_set_flow_ctrl_state(ld, phy->pause);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 4, 0)
	linkmode_clear_bit(ETHTOOL_LINK_MODE_Pause_BIT, phy->advertising);
	if (ld->flow_ctrl)
		linkmode_set_bit(ETHTOOL_LINK_MODE_Pause_BIT, phy->advertising);
#else
	phy->supported |= ADVERTISED_Pause;
	if (ld->flow_ctrl)
		phy->advertising |= ADVERTISED_Pause;
#endif

	if (phy->autoneg) {
		if (netif_running(net_dev))
			return phy_start_aneg(phy);
	}

	return 0;
}

static u32 gmac_ethtool_getmsglevel(struct net_device *ndev)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	return priv->msg_enable;
}

static void gmac_ethtool_setmsglevel(struct net_device *ndev, u32 level)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	priv->msg_enable = level;
}

static u32 gmac_get_rxfh_key_size(struct net_device *ndev)
{
	return RSS_HASH_KEY_SIZE;
}

static u32 gmac_get_rxfh_indir_size(struct net_device *ndev)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	return priv->rss_info.ind_tbl_size;
}

static int gmac_wait_rss_ready(struct gmac_netdev_local const *priv)
{
	void __iomem *base = priv->gmac_iobase;
	int i;
	const int timeout = 10000;

	for (i = 0; !(readl(base + RSS_IND_TBL) & BIT_IND_TBL_READY); i++) {
		if (i == timeout) {
			netdev_err(priv->netdev, "wait rss ready timeout!\n");
			return -ETIMEDOUT;
		}
		usleep_range(10, 20); /* wait 10~20us */
	}

	return 0;
}

static void gmac_config_rss(struct gmac_netdev_local *priv)
{
	struct gmac_rss_info *rss = NULL;
	u32 rss_val;
	unsigned int i;
	if (priv == NULL)
		return;
	rss = &priv->rss_info;
	for (i = 0; i < rss->ind_tbl_size; i++) {
		if (gmac_wait_rss_ready(priv) != 0)
			break;
		rss_val = BIT_IND_TLB_WR | (rss->ind_tbl[i] << 8) | i; /* shift 8 */
		writel(rss_val, priv->gmac_iobase + RSS_IND_TBL);
	}
}

static void gmac_get_rss(struct gmac_netdev_local *priv)
{
	struct gmac_rss_info *rss = NULL;
	u32 rss_val;
	int i;
	if (priv == NULL)
		return;
	rss = &priv->rss_info;
	for (i = 0; i < rss->ind_tbl_size; i++) {
		if (gmac_wait_rss_ready(priv) != 0)
			break;
		writel(i, priv->gmac_iobase + RSS_IND_TBL);
		if (gmac_wait_rss_ready(priv) != 0)
			break;
		rss_val = readl(priv->gmac_iobase + RSS_IND_TBL);
		rss->ind_tbl[i] = (rss_val >> 10) & 0x3; /* right shift 10 */
	}
}

static int gmac_get_rxfh(struct net_device *ndev, u32 *indir, u8 *hkey, u8 *hfunc)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);
	struct gmac_rss_info *rss = &priv->rss_info;

	if (hfunc != NULL)
		*hfunc = ETH_RSS_HASH_TOP;

	if (hkey != NULL) {
		if (memcpy_s(hkey, RSS_HASH_KEY_SIZE, rss->key, RSS_HASH_KEY_SIZE) < 0) {
			printk("memcpy_s  err : %s %d.\n", __func__, __LINE__);
		}
	}

	gmac_get_rss(priv);
	if (indir != NULL) {
		int i;

		for (i = 0; i < rss->ind_tbl_size; i++)
			indir[i] = rss->ind_tbl[i];
	}

	return 0;
}

static int gmac_set_rxfh(struct net_device *ndev, const u32 *indir, const u8 *hkey, const u8 hfunc)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);
	struct gmac_rss_info *rss = &priv->rss_info;

	if (hfunc != ETH_RSS_HASH_NO_CHANGE && hfunc != ETH_RSS_HASH_TOP)
		return -EOPNOTSUPP;

	if (indir != NULL) {
		int i;

		for (i = 0; i < rss->ind_tbl_size; i++)
			rss->ind_tbl[i] = indir[i];
	}

	if (hkey != NULL) {
		if (memcpy_s(rss->key, RSS_HASH_KEY_SIZE, hkey, RSS_HASH_KEY_SIZE) < 0)
			printk("memcpy_s  err : %s %d.\n", __func__, __LINE__);
		gmac_set_rss_key(priv);
	}

	gmac_config_rss(priv);

	return 0;
}

static void gmac_get_rss_hash(struct ethtool_rxnfc *info, u32 hash_cfg,
			      u32 l3_hash_en, u32 l4_hash_en, u32 vlan_hash_en)
{
	if (hash_cfg & l3_hash_en)
		info->data |= RXH_IP_SRC | RXH_IP_DST;
	if (hash_cfg & l4_hash_en)
		info->data |= RXH_L4_B_0_1 | RXH_L4_B_2_3;
	if (hash_cfg & vlan_hash_en)
		info->data |= RXH_VLAN;
}

static int gmac_get_rss_hash_opts(struct gmac_netdev_local const *priv, struct ethtool_rxnfc *info)
{
	u32 hash_cfg = priv->rss_info.hash_cfg;

	info->data = 0;

	switch (info->flow_type) {
	case TCP_V4_FLOW:
		gmac_get_rss_hash(info, hash_cfg, TCPV4_L3_HASH_EN, TCPV4_L4_HASH_EN, TCPV4_VLAN_HASH_EN);
		break;
	case TCP_V6_FLOW:
		gmac_get_rss_hash(info, hash_cfg, TCPV6_L3_HASH_EN, TCPV6_L4_HASH_EN, TCPV6_VLAN_HASH_EN);
		break;
	case UDP_V4_FLOW:
		gmac_get_rss_hash(info, hash_cfg, UDPV4_L3_HASH_EN, UDPV4_L4_HASH_EN, UDPV4_VLAN_HASH_EN);
		break;
	case UDP_V6_FLOW:
		gmac_get_rss_hash(info, hash_cfg, UDPV6_L3_HASH_EN, UDPV6_L4_HASH_EN, UDPV6_VLAN_HASH_EN);
		break;
	case IPV4_FLOW:
		gmac_get_rss_hash(info, hash_cfg, IPV4_L3_HASH_EN, 0, IPV4_VLAN_HASH_EN);
		break;
	case IPV6_FLOW:
		gmac_get_rss_hash(info, hash_cfg, IPV6_L3_HASH_EN, 0, IPV6_VLAN_HASH_EN);
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int gmac_get_rxnfc(struct net_device *ndev, struct ethtool_rxnfc *info, u32 *rules)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);
	int ret = -EOPNOTSUPP;
	if (info == NULL)
		return -EINVAL;
	switch (info->cmd) {
	case ETHTOOL_GRXRINGS:
		info->data = priv->num_rxqs;
		ret = 0;
		break;
	case ETHTOOL_GRXFH:
		return gmac_get_rss_hash_opts(priv, info);
	default:
		break;
	}
	return ret;
}

static int gmac_set_tcp_udp_hash_cfg(struct ethtool_rxnfc const *info, u32 *hash_cfg, u32 l4_mask, u32 vlan_mask)
{
	switch (info->data & (RXH_L4_B_0_1 | RXH_L4_B_2_3)) {
	case 0: // all bits is 0
		*hash_cfg &= ~l4_mask;
		break;
	case (RXH_L4_B_0_1 | RXH_L4_B_2_3):
		*hash_cfg |= l4_mask;
		break;
	default:
		return -EINVAL;
	}
	if (info->data & RXH_VLAN)
		*hash_cfg |= vlan_mask;
	else
		*hash_cfg &= ~vlan_mask;
	return 0;
}

static int gmac_ip_hash_cfg(struct ethtool_rxnfc const *info, u32 *hash_cfg, u32 vlan_mask)
{
	if (info->data & (RXH_L4_B_0_1 | RXH_L4_B_2_3))
		return -EINVAL;
	if (info->data & RXH_VLAN)
		*hash_cfg |= vlan_mask;
	else
		*hash_cfg &= ~vlan_mask;
	return 0;
}

static int gmac_set_rss_hash_opts(struct gmac_netdev_local *priv, struct ethtool_rxnfc const *info)
{
	u32 hash_cfg;
	if (priv == NULL || priv->netdev == NULL)
		return -EINVAL;
	hash_cfg = priv->rss_info.hash_cfg;
	netdev_info(priv->netdev, "Set RSS flow type = %d, data = %lld\n",
		    info->flow_type, info->data);

	if (!(info->data & RXH_IP_SRC) || !(info->data & RXH_IP_DST))
		return -EINVAL;

	switch (info->flow_type) {
	case TCP_V4_FLOW:
		if (gmac_set_tcp_udp_hash_cfg(info, &hash_cfg, TCPV4_L4_HASH_EN, TCPV4_VLAN_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	case TCP_V6_FLOW:
		if (gmac_set_tcp_udp_hash_cfg(info, &hash_cfg, TCPV6_L4_HASH_EN, TCPV6_VLAN_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	case UDP_V4_FLOW:
		if (gmac_set_tcp_udp_hash_cfg(info, &hash_cfg, UDPV4_L4_HASH_EN, UDPV4_L4_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	case UDP_V6_FLOW:
		if (gmac_set_tcp_udp_hash_cfg(info, &hash_cfg, UDPV6_L4_HASH_EN, UDPV6_L4_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	case IPV4_FLOW:
		if (gmac_ip_hash_cfg(info, &hash_cfg, IPV4_VLAN_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	case IPV6_FLOW:
		if (gmac_ip_hash_cfg(info, &hash_cfg, IPV6_VLAN_HASH_EN) == -EINVAL)
			return -EINVAL;
		break;
	default:
		return -EINVAL;
	}

	priv->rss_info.hash_cfg = hash_cfg;
	gmac_config_hash_policy(priv);

	return 0;
}

static int gmac_set_rxnfc(struct net_device *ndev, struct ethtool_rxnfc *info)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);
	if (info == NULL)
		return -EINVAL;
	switch (info->cmd) {
	case ETHTOOL_SRXFH:
		return gmac_set_rss_hash_opts(priv, info);
	default:
		break;
	}
	return -EOPNOTSUPP;
}

static int gmac_get_sset_count(struct net_device *ndev, int sset)
{
	if (sset == ETH_SS_STATS)
		return ARRAY_SIZE(gmac_gstrings);

	return -EOPNOTSUPP;
}

static void gmac_get_strings(struct net_device *ndev, u32 stringset, u8 *data)
{
	u32 strlen = sizeof(gmac_gstrings);

	if (stringset == ETH_SS_STATS)
		memcpy_s(data, strlen, gmac_gstrings, strlen);
}

static void gmac_update_statistics(struct gmac_netdev_local *priv)
{
	u32 reg, i, queue, cpu;
	u64 count;

	for (i = 0, reg = RX_OCTETS_OK_CNT; reg <= RX_SHORT_ERR_CNT; reg += WORD_TO_BYTE, i++) {
		priv->statistics[i] += readl(priv->gmac_iobase + reg);
	}

	for (reg = OCTETS_TRANSMITTED_OK; reg <= TX_PKTS_1519TOMAXOCTETS; reg += WORD_TO_BYTE, i++) {
		priv->statistics[i] += readl(priv->gmac_iobase + reg);
	}

	for (reg = TX_UNDERRUN; reg <= TX_PAUSE_FRAMES; reg += WORD_TO_BYTE, i++) {
		priv->statistics[i] += readl(priv->gmac_iobase + reg);
	}

	for (queue = 0; queue < RSS_NUM_RXQS; queue++, i++) {
		count = 0;
		for_each_online_cpu(cpu)
			count += kstat_irqs_cpu(priv->irq[queue], cpu);
		priv->statistics[i] = count;
	}
}

static void gmac_get_ethtool_stats(struct net_device *ndev, struct ethtool_stats *stats, u64 *data)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	if (stats->n_stats > ARRAY_SIZE(priv->statistics)) {
		netdev_err(ndev, "Get ethtool stats failed, stats->n_stats invalid.\n");
		return;
	}

	gmac_update_statistics(priv);

	memcpy_s(data, sizeof(u64) * stats->n_stats, priv->statistics, sizeof(u64) * stats->n_stats);
}

static int gmac_get_coalesce(struct net_device *ndev, struct ethtool_coalesce *cmd,
		struct kernel_ethtool_coalesce *cqe_cmd, struct netlink_ext_ack *ext_ack)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	cmd->rx_coalesce_usecs = gmac_timeout_reg_to_usec(priv->coalesce.rx_timeout);
	cmd->tx_coalesce_usecs = gmac_timeout_reg_to_usec(priv->coalesce.tx_timeout);
	cmd->rx_max_coalesced_frames = priv->coalesce.rx_frames;
	cmd->tx_max_coalesced_frames = priv->coalesce.tx_frames;

	return 0;
}

static bool gmac_check_coalesce_param(struct gmac_netdev_local *priv, struct ethtool_coalesce *cmd)
{
	struct net_device *ndev = priv->netdev;

	if (gmac_timeout_usec_to_reg(cmd->rx_coalesce_usecs) > MAX_IN_QUQUE_TIMEOUT_TH) {
		netdev_err(ndev, "rx-usecs range is 1 ~ %d\n", gmac_timeout_reg_to_usec(MAX_IN_QUQUE_TIMEOUT_TH));
		return false;
	}

	if (gmac_timeout_usec_to_reg(cmd->tx_coalesce_usecs) > MAX_IN_QUQUE_TIMEOUT_TH) {
		netdev_err(ndev, "tx-usecs range is 1 ~ %d\n", gmac_timeout_reg_to_usec(MAX_IN_QUQUE_TIMEOUT_TH));
		return false;
	}

	if ((cmd->rx_max_coalesced_frames == 0) || (cmd->rx_max_coalesced_frames > MAX_IN_QUEUE_TH)) {
		netdev_err(ndev, "rx-frames range is 1 ~ %d\n", MAX_IN_QUEUE_TH);
		return false;
	}

	if ((cmd->tx_max_coalesced_frames == 0) || (cmd->tx_max_coalesced_frames > MAX_IN_QUEUE_TH)) {
		netdev_err(ndev, "tx-frames range is 1 ~ %d\n", MAX_IN_QUEUE_TH);
		return false;
	}

	return true;
}

static int gmac_set_coalesce(struct net_device *ndev, struct ethtool_coalesce *cmd,
		struct kernel_ethtool_coalesce *cqe_cmd, struct netlink_ext_ack *ext_ack)
{
	struct gmac_netdev_local *priv = netdev_priv(ndev);

	if (!gmac_check_coalesce_param(priv, cmd))
		return -EINVAL;

	priv->coalesce.rx_timeout = gmac_timeout_usec_to_reg(cmd->rx_coalesce_usecs);
	priv->coalesce.tx_timeout = gmac_timeout_usec_to_reg(cmd->tx_coalesce_usecs);
	priv->coalesce.rx_frames = cmd->rx_max_coalesced_frames;
	priv->coalesce.tx_frames = cmd->tx_max_coalesced_frames;

	gmac_set_rxbq_enqueue_timeout_thres(priv, priv->coalesce.rx_timeout);
	gmac_set_txrq_enqueue_timeout_thres(priv, priv->coalesce.tx_timeout);
	gmac_set_rxbq_enqueue_thres(priv, priv->coalesce.rx_frames);
	gmac_set_txrq_enqueue_thres(priv, priv->coalesce.tx_frames);

	return 0;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 10, 0)
#define GMAC_ETHTOOL_COALESCE   (ETHTOOL_COALESCE_USECS | ETHTOOL_COALESCE_MAX_FRAMES)
static const struct ethtool_ops eth_ethtools_ops = {
	.supported_coalesce_params = GMAC_ETHTOOL_COALESCE,
#else
static const struct ethtool_ops eth_ethtools_ops = {
#endif
	.get_drvinfo = gmac_get_drvinfo,
	.get_link = gmac_get_link,
	.get_wol = gmac_get_wol,
	.set_wol = gmac_set_wol,
	.get_pauseparam = gmac_get_pauseparam,
	.set_pauseparam = gmac_set_pauseparam,
	.get_msglevel = gmac_ethtool_getmsglevel,
	.set_msglevel = gmac_ethtool_setmsglevel,
	.get_rxfh_key_size = gmac_get_rxfh_key_size,
	.get_rxfh_indir_size = gmac_get_rxfh_indir_size,
	.get_rxfh = gmac_get_rxfh,
	.set_rxfh = gmac_set_rxfh,
	.get_rxnfc = gmac_get_rxnfc,
	.set_rxnfc = gmac_set_rxnfc,
	.get_link_ksettings = phy_ethtool_get_link_ksettings,
	.set_link_ksettings = phy_ethtool_set_link_ksettings,
	.get_sset_count = gmac_get_sset_count,
	.get_strings = gmac_get_strings,
	.get_ethtool_stats = gmac_get_ethtool_stats,
	.get_coalesce = gmac_get_coalesce,
	.set_coalesce = gmac_set_coalesce,
};

void gmac_set_ethtool_ops(struct net_device *ndev)
{
	ndev->ethtool_ops = &eth_ethtools_ops;
}
