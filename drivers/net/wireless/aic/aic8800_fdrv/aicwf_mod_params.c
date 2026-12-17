// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Set driver configuration defaults
 *
 */
#include <linux/rtnetlink.h>

#include "hal_desc.h"
#include "aicwf_defs.h"
#include "aicwf_main.h"
#include "aicwf_tx.h"

#define COMMON_PARAM(name, default) .name = default,
#define FULLMAC_PARAM(name, default) .name = default,

struct aicwf_mod_params aicwf_mod_params = {
	/* common parameters */
	COMMON_PARAM(ht_on, true)
	COMMON_PARAM(vht_on, true)
	COMMON_PARAM(he_on, true)
	COMMON_PARAM(mcs_map, IEEE80211_VHT_MCS_SUPPORT_0_9)
	COMMON_PARAM(he_mcs_map, IEEE80211_HE_MCS_SUPPORT_0_11)
	COMMON_PARAM(he_ul_on, false)
	COMMON_PARAM(ldpc_on, true)
	COMMON_PARAM(stbc_on, true)
	COMMON_PARAM(gf_rx_on, false)
	COMMON_PARAM(uapsd_timeout, 300)
	COMMON_PARAM(sgi, true)
	COMMON_PARAM(sgi80, false)
	COMMON_PARAM(use_2040, 1)
	COMMON_PARAM(nss, 1)
	COMMON_PARAM(amsdu_rx_max, 2)
	COMMON_PARAM(bfmee, true)
	COMMON_PARAM(murx, true)
	COMMON_PARAM(mutx, true)
	COMMON_PARAM(use_80, false)
	COMMON_PARAM(roc_dur_max, 500)
	COMMON_PARAM(listen_itv, 0)
	COMMON_PARAM(listen_bcmc, true)
	COMMON_PARAM(lp_clk_ppm, 20)
	COMMON_PARAM(ps_on, true)
	COMMON_PARAM(tx_lft, AICWF_TX_LIFETIME_MS)
	/* By default, only enable UAPSD for Voice queue (see */
	/* IEEE80211_DEFAULT_UAPSD_QUEUE comment) */
	COMMON_PARAM(uapsd_queues, IEEE80211_WMM_IE_STA_QOSINFO_AC_VO)
	COMMON_PARAM(dpsm, false)

	/* FULLMAC only parameters */
	FULLMAC_PARAM(ant_div, true)
};

static const int mcs_map_to_rate[4][3] = {
	[PHY_CHNL_BW_20][IEEE80211_VHT_MCS_SUPPORT_0_7] = 65,
	[PHY_CHNL_BW_20][IEEE80211_VHT_MCS_SUPPORT_0_8] = 78,
	[PHY_CHNL_BW_20][IEEE80211_VHT_MCS_SUPPORT_0_9] = 78,
	[PHY_CHNL_BW_40][IEEE80211_VHT_MCS_SUPPORT_0_7] = 135,
	[PHY_CHNL_BW_40][IEEE80211_VHT_MCS_SUPPORT_0_8] = 162,
	[PHY_CHNL_BW_40][IEEE80211_VHT_MCS_SUPPORT_0_9] = 180,
	[PHY_CHNL_BW_80][IEEE80211_VHT_MCS_SUPPORT_0_7] = 292,
	[PHY_CHNL_BW_80][IEEE80211_VHT_MCS_SUPPORT_0_8] = 351,
	[PHY_CHNL_BW_80][IEEE80211_VHT_MCS_SUPPORT_0_9] = 390,
	[PHY_CHNL_BW_160][IEEE80211_VHT_MCS_SUPPORT_0_7] = 585,
	[PHY_CHNL_BW_160][IEEE80211_VHT_MCS_SUPPORT_0_8] = 702,
	[PHY_CHNL_BW_160][IEEE80211_VHT_MCS_SUPPORT_0_9] = 780,
};

#define MAX_VHT_RATE(map, nss, bw) (mcs_map_to_rate[bw][map] * (nss))

static void aicwf_set_vht_capa(struct aicwf_hw *aicwf_hw, struct wiphy *wiphy)
{
	struct ieee80211_supported_band *band_5ghz =
		wiphy->bands[NL80211_BAND_5GHZ];
	struct ieee80211_supported_band *band_2ghz =
		wiphy->bands[NL80211_BAND_2GHZ];

	int i;
	int nss = aicwf_hw->mod_params->nss;
	int mcs_map;
	int mcs_map_max;
	int bw_max;

	if (!aicwf_hw->mod_params->vht_on)
		return;

	band_2ghz->vht_cap.vht_supported = true;
	if (aicwf_hw->mod_params->sgi80)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_SHORT_GI_80;
	if (aicwf_hw->mod_params->stbc_on)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_RXSTBC_1;
	if (aicwf_hw->mod_params->ldpc_on)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_RXLDPC;
	if (aicwf_hw->mod_params->bfmee) {
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_SU_BEAMFORMEE_CAPABLE;
		band_2ghz->vht_cap.cap |= 3 << IEEE80211_VHT_CAP_BEAMFORMEE_STS_SHIFT;
	}
	if (nss > 1)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_TXSTBC;

	/* Update the AMSDU max RX size (not shifted as located at offset 0 of the */
	/* VHT cap) */
	band_2ghz->vht_cap.cap |= aicwf_hw->mod_params->amsdu_rx_max;

	if (aicwf_hw->mod_params->murx)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_MU_BEAMFORMEE_CAPABLE;
	if (aicwf_hw->mod_params->mutx)
		band_2ghz->vht_cap.cap |= IEEE80211_VHT_CAP_MU_BEAMFORMER_CAPABLE;

	/* Build VHT MCS maps from the configured stream count and bandwidth. */
	/* Get max supported BW */
	if (aicwf_hw->mod_params->use_80)
		bw_max = PHY_CHNL_BW_80;
	else if (aicwf_hw->mod_params->use_2040)
		bw_max = PHY_CHNL_BW_40;
	else
		bw_max = PHY_CHNL_BW_20;

	/* Check if MCS map should be limited to MCS0_8 due to the standard. Indeed */
	/* in BW20, MCS9 is not supported in 1 and 2 SS */
	if (aicwf_hw->mod_params->use_2040)
		mcs_map_max = IEEE80211_VHT_MCS_SUPPORT_0_9;
	else
		mcs_map_max = IEEE80211_VHT_MCS_SUPPORT_0_8;

	mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map, mcs_map_max);

	nss = min_t(int, nss, 16);

	band_2ghz->vht_cap.vht_mcs.rx_mcs_map = cpu_to_le16(0);
	for (i = 0; i < nss; i++) {
		band_2ghz->vht_cap.vht_mcs.rx_mcs_map |=
			cpu_to_le16(mcs_map << (i * 2));
		band_2ghz->vht_cap.vht_mcs.rx_highest =
			cpu_to_le16(MAX_VHT_RATE(mcs_map, nss, bw_max));
		mcs_map = IEEE80211_VHT_MCS_SUPPORT_0_7;
	}
	for (; i < 8; i++) {
		band_2ghz->vht_cap.vht_mcs.rx_mcs_map |=
			cpu_to_le16(IEEE80211_VHT_MCS_NOT_SUPPORTED << (i * 2));
	}

	mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map, mcs_map_max);
	band_2ghz->vht_cap.vht_mcs.tx_mcs_map = cpu_to_le16(0);
	for (i = 0; i < nss; i++) {
		band_2ghz->vht_cap.vht_mcs.tx_mcs_map |=
			cpu_to_le16(mcs_map << (i * 2));
		band_2ghz->vht_cap.vht_mcs.tx_highest =
			cpu_to_le16(MAX_VHT_RATE(mcs_map, nss, bw_max));
		mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map,
				IEEE80211_VHT_MCS_SUPPORT_0_8);
	}
	for (; i < 8; i++) {
		band_2ghz->vht_cap.vht_mcs.tx_mcs_map |=
			cpu_to_le16(IEEE80211_VHT_MCS_NOT_SUPPORTED << (i * 2));
	}

	if (!aicwf_hw->mod_params->use_80)
		band_2ghz->vht_cap.cap &= ~IEEE80211_VHT_CAP_SHORT_GI_80;

	if (aicwf_hw->band_5g_support) {
		band_5ghz->vht_cap.vht_supported = true;
		if (aicwf_hw->mod_params->sgi80)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_SHORT_GI_80;
		if (aicwf_hw->mod_params->stbc_on)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_RXSTBC_1;
		if (aicwf_hw->mod_params->ldpc_on)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_RXLDPC;
		if (aicwf_hw->mod_params->bfmee) {
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_SU_BEAMFORMEE_CAPABLE;
			band_5ghz->vht_cap.cap |= 3 << IEEE80211_VHT_CAP_BEAMFORMEE_STS_SHIFT;
		}
		if (nss > 1)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_TXSTBC;

		/* Update the AMSDU max RX size (not shifted as located at offset 0 of */
		/* the VHT cap) */
		band_5ghz->vht_cap.cap |= aicwf_hw->mod_params->amsdu_rx_max;

		if (aicwf_hw->mod_params->murx)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_MU_BEAMFORMEE_CAPABLE;
		if (aicwf_hw->mod_params->mutx)
			band_5ghz->vht_cap.cap |= IEEE80211_VHT_CAP_MU_BEAMFORMER_CAPABLE;

		/* Build VHT MCS maps from the configured stream count and bandwidth. */
		/* Get max supported BW */
		if (aicwf_hw->mod_params->use_80)
			bw_max = PHY_CHNL_BW_80;
		else if (aicwf_hw->mod_params->use_2040)
			bw_max = PHY_CHNL_BW_40;
		else
			bw_max = PHY_CHNL_BW_20;

		/* Check if MCS map should be limited to MCS0_8 due to the standard. */
		/* Indeed in BW20, MCS9 is not supported in 1 and 2 SS */
		if (aicwf_hw->mod_params->use_2040)
			mcs_map_max = IEEE80211_VHT_MCS_SUPPORT_0_9;
		else
			mcs_map_max = IEEE80211_VHT_MCS_SUPPORT_0_8;

		mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map, mcs_map_max);
		band_5ghz->vht_cap.vht_mcs.rx_mcs_map = cpu_to_le16(0);
		for (i = 0; i < nss; i++) {
			band_5ghz->vht_cap.vht_mcs.rx_mcs_map |=
				cpu_to_le16(mcs_map << (i * 2));
			band_5ghz->vht_cap.vht_mcs.rx_highest =
				cpu_to_le16(MAX_VHT_RATE(mcs_map, nss, bw_max));
			mcs_map = IEEE80211_VHT_MCS_SUPPORT_0_7;
		}
		for (; i < 8; i++) {
			band_5ghz->vht_cap.vht_mcs.rx_mcs_map |=
				cpu_to_le16(IEEE80211_VHT_MCS_NOT_SUPPORTED << (i * 2));
		}

		mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map, mcs_map_max);
		band_5ghz->vht_cap.vht_mcs.tx_mcs_map = cpu_to_le16(0);
		for (i = 0; i < nss; i++) {
			band_5ghz->vht_cap.vht_mcs.tx_mcs_map |=
				cpu_to_le16(mcs_map << (i * 2));
			band_5ghz->vht_cap.vht_mcs.tx_highest =
				cpu_to_le16(MAX_VHT_RATE(mcs_map, nss, bw_max));
			mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map,
					IEEE80211_VHT_MCS_SUPPORT_0_8);
		}
		for (; i < 8; i++) {
			band_5ghz->vht_cap.vht_mcs.tx_mcs_map |=
				cpu_to_le16(IEEE80211_VHT_MCS_NOT_SUPPORTED << (i * 2));
		}

		if (!aicwf_hw->mod_params->use_80)
			band_5ghz->vht_cap.cap &= ~IEEE80211_VHT_CAP_SHORT_GI_80;
	}
}

static void aicwf_set_ht_capa(struct aicwf_hw *aicwf_hw, struct wiphy *wiphy)
{
	struct ieee80211_supported_band *band_5ghz =
		wiphy->bands[NL80211_BAND_5GHZ];
	struct ieee80211_supported_band *band_2ghz =
		wiphy->bands[NL80211_BAND_2GHZ];
	int i;
	int nss = aicwf_hw->mod_params->nss;

	if (!aicwf_hw->mod_params->ht_on) {
		band_2ghz->ht_cap.ht_supported = false;
		if (aicwf_hw->band_5g_support)
			band_5ghz->ht_cap.ht_supported = false;
		return;
	}

	if (aicwf_hw->mod_params->stbc_on)
		band_2ghz->ht_cap.cap |= 1 << IEEE80211_HT_CAP_RX_STBC_SHIFT;
	if (aicwf_hw->mod_params->ldpc_on)
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_LDPC_CODING;
	if (aicwf_hw->mod_params->use_2040) {
		band_2ghz->ht_cap.mcs.rx_mask[4] = 0x1; /* MCS32 */
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_SUP_WIDTH_20_40;
		band_2ghz->ht_cap.mcs.rx_highest = cpu_to_le16(135 * nss);
	} else {
		band_2ghz->ht_cap.mcs.rx_highest = cpu_to_le16(65 * nss);
	}
	if (nss > 1)
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_TX_STBC;

	/* Update the AMSDU max RX size */
	if (aicwf_hw->mod_params->amsdu_rx_max)
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_MAX_AMSDU;

	if (aicwf_hw->mod_params->sgi) {
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_SGI_20;
		if (aicwf_hw->mod_params->use_2040) {
			band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_SGI_40;
			band_2ghz->ht_cap.mcs.rx_highest = cpu_to_le16(150 * nss);
		} else {
			band_2ghz->ht_cap.mcs.rx_highest = cpu_to_le16(72 * nss);
		}
	}
	if (aicwf_hw->mod_params->gf_rx_on)
		band_2ghz->ht_cap.cap |= IEEE80211_HT_CAP_GRN_FLD;

	nss = min_t(int, nss, IEEE80211_HT_MCS_MASK_LEN);

	for (i = 0; i < nss; i++)
		band_2ghz->ht_cap.mcs.rx_mask[i] = 0xFF;

	if (aicwf_hw->band_5g_support)
		band_5ghz->ht_cap = band_2ghz->ht_cap;
}

static void aicwf_set_he_capa(struct aicwf_hw *aicwf_hw, struct wiphy *wiphy)
{
	struct ieee80211_supported_band *band_5ghz =
		wiphy->bands[NL80211_BAND_5GHZ];
	struct ieee80211_supported_band *band_2ghz =
		wiphy->bands[NL80211_BAND_2GHZ];
	int i;
	int nss = aicwf_hw->mod_params->nss;
	struct ieee80211_sta_he_cap *he_cap;
	int mcs_map;

	if (!aicwf_hw->mod_params->he_on) {
		band_2ghz->iftype_data = NULL;
		band_2ghz->n_iftype_data = 0;

		if (aicwf_hw->band_5g_support) {
			band_5ghz->iftype_data = NULL;
			band_5ghz->n_iftype_data = 0;
		}
		return;
	}
	he_cap = &aicwf_hw->he_capa[0].he_cap;
	he_cap->has_he = true;
	he_cap->he_cap_elem.mac_cap_info[2] |= IEEE80211_HE_MAC_CAP2_ALL_ACK;

	if (aicwf_hw->mod_params->use_2040) {
		he_cap->he_cap_elem.phy_cap_info[0] |=
			IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_40MHZ_IN_2G;
		he_cap->ppe_thres[0] |= 0x10;
	}
	if (aicwf_hw->mod_params->use_80) {
		he_cap->ppe_thres[0] |= 0x20;
		he_cap->ppe_thres[2] |= 0xc0;
		he_cap->ppe_thres[3] |= 0x07;
	}
	he_cap->he_cap_elem.phy_cap_info[0] |=
		IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_40MHZ_80MHZ_IN_5G;
	if (aicwf_hw->mod_params->ldpc_on) {
		he_cap->he_cap_elem.phy_cap_info[1] |=
			IEEE80211_HE_PHY_CAP1_LDPC_CODING_IN_PAYLOAD;
	} else {
		/* If no LDPC is supported, we have to limit to MCS0_9, as LDPC is */
		/* mandatory for MCS 10 and 11 */
		aicwf_hw->mod_params->he_mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map,
							 IEEE80211_HE_MCS_SUPPORT_0_9);
	}
	he_cap->he_cap_elem.phy_cap_info[1] |=
		IEEE80211_HE_PHY_CAP1_HE_LTF_AND_GI_FOR_HE_PPDUS_0_8US |
		IEEE80211_HE_PHY_CAP1_MIDAMBLE_RX_TX_MAX_NSTS;

	he_cap->he_cap_elem.phy_cap_info[2] |=
		IEEE80211_HE_PHY_CAP2_MIDAMBLE_RX_TX_MAX_NSTS |
		IEEE80211_HE_PHY_CAP2_NDP_4x_LTF_AND_3_2US |
		IEEE80211_HE_PHY_CAP2_DOPPLER_RX;
	if (aicwf_hw->mod_params->stbc_on)
		he_cap->he_cap_elem.phy_cap_info[2] |=
			IEEE80211_HE_PHY_CAP2_STBC_RX_UNDER_80MHZ;

	he_cap->he_cap_elem.phy_cap_info[3] |=
		IEEE80211_HE_PHY_CAP3_DCM_MAX_CONST_RX_16_QAM |
		IEEE80211_HE_PHY_CAP3_DCM_MAX_RX_NSS_1 |
		IEEE80211_HE_PHY_CAP3_RX_PARTIAL_BW_SU_IN_20MHZ_MU;

	if (aicwf_hw->mod_params->bfmee) {
		he_cap->he_cap_elem.phy_cap_info[4] |=
			IEEE80211_HE_PHY_CAP4_SU_BEAMFORMEE;
		he_cap->he_cap_elem.phy_cap_info[4] |=
			IEEE80211_HE_PHY_CAP4_BEAMFORMEE_MAX_STS_UNDER_80MHZ_4;
	}
	he_cap->he_cap_elem.phy_cap_info[5] |=
		IEEE80211_HE_PHY_CAP5_NG16_SU_FEEDBACK |
		IEEE80211_HE_PHY_CAP5_NG16_MU_FEEDBACK;
	he_cap->he_cap_elem.phy_cap_info[6] |=
		IEEE80211_HE_PHY_CAP6_CODEBOOK_SIZE_42_SU |
		IEEE80211_HE_PHY_CAP6_CODEBOOK_SIZE_75_MU |
		IEEE80211_HE_PHY_CAP6_TRIG_SU_BEAMFORMING_FB |
		IEEE80211_HE_PHY_CAP6_TRIG_MU_BEAMFORMING_PARTIAL_BW_FB |
		IEEE80211_HE_PHY_CAP6_PPE_THRESHOLD_PRESENT |
		IEEE80211_HE_PHY_CAP6_PARTIAL_BANDWIDTH_DL_MUMIMO;
	he_cap->he_cap_elem.phy_cap_info[7] |=
		IEEE80211_HE_PHY_CAP7_HE_SU_MU_PPDU_4XLTF_AND_08_US_GI;
	he_cap->he_cap_elem.phy_cap_info[8] |=
		IEEE80211_HE_PHY_CAP8_20MHZ_IN_40MHZ_HE_PPDU_IN_2G;
	he_cap->he_cap_elem.phy_cap_info[9] |=
		IEEE80211_HE_PHY_CAP9_RX_FULL_BW_SU_USING_MU_WITH_COMP_SIGB |
		IEEE80211_HE_PHY_CAP9_RX_FULL_BW_SU_USING_MU_WITH_NON_COMP_SIGB;

	mcs_map = aicwf_hw->mod_params->he_mcs_map;

	memset(&he_cap->he_mcs_nss_supp, 0, sizeof(he_cap->he_mcs_nss_supp));

	nss = min_t(int, nss, 16);

	for (i = 0; i < nss; i++) {
		__le16 unsup_for_ss =
			cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
		he_cap->he_mcs_nss_supp.rx_mcs_80 |= cpu_to_le16(mcs_map << (i * 2));
		he_cap->he_mcs_nss_supp.rx_mcs_160 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.rx_mcs_80p80 |= unsup_for_ss;
		mcs_map = IEEE80211_HE_MCS_SUPPORT_0_7;
	}
	for (; i < 8; i++) {
		__le16 unsup_for_ss =
			cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
		he_cap->he_mcs_nss_supp.rx_mcs_80 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.rx_mcs_160 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.rx_mcs_80p80 |= unsup_for_ss;
	}
	mcs_map = aicwf_hw->mod_params->he_mcs_map;
	for (i = 0; i < nss; i++) {
		__le16 unsup_for_ss =
			cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
		he_cap->he_mcs_nss_supp.tx_mcs_80 |= cpu_to_le16(mcs_map << (i * 2));
		he_cap->he_mcs_nss_supp.tx_mcs_160 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.tx_mcs_80p80 |= unsup_for_ss;
		mcs_map = min_t(int, aicwf_hw->mod_params->he_mcs_map,
				IEEE80211_HE_MCS_SUPPORT_0_7);
	}
	for (; i < 8; i++) {
		__le16 unsup_for_ss =
			cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
		he_cap->he_mcs_nss_supp.tx_mcs_80 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.tx_mcs_160 |= unsup_for_ss;
		he_cap->he_mcs_nss_supp.tx_mcs_80p80 |= unsup_for_ss;
	}

	if (aicwf_hw->band_5g_support) {
		he_cap = &aicwf_hw->he_capa[0].he_cap;
		he_cap->has_he = true;
		he_cap->he_cap_elem.mac_cap_info[2] |= IEEE80211_HE_MAC_CAP2_ALL_ACK;
		if (aicwf_hw->mod_params->use_2040) {
			he_cap->he_cap_elem.phy_cap_info[0] |=
				IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_40MHZ_IN_2G;
			he_cap->ppe_thres[0] |= 0x10;
		}
		if (aicwf_hw->mod_params->use_80) {
			he_cap->ppe_thres[0] |= 0x20;
			he_cap->ppe_thres[2] |= 0xc0;
			he_cap->ppe_thres[3] |= 0x07;
		}

		he_cap->he_cap_elem.phy_cap_info[0] |=
			IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_40MHZ_80MHZ_IN_5G;

		if (aicwf_hw->mod_params->ldpc_on) {
			he_cap->he_cap_elem.phy_cap_info[1] |=
				IEEE80211_HE_PHY_CAP1_LDPC_CODING_IN_PAYLOAD;
		} else {
			/* If no LDPC is supported, we have to limit to MCS0_9, as LDPC is */
			/* mandatory for MCS 10 and 11 */
			aicwf_hw->mod_params->he_mcs_map = min_t(int, aicwf_hw->mod_params->mcs_map,
								 IEEE80211_HE_MCS_SUPPORT_0_9);
		}
		he_cap->he_cap_elem.phy_cap_info[1] |=
			IEEE80211_HE_PHY_CAP1_HE_LTF_AND_GI_FOR_HE_PPDUS_0_8US |
			IEEE80211_HE_PHY_CAP1_MIDAMBLE_RX_TX_MAX_NSTS;
		he_cap->he_cap_elem.phy_cap_info[2] |=
			IEEE80211_HE_PHY_CAP2_MIDAMBLE_RX_TX_MAX_NSTS |
			IEEE80211_HE_PHY_CAP2_NDP_4x_LTF_AND_3_2US |
			IEEE80211_HE_PHY_CAP2_DOPPLER_RX;
		if (aicwf_hw->mod_params->stbc_on)
			he_cap->he_cap_elem.phy_cap_info[2] |=
				IEEE80211_HE_PHY_CAP2_STBC_RX_UNDER_80MHZ;
		he_cap->he_cap_elem.phy_cap_info[3] |=
			IEEE80211_HE_PHY_CAP3_DCM_MAX_CONST_RX_16_QAM |
			IEEE80211_HE_PHY_CAP3_DCM_MAX_RX_NSS_1 |
			IEEE80211_HE_PHY_CAP3_RX_PARTIAL_BW_SU_IN_20MHZ_MU;
		if (aicwf_hw->mod_params->bfmee) {
			he_cap->he_cap_elem.phy_cap_info[4] |=
				IEEE80211_HE_PHY_CAP4_SU_BEAMFORMEE;
			he_cap->he_cap_elem.phy_cap_info[4] |=
				IEEE80211_HE_PHY_CAP4_BEAMFORMEE_MAX_STS_UNDER_80MHZ_4;
		}
		he_cap->he_cap_elem.phy_cap_info[5] |=
			IEEE80211_HE_PHY_CAP5_NG16_SU_FEEDBACK |
			IEEE80211_HE_PHY_CAP5_NG16_MU_FEEDBACK;
		he_cap->he_cap_elem.phy_cap_info[6] |=
			IEEE80211_HE_PHY_CAP6_CODEBOOK_SIZE_42_SU |
			IEEE80211_HE_PHY_CAP6_CODEBOOK_SIZE_75_MU |
			IEEE80211_HE_PHY_CAP6_TRIG_SU_BEAMFORMING_FB |
			IEEE80211_HE_PHY_CAP6_TRIG_MU_BEAMFORMING_PARTIAL_BW_FB |
			IEEE80211_HE_PHY_CAP6_PPE_THRESHOLD_PRESENT |
			IEEE80211_HE_PHY_CAP6_PARTIAL_BANDWIDTH_DL_MUMIMO;

		he_cap->he_cap_elem.phy_cap_info[7] |=
			IEEE80211_HE_PHY_CAP7_HE_SU_MU_PPDU_4XLTF_AND_08_US_GI;
		he_cap->he_cap_elem.phy_cap_info[8] |=
			IEEE80211_HE_PHY_CAP8_20MHZ_IN_40MHZ_HE_PPDU_IN_2G;
		he_cap->he_cap_elem.phy_cap_info[9] |=
			IEEE80211_HE_PHY_CAP9_RX_FULL_BW_SU_USING_MU_WITH_COMP_SIGB |
			IEEE80211_HE_PHY_CAP9_RX_FULL_BW_SU_USING_MU_WITH_NON_COMP_SIGB;

		mcs_map = aicwf_hw->mod_params->he_mcs_map;

		memset(&he_cap->he_mcs_nss_supp, 0, sizeof(he_cap->he_mcs_nss_supp));
		for (i = 0; i < nss; i++) {
			__le16 unsup_for_ss =
				cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
			he_cap->he_mcs_nss_supp.rx_mcs_80 |=
				cpu_to_le16(mcs_map << (i * 2));
			he_cap->he_mcs_nss_supp.rx_mcs_160 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.rx_mcs_80p80 |= unsup_for_ss;
			mcs_map = IEEE80211_HE_MCS_SUPPORT_0_7;
		}
		for (; i < 8; i++) {
			__le16 unsup_for_ss =
				cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
			he_cap->he_mcs_nss_supp.rx_mcs_80 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.rx_mcs_160 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.rx_mcs_80p80 |= unsup_for_ss;
		}
		mcs_map = aicwf_hw->mod_params->he_mcs_map;
		for (i = 0; i < nss; i++) {
			__le16 unsup_for_ss =
				cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
			he_cap->he_mcs_nss_supp.tx_mcs_80 |=
				cpu_to_le16(mcs_map << (i * 2));
			he_cap->he_mcs_nss_supp.tx_mcs_160 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.tx_mcs_80p80 |= unsup_for_ss;
			mcs_map = min_t(int, aicwf_hw->mod_params->he_mcs_map,
					IEEE80211_HE_MCS_SUPPORT_0_7);
		}
		for (; i < 8; i++) {
			__le16 unsup_for_ss =
				cpu_to_le16(IEEE80211_HE_MCS_NOT_SUPPORTED << (i * 2));
			he_cap->he_mcs_nss_supp.tx_mcs_80 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.tx_mcs_160 |= unsup_for_ss;
			he_cap->he_mcs_nss_supp.tx_mcs_80p80 |= unsup_for_ss;
		}
	}
}

static void aicwf_set_wiphy_params(struct aicwf_hw *aicwf_hw, struct wiphy *wiphy)
{
	/* FULLMAC specific parameters */
	wiphy->flags |= WIPHY_FLAG_REPORTS_OBSS;
	wiphy->max_scan_ssids = SCAN_SSID_MAX;
	wiphy->max_scan_ie_len = SCANU_MAX_IE_LEN;

	if (aicwf_hw->mod_params->ps_on)
		wiphy->flags |= WIPHY_FLAG_PS_ON_BY_DEFAULT;
	else
		wiphy->flags &= ~WIPHY_FLAG_PS_ON_BY_DEFAULT;
}

int aicwf_handle_dynparams(struct aicwf_hw *aicwf_hw, struct wiphy *wiphy)
{
	/* Set chip capabilities */
	aic_chip_init_capa(aicwf_hw);
	/* Set wiphy parameters */
	aicwf_set_wiphy_params(aicwf_hw, wiphy);
	/* Set VHT capabilities */
	aicwf_set_vht_capa(aicwf_hw, wiphy);
	/* Set HE capabilities */
	aicwf_set_he_capa(aicwf_hw, wiphy);
	/* Set HT capabilities */
	aicwf_set_ht_capa(aicwf_hw, wiphy);
	/* Set RF specific parameters (shall be done last as it might change some
	 * capabilities previously set)
	 */
	return 0;
}
