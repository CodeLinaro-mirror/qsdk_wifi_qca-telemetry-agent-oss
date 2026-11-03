/*
 * Copyright (c) 2022-2024 Qualcomm Innovation Center, Inc. All rights reserved.
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
#ifndef __TELEMETRY_AGENT_H__
#define __TELEMETRY_AGENT_H__

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/relay.h>
#include <linux/proc_fs.h>
#include <linux/device.h>
#include <linux/debugfs.h>
#include <linux/average.h>
#include <linux/notifier.h>
#include <telemetry_agent_wifi_driver_if.h>
#include "../inc/telemetry_agent_app_if.h"

#define STATUS_SUCCESS 0
#define STATUS_FAIL -1

#define ATH12K_MAX_PEER_ID 2048
/* Maximum buffer size that is requied to transfer stats between
agent and APP */
#define EMESH_MAX_SUB_BUFFERS 2
#define DETER_MAX_SUB_BUFFERS 5
#define ADMCTRL_MAX_SUB_BUFFERS 2
#define PMLO_MAX_SUB_BUFFERS 2
#define ERP_MAX_SUB_BUFFERS 2
#define ENERGY_SVC_MAX_SUB_BUFFERS 2
#define QOSOPT_SVC_MAX_SUB_BUFFERS 2
#define RM_MAIN_MAX_SUB_BUFFERS 1
#define STATS_FREQUENCY  1000 /*in milli seconds */

#define MAX_PDEV_LINKS_DB 3
#define MAX_SOCS_DB 5


#define WLAN_EXT_RATE_LINK_CACHE_SIZE        10
#define WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX     4
#define WLAN_EXT_RATE_LINK_BW_BUCKET_MAX     5
#define WLAN_EXT_RATE_LINK_SNR_ANT_MAX       8
#define WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX 16
#define WLAN_EXT_RATE_LINK_PUNC_BW_MAX       5
#define WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX 0xFFFFFFFF


#define EXT_RATE_LINK_FLUSH_TX_RATE   BIT(0)
#define EXT_RATE_LINK_FLUSH_RX_RATE   BIT(1)
#define EXT_RATE_LINK_FLUSH_TX_LINK   BIT(2)
#define EXT_RATE_LINK_FLUSH_RX_LINK   BIT(3)
#define EXT_RATE_LINK_FLUSH_AVG_RATE  BIT(4)
#define EXT_RATE_LINK_FLUSH_ALL       (BIT(0) | BIT(1) | BIT(2) | BIT(3) | BIT(4))
#define EXT_RATE_LINK_OVERFLOW_CHECK  (1U << 31)


#define EXT_RATE_LINK_TYPE_TX_RATE    1
#define EXT_RATE_LINK_TYPE_RX_RATE    2
#define EXT_RATE_LINK_TYPE_SOJOURN    3
#define EXT_RATE_LINK_TYPE_TX_LINK    4
#define EXT_RATE_LINK_TYPE_RX_LINK    5
#define EXT_RATE_LINK_TYPE_AVG_RATE   6
#define EXT_RATE_LINK_TYPE_ON_DEMAND  7


#define QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_TYPE        1
#define QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PEER_MAC    2
#define QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_DATA        3
#define QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PEER_COOKIE 4
#define QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PAD         5
#define QCA_NL80211_VENDOR_SUBCMD_PEER_STATS_CACHE_FLUSH  178
#define QCA_NL80211_VENDOR_SUBCMD_PEER_STATS_FLUSH_INDEX  29
#define QCA_NL80211_VENDOR_ID                             0x001374


#define WLAN_RSSI_EWMA_PRECISION 10
#define WLAN_RSSI_EWMA_WEIGHT    8
#define WLAN_RSSI_EWMA_OFFSET    100
#define WLAN_SNR_CHAIN_INVAL     ((s8)0x80)

#define DP_ATH_RATE_EP_MULTIPLIER 128U
#define DP_ATH_RATE_OUT(x)        ta_dp_ath_rate_out(x)

#define MAC_ADDR_EQ(a1, a2)   (memcmp(a1, a2, 6) == 0)

#define TA_PRINT_DEBUG 0x1
#define TA_PRINT_INFO  0x2
#define TA_PRINT_ERROR 0x4
#define TA_PRINT_MASK(mask)  (g_agent_obj.debug_mask & mask)

#define ta_print_info(args...) do { \
    if (TA_PRINT_MASK(TA_PRINT_INFO)) {  \
        printk(args);    \
    }                    \
} while (0)

#define ta_print_debug(args...) do { \
    if (TA_PRINT_MASK(TA_PRINT_DEBUG)) {  \
        printk(args);    \
    }                    \
} while (0)

#define ta_print_error(args...) do { \
    if (TA_PRINT_MASK(TA_PRINT_ERROR)) {  \
        printk(args);    \
    }                    \
} while (0)

/* Breach type enums for NL event */
enum telemetry_breach_type {
	BREACH_TYPE_RSSI_MIN = 0,
	BREACH_TYPE_RSSI_MAX = 1,
	BREACH_TYPE_ACKRSSI_MIN = 2,
	BREACH_TYPE_ACKRSSI_MAX = 3,
	BREACH_TYPE_TXRATE_MIN = 4,
	BREACH_TYPE_TXRATE_MAX = 5,
	BREACH_TYPE_RXRATE_MIN = 6,
	BREACH_TYPE_RXRATE_MAX = 7,
	BREACH_TYPE_MAX,
};

/* calculate bit index in breach_notified_mask bitmap */
#define BREACH_BIT_INDEX(peer_id, breach_type) \
	((peer_id) * BREACH_TYPE_MAX + (breach_type))


struct agent_derived_peer_stats {
	uint32_t eg_rate;
	uint32_t min_throughput;
	uint32_t max_throughput;
	uint32_t avg_throughput;
	uint32_t avg_counter;
};

struct agent_peer_per_retries {
	uint64_t packet_error_rate;
	uint64_t retries_percentage;
};

struct agent_peer_sla_threshold {
	uint32_t packet_error_rate;
	uint32_t retries_threshold;
	uint32_t mcs_min_threshold;
	uint32_t mcs_max_threshold;
	uint32_t min_thruput_rate;
	uint32_t max_thruput_rate;
};

struct agent_telemetry_peer_tx_ext_stats {
	struct agent_peer_tx_ext_stats raw_peer_stats;
	struct agent_derived_peer_stats derived_peer_stats;
	struct agent_peer_per_retries peer_per_retries_stats;
	struct agent_peer_sla_threshold peer_tx_stats_threshold;
};

struct wlan_rate_avg {
	uint64_t sum_mbps;
	uint64_t num_mpdu;
	uint32_t num_ppdu;
	uint32_t num_ppdu_success;
	uint32_t num_snr;
	int32_t  sum_snr;
	uint32_t num_retry;
	uint32_t avg_mbps;
	int32_t  avg_snr;
	uint32_t psr;
};

struct wlan_tx_rate_stats_slot {
	uint32_t ratecode;
	uint32_t rate;
	uint32_t mpdu_success;
	uint32_t mpdu_attempts;
	uint32_t num_ppdus;
	uint32_t num_msdus;
	uint32_t num_bytes;
	uint32_t num_retries;
};

struct wlan_peer_tx_rate_stats {
	struct wlan_tx_rate_stats_slot slots[WLAN_EXT_RATE_LINK_CACHE_SIZE];
	uint32_t cur_rate;
	uint8_t  cur_cache_idx;
};

DECLARE_EWMA(ack_rssi, WLAN_RSSI_EWMA_PRECISION, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(ack_snr, 0, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(avg_rssi, WLAN_RSSI_EWMA_PRECISION, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(avg_snr, 0, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(su_rssi, WLAN_RSSI_EWMA_PRECISION, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(su_snr, 0, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(snr_chain, 0, WLAN_RSSI_EWMA_WEIGHT)
DECLARE_EWMA(sojourn_agg, 10, 8)

struct wlan_rx_rate_stats_slot {
	uint32_t ratecode;
	uint32_t rate;
	uint32_t num_bytes;
	uint32_t num_msdus;
	uint32_t num_mpdus;
	uint32_t num_ppdus;
	uint32_t num_retries;
	uint32_t num_sgi;
	struct ewma_avg_rssi avg_rssi_ewma;
	struct ewma_avg_snr avg_snr_ewma;
	struct ewma_snr_chain snr_chain_ewma[WLAN_EXT_RATE_LINK_SNR_ANT_MAX]
					     [WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX];
};

struct wlan_peer_rx_rate_stats {
	struct wlan_rx_rate_stats_slot slots[WLAN_EXT_RATE_LINK_CACHE_SIZE];
	uint32_t cur_rate;
	uint8_t  cur_cache_idx;
};

/* RX-rate userspace payload.  EWMA implementation state stays TA-private. */
struct wlan_rx_rate_stats_wire_slot {
	uint32_t ratecode;
	uint32_t rate;
	uint32_t num_bytes;
	uint32_t num_msdus;
	uint32_t num_mpdus;
	uint32_t num_ppdus;
	uint32_t num_retries;
	uint32_t num_sgi;
	int32_t  avg_rssi;
	int32_t  avg_snr;
	int8_t   snr_chain[WLAN_EXT_RATE_LINK_SNR_ANT_MAX]
			  [WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX];
};

struct wlan_peer_rx_rate_stats_wire {
	struct wlan_rx_rate_stats_wire_slot slots[WLAN_EXT_RATE_LINK_CACHE_SIZE];
	uint32_t cur_rate;
	uint8_t  cur_cache_idx;
};

struct wlan_bw_stats {
	uint32_t usage_total;
	uint32_t usage_counter[WLAN_EXT_RATE_LINK_BW_BUCKET_MAX];
	uint16_t usage_avg;
	uint16_t usage_max;
};

struct wlan_punc_bw_stats {
	uint32_t usage_packets[WLAN_EXT_RATE_LINK_PUNC_BW_MAX];
	uint16_t usage_avg;
	uint8_t  usage_max;
	uint8_t  pad;
};

struct wlan_tx_link_stats {
	uint64_t bytes;
	uint32_t num_ppdus;
	uint32_t phy_rate_lpf_avg_su;
	uint32_t phy_rate_actual_su;
	uint32_t phy_rate_lpf_avg_mu;
	uint32_t phy_rate_actual_mu;
	uint32_t ofdma_usage;
	uint32_t mu_mimo_usage;
	uint32_t mpdu_failed;
	uint32_t mpdu_success;
	int32_t  ack_rssi_avg;
	int32_t  ack_snr_avg;
	struct wlan_bw_stats bw;
	struct wlan_punc_bw_stats punc_bw;
	uint8_t  pkt_error_rate;
	bool     has_ack_rssi;
	bool     has_ack_snr;
	struct ewma_ack_rssi ack_rssi_ewma;
	struct ewma_ack_snr ack_snr_ewma;
};

struct wlan_rx_link_stats {
	uint64_t bytes;
	uint32_t num_ppdus;
	uint32_t phy_rate_lpf_avg_su;
	uint32_t phy_rate_actual_su;
	uint32_t phy_rate_lpf_avg_mu;
	uint32_t phy_rate_actual_mu;
	uint32_t ofdma_usage;
	uint32_t mu_mimo_usage;
	uint32_t mpdu_retries;
	uint32_t num_mpdus;
	uint32_t mpdu_fcs_err;
	int32_t  su_rssi_avg;
	int32_t  su_snr_avg;
	struct wlan_bw_stats bw;
	struct wlan_punc_bw_stats punc_bw;
	uint8_t  pkt_error_rate;
	bool     has_su_rssi;
	bool     has_su_snr;
	struct ewma_su_rssi su_rssi_ewma;
	struct ewma_su_snr su_snr_ewma;
};

struct wlan_tx_link_stats_wire {
	uint64_t bytes;
	uint32_t num_ppdus;
	uint32_t phy_rate_lpf_avg_su;
	uint32_t phy_rate_actual_su;
	uint32_t phy_rate_lpf_avg_mu;
	uint32_t phy_rate_actual_mu;
	uint32_t ofdma_usage;
	uint32_t mu_mimo_usage;
	struct wlan_bw_stats bw;
	struct wlan_punc_bw_stats punc_bw;
	uint32_t mpdu_failed;
	uint32_t mpdu_success;
	int32_t  ack_rssi_avg;
	int32_t  ack_snr_avg;
	uint8_t  pkt_error_rate;
};

struct wlan_rx_link_stats_wire {
	uint64_t bytes;
	uint32_t num_ppdus;
	uint32_t phy_rate_lpf_avg_su;
	uint32_t phy_rate_actual_su;
	uint32_t phy_rate_lpf_avg_mu;
	uint32_t phy_rate_actual_mu;
	uint32_t ofdma_usage;
	uint32_t mu_mimo_usage;
	struct wlan_bw_stats bw;
	struct wlan_punc_bw_stats punc_bw;
	uint32_t mpdu_retries;
	uint32_t num_mpdus;
	uint32_t mpdu_fcs_err;
	int32_t  su_rssi_avg;
	int32_t  su_snr_avg;
	uint8_t  pkt_error_rate;
};

/*
 * Match the driver's dp_ath_rate_out(): remove the 128x internal scale and
 * round to the nearest exported rate unit.
 */
static inline uint32_t ta_dp_ath_rate_out(uint32_t internal_rate)
{
	uint32_t remainder;

	if (!internal_rate)
		return 0;

	remainder = internal_rate % DP_ATH_RATE_EP_MULTIPLIER;
	return remainder >= (DP_ATH_RATE_EP_MULTIPLIER / 2) ?
		(internal_rate + DP_ATH_RATE_EP_MULTIPLIER - 1) /
		DP_ATH_RATE_EP_MULTIPLIER :
		internal_rate / DP_ATH_RATE_EP_MULTIPLIER;
}

extern struct atomic_notifier_head ath12k_ppdu_stats_notifier_chain;

struct wlan_peer_sojourn_stats {
	struct {
		uint32_t avg_sojourn_msdu;
		uint32_t sum_sojourn_msdu;
		uint32_t num_msdus;
	} tid_stats[ATH12K_SOJOURN_TID_MAX][ATH12K_SOJOURN_RING_MAX];
	uint8_t primary_link_id;
};

/*
 * Per-TID sojourn snapshot sent over NL. Ring counters are combined and the
 * per-ring driver EWMAs are aggregated for the exported average.
 */
struct wlan_soj_tid_agg {
	uint32_t avg_sojourn_msdu;
	uint32_t sum_sojourn_msdu;
	uint32_t num_msdus;
};

struct wlan_peer_sojourn_agg_snap {
	struct wlan_soj_tid_agg tid_agg[ATH12K_SOJOURN_TID_MAX];
};

struct agent_peer_db {
	struct list_head node;
	void *peer_obj_ptr;
	void *pdev_obj_ptr;
	void *psoc_obj_ptr;
	uint16_t peer_id;
	uint16_t dp_peer_id;
	uint8_t hw_link_id;
	uint8_t peer_mac_addr[6];
	uint8_t peer_mld_mac_addr[6];
	uint32_t tx_mpdu_retried;
	uint32_t tx_mpdu_total;
	uint32_t rx_mpdu_retried;
	uint32_t rx_mpdu_total;
	uint8_t chan_bw;
	uint16_t eff_chan_bw;
	uint32_t tx_mcs_nss_map[WLAN_VENDOR_EHTCAP_TXRX_MCS_NSS_IDX_MAX];
	uint32_t rx_mcs_nss_map[WLAN_VENDOR_EHTCAP_TXRX_MCS_NSS_IDX_MAX];
	struct agent_telemetry_peer_tx_ext_stats peer_stats;

	spinlock_t              ext_rate_link_lock;
	struct work_struct      ext_rate_link_flush_work;
	uint32_t                ext_rate_link_flush_mask;

	/*
	 * Deferred teardown: cancel_work_sync() on ext_rate_link_flush_work
	 * may sleep, so it cannot run from the peer-destroy callback (called
	 * under driver/TA spinlocks with BH disabled). ext_rate_link_destroy_work
	 * runs the cancel, the final-flush snapshot, and the freeing of the
	 * caches below and of this struct itself, in sleepable workqueue
	 * context — see ta_ext_rate_link_destroy_work_fn().
	 */
	struct work_struct                ext_rate_link_destroy_work;

	struct wiphy           *wiphy;
	uint64_t                peer_cookie;
	bool                    is_primary_link;
	bool                    ext_rate_link_enabled;

	struct wlan_peer_tx_rate_stats  *tx_rate_stats;
	struct wlan_peer_rx_rate_stats  *rx_rate_stats;
	struct wlan_tx_link_stats        tx_link;
	struct wlan_rx_link_stats        rx_link;
	struct wlan_rate_avg             avg_tx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
	struct wlan_rate_avg             avg_rx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
	struct wlan_peer_sojourn_stats  *sojourn;
	uint8_t  link_id;
	uint8_t  primary_link_id_cached;
};

struct agent_pdev_db {
	void *pdev_obj_ptr;
	void *psoc_obj_ptr;
	uint8_t pdev_id;
	uint32_t tx_mpdu_failed[WLAN_AC_MAX];
	uint32_t tx_mpdu_total[WLAN_AC_MAX];
	int num_peers;
	spinlock_t peer_db_lock;
	struct list_head peer_db_list;
	DECLARE_BITMAP(breach_notified_mask, ATH12K_MAX_PEER_ID * BREACH_TYPE_MAX);
	// struct deter_peer_iface_stats_obj peer_stats;
};

struct agent_soc_db {
	void *psoc_obj_ptr;
	uint8_t soc_id;
	uint8_t num_pdevs;
	struct agent_pdev_db pdev_db[MAX_PDEV_LINKS_DB];
};

struct agent_telemtry_db {
	uint8_t num_socs;
	struct agent_soc_db psoc_db[MAX_SOCS_DB];
};

struct agent_rm_telemetry {
	bool app_init[RM_MAX_SERVICE];
	bool init_stats_pending[RM_MAX_SERVICE];
	bool is_container[RM_MAX_SERVICE];
	/* relay(fs) channel for main service */
	struct rchan *rfs_channel_main;
	/* delyed work for main service */
	struct delayed_work stats_work_init_main;
	/* relay(fs) channel for pmlo service */
	struct rchan *rfs_channel_pmlo;
	/* delyed work for pmlo service */
	struct delayed_work stats_work_init_pmlo;
	/* delyed work periodic for pmlo service*/
	struct delayed_work stats_work_periodic_pmlo;
	/* relay(fs) telemetry channel for deterministic scheduler*/
	struct rchan *rfs_channel_deter;
	/* delyed work for deter sched service */
	struct delayed_work stats_work_init_deter;
	/* delayed telemetry deterministic stats work periodic*/
	struct delayed_work stats_work_periodic_deter;
	/* relay(fs) channel for erp service */
	struct rchan *rfs_channel_erp;
	/* delyed work for erp service */
	struct delayed_work stats_work_init_erp;
	/* delyed work periodic for erp service*/
	struct delayed_work stats_work_periodic_erp;
	/* erp wifi sample timer */
	uint64_t erp_wifi_sample_timer;
	/* relay(fs) channel for admission control service */
	struct rchan *rfs_channel_admctrl;
	/* delayed work init for admission control service */
	struct delayed_work stats_work_init_admctrl;
	/* delayed work periodic for admission control stats */
	struct delayed_work stats_work_periodic_admctrl;
	/* relay(fs) channel for energy service */
	struct rchan *rfs_channel_energysvc;
	/* delayed work init for energy service */
	struct delayed_work stats_work_init_energysvc;
	/* delayed work periodic for energy service */
	struct delayed_work stats_work_periodic_energysvc;
	/* relay(fs) channel for QoS Optimizer service */
	struct rchan *rfs_channel_qos_optmzr;
	/* delyed work for QoS Optimizer service */
	struct delayed_work stats_work_dynamic_init_qos_optmzr;
	/* delyed work for dynamic service init */
	struct delayed_work stats_work_dynamic_init_main;
};

struct agent_rssi_rate_thresholds {
	int32_t rssi_min_threshold;
	int32_t rssi_max_threshold;
	int32_t ackrssi_min_threshold;
	int32_t ackrssi_max_threshold;
	uint32_t txrate_min_threshold;
	uint32_t txrate_max_threshold;
	uint32_t rxrate_min_threshold;
	uint32_t rxrate_max_threshold;
	uint8_t enabled_mask;
	uint32_t rssi_hysteresis;
	uint32_t rate_hysteresis;
};

struct telemetry_agent_object {
	/* RelayFS */
	uint32_t num_subbufs;
	uint32_t subbuf_size;
	/* relay(fs) telemetry channel */
	struct rchan *rfs_emesh_channel;
	struct dentry *dir_ptr;
	struct dentry *dir_emesh_ptr;
	/* delayed telemetry work periodic*/
	struct delayed_work emesh_stats_work_periodic;
	/* pdev and peer objects */
	struct agent_telemtry_db agent_db;
	uint32_t debug_mask;
	struct agent_rm_telemetry rm_telemetry;
	/* lock for agent_db */
	spinlock_t agent_lock;
	struct timer_list peer_stats_timer;
	bool peer_stats_timer_enabled;
	struct agent_rssi_rate_thresholds rssi_rate_thresh;
};

extern int register_telemetry_agent_ops(struct telemetry_agent_ops *agent_ops);
extern int unregister_telemetry_agent_ops(struct telemetry_agent_ops *agent_ops);
void telemetry_agent_stats_work(struct work_struct *work);
int telemetry_agent_register_umac_ops(void);
int telemetry_agent_init_relayfs(struct telemetry_agent_object *agent_obj);
#endif /* __TELEMETRY_AGENT_H__ */
