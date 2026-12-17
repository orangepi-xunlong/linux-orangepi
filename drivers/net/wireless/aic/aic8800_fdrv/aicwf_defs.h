/* SPDX-License-Identifier: GPL-2.0 */
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Main driver structure declarations for fullmac driver
 *
 */

#ifndef _AICWF_DEFS_H_
#define _AICWF_DEFS_H_

#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/mutex.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <net/cfg80211.h>

#include "aicwf_cmds.h"
#include "aicwf_mod_params.h"
#include "aicwf_platform.h"
#include "aicwf_rx.h"
#include "aicwf_tx.h"
#include "aicwf_utils.h"
#include "aicwf_config.h"

#include "aicwf_sdio.h"
#include "sdio_host.h"

#include "lmac_mac.h"
#include "aicwf_chip_ops.h"

#define WPI_KEY_LEN    32
#define WPI_SUBKEY_LEN 16 /* WPI key is actually two 16bytes key */

#define LEGACY_PS_ID 0
#define UAPSD_ID     1

#define PS_SP_INTERRUPTED 255
#define MAC_ADDR_LEN      6

/**
 * struct aicwf_key - Key information
 *
 * @hw_idx: Idx of the key from hardware point of view
 */
struct aicwf_key {
	u8 hw_idx;
};

/*
 * Structure used to save information relative to the managed interfaces.
 * This is also linked within the aicwf_hw vifs list.
 *
 */
struct aicwf_vif {
	struct list_head list;
	struct aicwf_hw *aicwf_hw;
	struct wireless_dev wdev;
	struct net_device *ndev;
	struct net_device_stats net_stats;
	struct aicwf_key key[6];
	unsigned long drv_flags;
	atomic_t drv_conn_state;
	/* Serializes connection events with request preparation and rollback. */
	struct mutex conn_mutex;
	bool connect_result_reported;
	u8 drv_vif_index;  /* Identifier of the VIF in driver */
	u8 vif_index;      /* Identifier of the station in FW */
	u8 ch_index;       /* Channel context identifier */
	bool up;           /* Indicate if associated netdev is up
			    * (i.e. Interface is created at fw level)
			    */
	bool use_4addr;    /* Should we use 4addresses mode */
	bool wep_enabled;          /* 1 if WEP is enabled */
	bool wep_auth_err; /* 1 if auth status code is not supported auth alg when
			    * WEP enabled
			    */
	enum nl80211_auth_type
		last_auth_type; /* Authentication type (algorithm) sent in the last
				 * connection when WEP enabled
				 */
	struct {
		/* Pointer to the peer STA entry allocated for the AP */
		struct aicwf_sta *ap;
		bool external_auth; /* Indicate if external authentication is in
				     * progress
				     */
		u32 group_cipher_type;
		u32 paired_cipher_type;
		/* connected network info start */
		char ssid[32];
		int ssid_len;
		u8 bssid[ETH_ALEN];
		u32 conn_owner_nlportid;
		bool is_roam;
		unsigned long link_time;
		u16 b_interval;
		u8 dtim_peroid;
		u16 capability;
		enum nl80211_auth_type auth_type;
		/* connected network info end */
	} sta;

	u8 key_has_add;
	/* Set while disconnecting so that key deletions reach the firmware */
	bool key_flag;

};

#define AICWF_VIF_TYPE(aicwf_vif) ((aicwf_vif)->wdev.iftype)

/*
 * Structure used to store information relative to PS mode.
 *
 * @active: True when the sta is in PS mode.
 *          If false, other values should be ignored
 * @pkt_ready: Number of packets buffered for the sta in drv's txq
 *             (1 counter for Legacy PS and 1 for U-APSD)
 * @sp_cnt: Number of packets that remain to be pushed in the service period.
 *          0 means that no service period is in progress
 *          (1 counter for Legacy PS and 1 for U-APSD)
 */
struct aicwf_sta_ps {
	bool active;
	u16 pkt_ready[2];
	u16 sp_cnt[2];
};

/**
 * struct aicwf_rx_rate_stats - Store statistics for RX rates
 *
 * @table: Number of received frames for each rate index
 * @size: Number of entries in @table
 * @cpt: Total number of received frames
 * @rate_cnt: Number of rate indexes with at least one received frame
 */
struct aicwf_rx_rate_stats {
	int *table;
	int size;
	int cpt;
	int rate_cnt;
};

/**
 * struct aicwf_sta_stats - Structure Used to store statistics specific to a STA
 *
 * @last_rx: Hardware vector of the last received frame
 * @rx_rate: Statistics of the received rates
 */
struct aicwf_sta_stats {
	struct hw_vect last_rx;
	struct aicwf_rx_rate_stats rx_rate;
};

/*
 * Structure used to save information relative to the managed stations.
 */
struct aicwf_sta {
	struct list_head list;
	u16 aid;                /* association ID */
	u8 sta_idx;             /* Identifier of the station */
	u8 vif_idx;             /* Identifier of the VIF (fw id) the station
				 * belongs to
				 */
	u8 vlan_idx;            /* Identifier of the VLAN VIF (fw id) the station
				 * belongs to (= vif_idx if no vlan in used)
				 */
	enum nl80211_band band; /* Band */
	enum nl80211_chan_width width; /* Channel width */
	u16 center_freq;               /* Center frequency */
	u32 center_freq1;              /* Center frequency 1 */
	u32 center_freq2;              /* Center frequency 2 */
	u8 ch_idx;                     /* Identifier of the channel
					* context the station belongs to
					*/
	bool qos;                      /* Flag indicating if the station
					* supports QoS
					*/
	u8 acm;                        /* Bitfield indicating which queues
					* have AC mandatory
					*/
	u16 uapsd_tids;        /* Bitfield indicating which tids are subject to
				* UAPSD
				*/
	u8 mac_addr[ETH_ALEN]; /* MAC address of the station */
	struct aicwf_key key;
	bool valid;            /* Flag indicating if the entry is valid */
	struct aicwf_sta_ps ps; /* Information when STA is in PS (AP only) */

	bool ht;               /* Flag indicating if the station
				* supports HT
				*/
	bool vht;              /* Flag indicating if the station
				* supports VHT
				*/
	u32 ac_param[AC_MAX];  /* EDCA parameters */
	struct aicwf_sta_stats stats;
};

struct aicwf_stats {
	int cfm_balance[NX_TXQ_CNT];
	unsigned long last_rx, last_tx; /* jiffies */
	int ampdus_tx[IEEE80211_MAX_AMPDU_BUF_HE];
	int ampdus_rx[IEEE80211_MAX_AMPDU_BUF_HE];
	int ampdus_rx_map[4];
	int ampdus_rx_miss;
	int amsdus_rx[64];
};

/* Structure that will contains all RoC information received from cfg80211 */
struct aicwf_roc_elem {
	struct wireless_dev *wdev;
	struct ieee80211_channel *chan;
	unsigned int duration;
	u64 cookie;
	/* Used to avoid call of CFG80211 callback upon expiration of RoC */
	bool mgmt_roc;
	/* Indicate if we have switch on the RoC channel */
	bool on_chan;
};

/* Structure containing channel survey information received from MAC */
struct aicwf_survey_info {
	/* Filled */
	u32 filled;
	/* Amount of time in ms the radio spent on the channel */
	u32 chan_time_ms;
	/* Amount of time the primary channel was sensed busy */
	u32 chan_time_busy_ms;
	/* Noise in dbm */
	s8 noise_dbm;
};

#define AICWF_CH_NOT_SET  0xFF
#define AICWF_INVALID_VIF 0xFF
#define AICWF_INVALID_STA 0xFF

/* Structure containing channel context information */
struct aicwf_chanctx {
	struct cfg80211_chan_def chan_def; /* channel description */
	u8 count;                          /* number of vif using this ctxt */
};

/**
 * struct aicwf_phy_info - PHY information
 *
 * @cnt: Number of PHY interfaces
 * @cfg: Configuration sent to the firmware
 */
struct aicwf_phy_info {
	u8 cnt;
	struct phy_cfg_tag cfg;
};

struct defrag_ctrl_info {
	struct list_head list;
	u8 sta_idx;
	u8 tid;
	u16 sn;
	u8 next_fn;
	u16 frm_len;
	struct sk_buff *skb;
	struct timer_list defrag_timer;
	struct aicwf_hw *aicwf_hw;
};

enum aicwf_drv_connect_status {
	AICWF_DRV_STATUS_DISCONNECTED = 0,
	AICWF_DRV_STATUS_DISCONNECTING,
	AICWF_DRV_STATUS_CONNECTING,
	AICWF_DRV_STATUS_CONNECTED,
	AICWF_DRV_STATUS_ROAMING,
};

struct aicwf_hw {
	struct aicwf_mod_params *mod_params;
	struct device *dev;
	struct aic_sdio_dev *sdiodev;
	struct wiphy *wiphy;
	struct list_head vifs;
	struct aicwf_vif *
		vif_table[NX_VIRT_DEV_MAX + NX_REMOTE_STA_MAX]; /* indexed with fw id */
	struct aicwf_sta sta_table[NX_REMOTE_STA_MAX + NX_VIRT_DEV_MAX];
	struct aicwf_survey_info survey[SCAN_CHANNEL_MAX];
	/* Serializes scan ownership, completion and the scan activity reference. */
	spinlock_t scan_lock;
	struct cfg80211_scan_request *scan_request;
	/* The normal scan path owns one SDIO activity until its terminal event. */
	atomic_t scan_activity_held;
	struct aicwf_chanctx chanctx_table[NX_CHAN_CTXT_CNT];
	u8 cur_chanctx;

	/* RoC Management */
	/* Information provided by cfg80211 in its remain on channel request */
	struct aicwf_roc_elem *roc_elem;

	struct aicwf_cmd_mgr *cmd_mgr;

	struct aicwf_plat *plat;

	/* Serializes TX queue scheduling, credits and power-save counters. */
	spinlock_t tx_lock;
	/* Serializes VIF table, channel context and started-interface updates. */
	spinlock_t cb_lock;
	struct mutex mutex; /* per-device perimeter lock */

	struct tasklet_struct task;
	struct mm_version_cfm
		version_cfm; /* Lower layers versions - obtained via MM_VERSION_REQ */

	u32 tcp_pacing_shift;

	struct sdio_host_env_tag sdio_env;

	struct kmem_cache *sw_txhdr_cache;

	struct aicwf_stats stats;

	struct aicwf_txq txq[NX_NB_TXQ];

	struct aicwf_hwq hwq[NX_TXQ_CNT];

	u64 avail_idx_map;
	u8 vif_started;
	struct aicwf_phy_info phy;

	/* extended capabilities supported */
	u8 ext_capa[8];

	bool band_5g_support;
	/* cfg80211 updates these per-device channel and capability copies. */
	struct ieee80211_supported_band bands[2];
	struct ieee80211_channel channels_2ghz[MAC_DOMAINCHANNEL_24G_MAX];
	struct ieee80211_channel channels_5ghz[MAC_DOMAINCHANNEL_5G_MAX];
	struct ieee80211_sband_iftype_data he_capa[1];
	/* Serialize channel configuration requests and their confirmations. */
	struct mutex reg_lock;
	struct completion chan_config_complete;
	/* A failed update requires reprobe before transmitting again. */
	bool regdom_failed;
	int tx_power_limit;
	u8 vendor_info;
	bool fwlog_en;
	u8 scanning;
	const struct aic_chip_ops *chip_ops;
	u8 chip_id;
	u8 chip_sub_id;
	/* Configuration parsed from the userconfig and nvram files */
	struct userconfig_info_t userconfig;
	struct nvram_info_t nvram;

	struct list_head defrag_list;
	struct list_head defrag_expired_list;
	/* Protects both lists, their objects and defrag_stopping. */
	spinlock_t defrag_lock;
	bool defrag_stopping;

	struct wakeup_source *ws_rx;
	struct wakeup_source *ws_irqrx;
	struct wakeup_source *ws_tx;
	struct wakeup_source *ws_pwrctrl;
	struct wakeup_source *ws_scan;

	char fw_version[32];

};

static inline bool is_multicast_sta(int sta_idx)
{
	return sta_idx >= NX_REMOTE_STA_MAX;
}

static inline uint8_t master_vif_idx(struct aicwf_vif *vif)
{
	return vif->vif_index;
}

void aicwf_chanctx_link(struct aicwf_vif *vif, u8 idx,
			struct cfg80211_chan_def *chandef);
void aicwf_chanctx_unlink(struct aicwf_vif *vif);
int aicwf_chanctx_valid(struct aicwf_hw *aicwf_hw, u8 idx);
void aicwf_set_conn_state(atomic_t *drv_conn_state, int state);
struct aicwf_sta *aicwf_get_sta(struct aicwf_hw *aicwf_hw, const u8 *mac_addr);
void aicwf_external_auth_enable(struct aicwf_vif *vif);
void aicwf_external_auth_disable(struct aicwf_vif *vif);
bool aicwf_scan_complete(struct aicwf_hw *aicwf_hw, struct wireless_dev *wdev,
			 bool aborted);

#endif /* _AICWF_DEFS_H_ */
