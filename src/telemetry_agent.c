/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: ISC
 */

#include <linux/version.h>
#include "../inc/telemetry_agent.h"
#include "../inc/telemetry_agent_sawf.h"
#include <telemetry_agent_wifi_driver_if.h>
#include "../inc/telemetry_agent_app_if.h"
#include <linux/notifier.h>
#include <linux/skbuff.h>
#include <linux/etherdevice.h>
#include <net/cfg80211.h>
#include <net/netlink.h>

#define TELEMETRY_MAC_ADDR_SIZE 6


#define WLAN_AMSDU_MAX_SUBFRAMES 64

struct telemetry_agent_object g_agent_obj;
struct telemetry_rm_main_buffer *main_stats_buffer;
struct telemetry_emesh_buffer *emesh_stats_buffer;
extern struct telemetry_agent_ops *g_agent_ops;
struct telemetry_energysvc_buffer *energysvc_stats_buffer;


static struct workqueue_struct *ta_ext_rate_link_wq;

static void
ta_migrate_sojourn_owner(struct agent_peer_db *old_primary,
			 struct agent_peer_db *new_primary,
			 u8 primary_link_id);

/**
 *   print_mac_addr: prints the mac address.
 *   @mac: pointer to the mac address
 *
 *   return pointer to string
 */
static char *print_mac_addr(const uint8_t *mac)
{
	static char buf[32] = {'\0', };
	snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	return buf;
}

void telemetry_print_mac_addr(const uint8_t *mac)
{
	ta_print_debug("Agent > %s pdev_mac: %02x:%02x:%02x:%02x:%02x:%02x",
			__func__, mac[0], mac[1], mac[2], mac[3], mac[4],
			mac[5]);
}

static void telemetry_agent_trigger_rm_init_stats(bool dynamic_init,
				struct rchan *rfs_chan) {
	int i, j, k, idx, tid;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	int num_socs = 0;
	int num_pdevs = 0;
	int num_peers = 0, num_mlo_peers = 0;
	struct agent_psoc_iface_init_obj soc_stats = {0};
	struct agent_pdev_iface_init_obj pdev_stats = {0};
	struct agent_peer_iface_init_obj peer_stats = {0};
	struct agent_msduq_info_iface_obj *msduq_info = NULL;

	struct agent_soc_init_stats *rfs_soc_stats = NULL;
	struct agent_link_init_stats *rfs_link_stats = NULL;
	struct agent_peer_init_stats *rfs_peer_stats = NULL;
	struct agent_msduq_info *rfs_msduq_info = NULL;
	struct list_head *node;

	main_stats_buffer = kzalloc(sizeof(struct telemetry_rm_main_buffer), GFP_ATOMIC);
	if (!main_stats_buffer){
		ta_print_error("Allocation for stats buffer failed");
		return;
	}

	ta_print_debug("%s: Sending init stats\n", __func__);
	memset(main_stats_buffer, 0, sizeof(struct telemetry_rm_main_buffer));
	main_stats_buffer->header.start_magic_num = 0xDEADBEAF;
	main_stats_buffer->header.stats_version = 1;
	main_stats_buffer->header.stats_type =
			(dynamic_init) ? RFS_DYNAMIC_INIT_DATA : RFS_INIT_DATA;
	main_stats_buffer->header.payload_len = sizeof(struct telemetry_rm_main_buffer);

	spin_lock_bh(&g_agent_obj.agent_lock);
	for (i = 0; i < MAX_SOCS_DB; i++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[i];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		/* call wifi driver and prepare RelayFS Message */
		if (g_agent_ops->agent_get_psoc_info(psoc_db->psoc_obj_ptr, &soc_stats))
			continue;
		rfs_soc_stats = &main_stats_buffer->init_stats.soc_stats[num_socs];
		rfs_soc_stats->soc_id = soc_stats.soc_id;
		rfs_soc_stats->num_peers = soc_stats.num_peers;

		num_pdevs = 0;

		for (j = 0; j < MAX_PDEV_LINKS_DB; j++) {
			pdev_db  = &psoc_db->pdev_db[j];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			rfs_link_stats = &rfs_soc_stats->link_stats[num_pdevs];
			if (g_agent_ops->agent_get_pdev_info(pdev_db->pdev_obj_ptr, &pdev_stats))
				continue;
			rfs_link_stats->hw_link_id = pdev_stats.link_id;
			num_peers = pdev_db->num_peers;
			num_mlo_peers = 0;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db, node);
				if ((peer_db) && (peer_db->peer_obj_ptr) &&
				    !(g_agent_ops->agent_get_peer_info(peer_db->peer_obj_ptr, &peer_stats))) {
					rfs_peer_stats = &rfs_link_stats->peer_stats[num_mlo_peers];
					memcpy(&rfs_peer_stats->mld_mac_addr[0],
							peer_stats.peer_mld_mac, 6);
					rfs_peer_stats->ifindex = peer_stats.ifindex;
					memcpy(&rfs_peer_stats->link_mac_addr[0],
							peer_stats.peer_link_mac, 6);
                    /* T2LM Info */
					for(idx = 0; idx < MAX_T2LM_INFO; idx++) {
						switch (peer_stats.t2lm_info[idx].direction) {
						case T2LM_BIDI_DIRECTION:
							rfs_peer_stats->t2lm_info[idx].direction =
											WLAN_VENDOR_T2LM_BIDI_DIRECTION;
							break;
						case T2LM_DOWNLINK_DIRECTION:
							rfs_peer_stats->t2lm_info[idx].direction =
											WLAN_VENDOR_T2LM_DOWNLINK_DIRECTION;
							break;
						case T2LM_UPLINK_DIRECTION:
							rfs_peer_stats->t2lm_info[idx].direction =
											WLAN_VENDOR_T2LM_UPLINK_DIRECTION;
							break;
						default:
							rfs_peer_stats->t2lm_info[idx].direction =
											WLAN_VENDOR_T2LM_INVALID_DIRECTION;
							break;
						}
						rfs_peer_stats->t2lm_info[idx].default_link_mapping =
							peer_stats.t2lm_info[idx].default_link_mapping;

						for (tid = 0; tid < NUM_TIDS; tid++) {
							rfs_peer_stats->t2lm_info[idx].tid_present[tid] =
								peer_stats.t2lm_info[idx].t2lm_provisioned_links[tid];
						}
					}

					rfs_peer_stats->is_assoc_link = peer_stats.is_assoc_link;
					rfs_peer_stats->chan_bw = peer_stats.bw;
					rfs_peer_stats->chan_freq = peer_stats.freq;

					memcpy(&rfs_peer_stats->tx_mcs_nss_map,
					       &peer_stats.caps.tx_mcs_nss_map,
					       (sizeof(uint32_t) * WLAN_VENDOR_EHTCAP_TXRX_MCS_NSS_IDX_MAX));

					memcpy(&rfs_peer_stats->rx_mcs_nss_map,
					       &peer_stats.caps.rx_mcs_nss_map,
					       (sizeof(uint32_t) * WLAN_VENDOR_EHTCAP_TXRX_MCS_NSS_IDX_MAX));
					rfs_peer_stats->ieee_link_id = peer_stats.ieee_link_id;
					rfs_peer_stats->vdev_id = peer_stats.vdev_id;
					memcpy(&rfs_peer_stats->ap_mld_addr[0],
						peer_stats.ap_mld_addr, 6);
					rfs_peer_stats->disabled_link_bitmap = peer_stats.disabled_link_bitmap;
					rfs_peer_stats->peer_flags = peer_stats.peer_flags;
					rfs_peer_stats->phymode = peer_stats.phymode;

					for (k = 0; k < SAWF_MAX_QUEUES; k++) {
						rfs_msduq_info = &rfs_peer_stats->msduq[k];
						msduq_info = &peer_stats.msduq_info[k];

						rfs_msduq_info->is_used = msduq_info->is_used;
						rfs_msduq_info->svc_id = msduq_info->svc_id;
						rfs_msduq_info->svc_type = msduq_info->svc_type;
						rfs_msduq_info->svc_tid = msduq_info->svc_tid;
						rfs_msduq_info->svc_ac = msduq_info->svc_ac;
						rfs_msduq_info->priority = msduq_info->priority;
						rfs_msduq_info->service_interval = msduq_info->service_interval;
						rfs_msduq_info->burst_size = msduq_info->burst_size;
						rfs_msduq_info->min_throughput = msduq_info->min_throughput;
						rfs_msduq_info->delay_bound = msduq_info->delay_bound;
						rfs_msduq_info->mark_metadata = msduq_info->mark_metadata;
					}
					num_mlo_peers++;
				}

				if (num_mlo_peers >= MAX_PEERS)
					break;

			} /* peer */

			spin_unlock_bh(&pdev_db->peer_db_lock);
			rfs_link_stats->num_peers = num_mlo_peers;
			num_pdevs++;
		} /* pdev */
		rfs_soc_stats->num_links = num_pdevs;
		num_socs++;
	} /* soc */
	spin_unlock_bh(&g_agent_obj.agent_lock);

	main_stats_buffer->init_stats.num_soc = num_socs;
	main_stats_buffer->end_magic_num = 0xBEAFDEAD;
	if (rfs_chan != NULL) {
		ta_print_debug("%s: Writing init stats to RFS: %s\n", __func__, rfs_chan->base_filename);
		relay_write(rfs_chan, main_stats_buffer,
			sizeof(struct telemetry_rm_main_buffer));
		relay_flush(rfs_chan);
	} else {
		relay_write(g_agent_obj.rm_telemetry.rfs_channel_main, main_stats_buffer,
			sizeof(struct telemetry_rm_main_buffer));
		relay_flush(g_agent_obj.rm_telemetry.rfs_channel_main);
	}
	kfree(main_stats_buffer);
}

void telemetry_emesh_stats_work_periodic(struct work_struct *work)
{
	int i, j;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	int num_socs = 0;
	int num_pdevs = 0;
	int num_peers = 0;
	struct emesh_link_iface_stats_obj pdev_stats = {0};
	struct emesh_peer_iface_stats_obj peer_stats = {0};

	struct emesh_soc_stats *rfs_soc_stats = NULL;
	struct emesh_link_stats *rfs_link_stats = NULL;
	struct emesh_peer_stats *rfs_peer_stats = NULL;
	struct list_head *node;

	memset(emesh_stats_buffer, 0, sizeof(struct telemetry_emesh_buffer));
	emesh_stats_buffer->header.start_magic_num = 0xDEADEEEE;
	emesh_stats_buffer->header.stats_version = 1;
	emesh_stats_buffer->header.stats_type = RFS_STATS_DATA;
	emesh_stats_buffer->header.payload_len = sizeof(struct telemetry_emesh_buffer);

	ta_print_debug("Agent > %s len: %d\n", __func__,
			emesh_stats_buffer->header.payload_len);

	spin_lock_bh(&g_agent_obj.agent_lock);
	for (i = 0; i < MAX_SOCS_DB; i++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[i];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		rfs_soc_stats = &emesh_stats_buffer->relayfs_stats.soc_stats[num_socs];
		num_pdevs = 0;

		for (j = 0; j < MAX_PDEV_LINKS_DB; j++) {
			pdev_db = &psoc_db->pdev_db[j];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			rfs_link_stats = &rfs_soc_stats->link_stats[num_pdevs];
			g_agent_ops->agent_get_emesh_pdev_stats(pdev_db->pdev_obj_ptr, &pdev_stats);
			rfs_link_stats->link_idle_airtime = pdev_stats.link_idle_airtime;
			memcpy(&rfs_link_stats->link_mac[0],
			       pdev_stats.link_mac,6);
			num_peers = 0;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db, node);
				if ((peer_db) && (peer_db->peer_obj_ptr) &&
				    !(g_agent_ops->agent_get_emesh_peer_stats(peer_db->peer_obj_ptr, &peer_stats)))
				{
					rfs_peer_stats = &rfs_link_stats->peer_stats[num_peers];
					memcpy(&rfs_peer_stats->peer_link_mac[0],
				    	peer_stats.peer_link_mac, 6);
					memcpy(rfs_peer_stats->tx_airtime_consumption,
					       peer_stats.tx_airtime_consumption,
					       sizeof(rfs_peer_stats->tx_airtime_consumption));
					num_peers++;
				}
			} /* peer */
			spin_unlock_bh(&pdev_db->peer_db_lock);
			rfs_link_stats->num_peers = num_peers;
			num_pdevs++;
		} /* pdev */
		rfs_soc_stats->num_links = num_pdevs;
		num_socs++;
	} /* soc */
	spin_unlock_bh(&g_agent_obj.agent_lock);

	emesh_stats_buffer->relayfs_stats.num_soc = num_socs;
	emesh_stats_buffer->end_magic_num = 0xEEEEDEAD;
	relay_write(g_agent_obj.rfs_emesh_channel, emesh_stats_buffer,
			sizeof(struct telemetry_emesh_buffer));
	relay_flush(g_agent_obj.rfs_emesh_channel);
	schedule_delayed_work(&g_agent_obj.emesh_stats_work_periodic, msecs_to_jiffies(STATS_FREQUENCY));
}

#ifdef TELEMETRY_AGENT_256M
static inline bool telemetry_agent_send_init_stats(void)
{
	return false;
}
#else /* TELEMETRY_AGENT_256M */
static inline bool telemetry_agent_send_init_stats(void)
{
	return true;
}

#endif /* TELEMETRY_AGENT_256M */

static inline void telemetry_agent_notify_host_event(enum agent_notification_event event,
						     int service_id,
						     uint8_t category)
{
	if (g_agent_ops->agent_notify_host_event)
		g_agent_ops->agent_notify_host_event(event, service_id, category);
}


void telemetry_agent_stats_work_init_main(struct work_struct *work) {
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
	wlan_cfg80211_t2lm_app_reply_generic_response(NULL, 1, RM_MAIN_SERVICE);
#else
	if (g_agent_obj.rm_telemetry.app_init[RM_MAIN_SERVICE])
		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_INIT,
						  RM_MAIN_SERVICE, 1);
	else if (g_agent_obj.rm_telemetry.app_init[RM_ENERGY_SERVICE])
		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_INIT,
						  RM_ENERGY_SERVICE, 1);
	else if (g_agent_obj.rm_telemetry.app_init[RM_ERP_SERVICE])
		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_INIT,
						  RM_ERP_SERVICE, 1);
	else {
		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_DEINIT,
						  RM_MAIN_SERVICE, 1);

		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_DEINIT,
						  RM_ENERGY_SERVICE, 1);
		telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_DEINIT,
						  RM_ERP_SERVICE, 1);
	}
#endif

	if (!telemetry_agent_send_init_stats()) {
		ta_print_debug("Agent > %s Init Stats Skipped - Minimal Mode\n",
				__func__);
		return;
	}

	/* Send Relayfs init stats to RM */
	telemetry_agent_trigger_rm_init_stats(false, NULL);

	if (g_agent_obj.rm_telemetry.app_init[RM_ENERGY_SERVICE])
		schedule_delayed_work(&g_agent_obj.rm_telemetry.stats_work_periodic_energysvc, msecs_to_jiffies(STATS_FREQUENCY));
}

void telemetry_agent_stats_work_dynamic_init_main(struct work_struct *work) {

	if (!telemetry_agent_send_init_stats()) {
		ta_print_debug("Agent > %s Init Stats Skipped - Minimal Mode\n",
				__func__);
		return;
	}

	/* Send Relayfs init stats to RM */
	telemetry_agent_trigger_rm_init_stats(true, NULL);
}

void telemetry_agent_stats_work_init_energysvc(struct work_struct *work)
{
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
	wlan_cfg80211_t2lm_app_reply_generic_response(NULL, 1, RM_ENERGY_SERVICE);
#else
	telemetry_agent_notify_host_event(AGENT_NOTIFY_EVENT_INIT,
					  RM_ENERGY_SERVICE, 1);

	if (g_agent_obj.rm_telemetry.is_container[RM_ENERGY_SERVICE]) {
		/* Since for container case there is no RM_MAIN_SERVICE init
		 * received in driver, init stats will not be triggered.
		 * Mark init stats to be sent for container before starting
		 * periodic stats update.
		 */
		g_agent_obj.rm_telemetry.init_stats_pending[RM_ENERGY_SERVICE] = false;
	} else {
		/* Init stats for non-container case are sent on RM_MAIN_SERVICE
		 * app init received.
		 */
		g_agent_obj.rm_telemetry.init_stats_pending[RM_ENERGY_SERVICE] = true;
	}

	if (g_agent_obj.rm_telemetry.app_init[RM_ENERGY_SERVICE])
		schedule_delayed_work(&g_agent_obj.rm_telemetry.stats_work_periodic_energysvc, msecs_to_jiffies(STATS_FREQUENCY));
#endif
	return;
}

void telemetry_agent_stats_work_periodic_energysvc(struct work_struct *work)
{
	int num_socs = 0, num_pdevs = 0, num_peers = 0;

	int psoc_idx, pdev_idx;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	struct agent_link_iface_stats_obj pdev_stats = {0};
	struct agent_peer_iface_stats_obj peer_stats = {0};
	struct emesh_peer_iface_stats_obj peer_stats_tx = {0};

	struct energysvc_soc_stats *rfs_soc_stats = NULL;
	struct energysvc_link_stats *rfs_link_stats = NULL;
	struct energysvc_peer_stats *rfs_peer_stats = NULL;
	struct list_head *node;

	if (!g_agent_obj.rm_telemetry.init_stats_pending[RM_ENERGY_SERVICE]) {
		telemetry_agent_trigger_rm_init_stats(false,
			g_agent_obj.rm_telemetry.rfs_channel_energysvc);
		g_agent_obj.rm_telemetry.init_stats_pending[RM_ENERGY_SERVICE] = true;
		goto restart_wq;
	}

	memset(energysvc_stats_buffer, 0, sizeof(struct telemetry_energysvc_buffer));
	energysvc_stats_buffer->header.start_magic_num = 0xDEADBEAF;
	energysvc_stats_buffer->header.stats_version = 1;
	energysvc_stats_buffer->header.stats_type = RFS_STATS_DATA;
	energysvc_stats_buffer->header.payload_len = sizeof(struct telemetry_energysvc_buffer);

	ta_print_debug("Agent > %s len: %d\n", __func__,
			energysvc_stats_buffer->header.payload_len);

	spin_lock_bh(&g_agent_obj.agent_lock);
	for (psoc_idx = 0; psoc_idx < MAX_SOCS_DB; psoc_idx++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[psoc_idx];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		rfs_soc_stats = &energysvc_stats_buffer->relayfs_stats.soc_stats[num_socs];
		rfs_soc_stats->soc_id = psoc_db->soc_id;

		num_pdevs = 0;
		for (pdev_idx = 0; pdev_idx < MAX_PDEV_LINKS_DB; pdev_idx++) {
			pdev_db = &psoc_db->pdev_db[pdev_idx];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			rfs_link_stats = &rfs_soc_stats->link_stats[num_pdevs];
			if (g_agent_ops->agent_get_pdev_stats(pdev_db->pdev_obj_ptr, &pdev_stats))
				continue;
			rfs_link_stats->hw_link_id = pdev_stats.link_id;
			memcpy(rfs_link_stats->available_airtime,
				pdev_stats.available_airtime,
				sizeof(rfs_link_stats->available_airtime));
			memcpy(rfs_link_stats->link_airtime,
				pdev_stats.link_airtime,
				sizeof(rfs_link_stats->link_airtime));
			rfs_link_stats->freetime = pdev_stats.freetime;
			rfs_link_stats->freq = pdev_stats.freq;

			rfs_link_stats->is_mon_enabled = pdev_stats.is_mon_enabled;

			num_peers = 0;
			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db, node);
				memset(&peer_stats, 0, sizeof(struct agent_peer_iface_stats_obj));
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
				if ((peer_db) && (peer_db->peer_obj_ptr) &&
				    !(g_agent_ops->agent_get_peer_stats(peer_db->peer_id,
									peer_db->psoc_obj_ptr,
									peer_db->hw_link_id, &peer_stats)) &&
				    !(g_agent_ops->agent_get_emesh_peer_stats(peer_db->peer_obj_ptr, &peer_stats_tx)))
#else
				if ((peer_db) && (peer_db->peer_obj_ptr) &&
				    !(g_agent_ops->agent_get_peer_stats(peer_db->peer_id,
									peer_db->psoc_obj_ptr,
									 peer_db->hw_link_id, &peer_stats)))
#endif
				{
					rfs_peer_stats = &rfs_link_stats->peer_stats[num_peers];
					memcpy(&rfs_peer_stats->peer_mld_mac[0], peer_stats.peer_mld_mac, 6);
					memcpy(&rfs_peer_stats->peer_link_mac[0], peer_stats.peer_link_mac, 6);
					memcpy(rfs_peer_stats->airtime_consumption,
						peer_stats.airtime_consumption,
						sizeof(rfs_peer_stats->airtime_consumption));
					memcpy(rfs_peer_stats->tx_airtime_consumption,
						peer_stats.tx_airtime_consumption,
						sizeof(rfs_peer_stats->tx_airtime_consumption));
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
					memcpy(rfs_peer_stats->tx_airtime_consumption,
						peer_stats_tx.tx_airtime_consumption,
						sizeof(rfs_peer_stats->tx_airtime_consumption));
#endif
					rfs_peer_stats->sla_mask = peer_stats.sla_mask;
#ifndef WLAN_CONFIG_TELEMETRY_AGENT
					rfs_peer_stats->snr = peer_stats.rssi;
#endif
					num_peers++;
				}

				if (num_peers >= MAX_PEERS)
					break;
			} /* peer */
			spin_unlock_bh(&pdev_db->peer_db_lock);
			rfs_link_stats->num_peers = num_peers;
			num_pdevs++;
		} /* pdev */
		rfs_soc_stats->num_links = num_pdevs;
		num_socs++;
	} /* soc */
	spin_unlock_bh(&g_agent_obj.agent_lock);

	energysvc_stats_buffer->relayfs_stats.num_soc = num_socs;
	energysvc_stats_buffer->end_magic_num = 0xBEAFDEAD;
	relay_write(g_agent_obj.rm_telemetry.rfs_channel_energysvc, energysvc_stats_buffer,
			sizeof(struct telemetry_energysvc_buffer));
	relay_flush(g_agent_obj.rm_telemetry.rfs_channel_energysvc);

restart_wq:
	schedule_delayed_work(&g_agent_obj.rm_telemetry.stats_work_periodic_energysvc, msecs_to_jiffies(STATS_FREQUENCY));
	return;
}

static void telemetry_agent_rm_get_delayed_work_info(struct rchan **rfs_channel,
						struct delayed_work **work_init,
						struct delayed_work **work_periodic,
						struct delayed_work **work_dynamic_init,
						uint8_t service_id,
						bool is_container_app)
{
	*work_dynamic_init =
		&g_agent_obj.rm_telemetry.stats_work_dynamic_init_main;
	switch(service_id) {
		case RM_MAIN_SERVICE:
		{
			*rfs_channel = g_agent_obj.rm_telemetry.rfs_channel_main;
			*work_init = &g_agent_obj.rm_telemetry.stats_work_init_main;
			*work_periodic = NULL;
			break;
		}
		case RM_ENERGY_SERVICE:
		{
			*rfs_channel = g_agent_obj.rm_telemetry.rfs_channel_energysvc;
			*work_init = &g_agent_obj.rm_telemetry.stats_work_init_energysvc;
			g_agent_obj.rm_telemetry.is_container[RM_ENERGY_SERVICE] =
				is_container_app;
			*work_periodic = &g_agent_obj.rm_telemetry.stats_work_periodic_energysvc;
			break;
		}
		default:
		{
			*rfs_channel = NULL;
			*work_init = NULL;
			*work_periodic = NULL;
		}
	}
	return;
}

static void telemetry_agent_rm_get_service_data(int service_id, uint64_t service_data)
{
	if (service_id == RM_ERP_SERVICE)
		g_agent_obj.rm_telemetry.erp_wifi_sample_timer = service_data;
}

void telemetry_agent_notify_app_init(enum agent_notification_event event, int service_id,
				     uint64_t service_data)
{
	struct rchan *rfs_channel;
	struct delayed_work *work_init;
	struct delayed_work *work_periodic;
	struct delayed_work *work_dynamic_init;
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
	uint8_t id;
#endif

	ta_print_debug("Agent> %s event: %d for service %d \n", __func__, event, service_id);

	if (service_id >= RM_MAX_SERVICE) {
		ta_print_error("%s: service_id %d out of range (max %d)\n",
			       __func__, service_id, RM_MAX_SERVICE);
		return;
	}

	switch(event) {
		case AGENT_NOTIFY_EVENT_INIT:
			telemetry_agent_rm_get_service_data(service_id, service_data);
			g_agent_obj.rm_telemetry.app_init[service_id] = 1;

			telemetry_agent_rm_get_delayed_work_info(&rfs_channel, &work_init,
					&work_periodic, &work_dynamic_init, service_id, false);

			if (work_init)
				schedule_delayed_work(work_init, msecs_to_jiffies(STATS_FREQUENCY));
			break;
		case AGENT_NOTIFY_EVENT_DEINIT:
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
			/*Deinit is explicitly called for RM_MAIN_SERVICE.
			 *Deinit all the initialized services too*/
			for (id = 0; id < RM_MAX_SERVICE; id++) {
				telemetry_agent_rm_get_delayed_work_info(&rfs_channel,
									 &work_init,
									 &work_periodic,
									 &work_dynamic_init,
									 id, false);
				g_agent_obj.rm_telemetry.app_init[id] = 0;
				if (rfs_channel)
					relay_reset(rfs_channel);
				if (work_init)
					cancel_delayed_work_sync(work_init);
				if (work_dynamic_init)
					cancel_delayed_work_sync(work_dynamic_init);
				if (work_periodic)
					cancel_delayed_work_sync(work_periodic);
			}
#else
			telemetry_agent_rm_get_delayed_work_info(&rfs_channel,
								 &work_init,
								 &work_periodic,
								 &work_dynamic_init,
								 service_id, false);
			g_agent_obj.rm_telemetry.app_init[service_id] = 0;
			if (rfs_channel)
				relay_reset(rfs_channel);
			if (work_init)
				cancel_delayed_work_sync(work_init);
			if (work_dynamic_init)
				cancel_delayed_work_sync(work_dynamic_init);
			if (work_periodic)
				cancel_delayed_work_sync(work_periodic);
#endif
			break;
		default:
			break;
	}
	return;
}

void telemetry_agent_notifiy_emesh_init_deinit(enum agent_notification_event event)
{
        ta_print_debug("Agent> %s event: %d\n", __func__, event);
        switch(event) {
                case AGENT_NOTIFY_EVENT_INIT:
                        schedule_delayed_work(&g_agent_obj.emesh_stats_work_periodic, msecs_to_jiffies(STATS_FREQUENCY));
                        break;
                case AGENT_NOTIFY_EVENT_DEINIT:
                        relay_reset(g_agent_obj.rfs_emesh_channel);
                        cancel_delayed_work_sync(&g_agent_obj.emesh_stats_work_periodic);
                        break;
                default:
                        break;
        }
        return;
}

void telemetry_agent_dynamic_app_init_deinit_notify(
				     enum agent_notification_event event,
				     int service_id,
				     uint64_t service_data,
				     bool is_container_app)
{
	struct rchan *rfs_channel;
	struct delayed_work *work_init;
	struct delayed_work *work_periodic;
	struct delayed_work *work_dynamic_init;

	ta_print_debug("Agent> %s event: %d for service %d \n", __func__, event, service_id);

	if (service_id >= RM_MAX_SERVICE) {
		ta_print_error("%s: service_id %d out of range (max %d)\n",
			       __func__, service_id, RM_MAX_SERVICE);
		return;
	}

	switch(event) {
		case AGENT_NOTIFY_EVENT_INIT:
			telemetry_agent_rm_get_service_data(service_id, service_data);
			g_agent_obj.rm_telemetry.app_init[service_id] = 1;
			telemetry_agent_rm_get_delayed_work_info(&rfs_channel, &work_init,
					&work_periodic, &work_dynamic_init, service_id, is_container_app);

			if (rfs_channel)
				relay_reset(rfs_channel);

			if (work_periodic)
				cancel_delayed_work_sync(work_periodic);

			if (work_init)
				schedule_delayed_work(work_init,
						msecs_to_jiffies(STATS_FREQUENCY));

			if (work_dynamic_init)
				schedule_delayed_work(work_dynamic_init,
						msecs_to_jiffies(STATS_FREQUENCY));
			break;
		case AGENT_NOTIFY_EVENT_DEINIT:
			telemetry_agent_rm_get_delayed_work_info(&rfs_channel,
								 &work_init,
								 &work_periodic,
								 &work_dynamic_init,
								 service_id, is_container_app);
			g_agent_obj.rm_telemetry.app_init[service_id] = 0;
			if (rfs_channel)
				relay_reset(rfs_channel);
			if (work_init)
				cancel_delayed_work_sync(work_init);
			if (work_dynamic_init)
				cancel_delayed_work_sync(work_dynamic_init);
			if (work_periodic)
				cancel_delayed_work_sync(work_periodic);
			break;
		default:
			break;
	}
	return;
}

static int remove_buf_file_handler(struct dentry *dentry)
{
	debugfs_remove(dentry);
	return 0;
}

static struct dentry *create_buf_file_handler(const char *filename,
		struct dentry *parent,
		umode_t mode,
		struct rchan_buf *buf,
		int *is_global)
{
	struct dentry *buf_file;

	buf_file = debugfs_create_file(filename, mode, parent, buf,
			&relay_file_operations);
	if (IS_ERR(buf_file))
		return NULL;

	*is_global = 1;
	return buf_file;
}

static struct rchan_callbacks rfs_telemetry_agent_cb = {
	.create_buf_file = create_buf_file_handler,
	.remove_buf_file = remove_buf_file_handler,
};

static inline int telemetry_agent_init_relayfs_basic(struct telemetry_agent_object *agent_obj)
{
	size_t subbuf_size = sizeof(struct telemetry_rm_main_buffer) + 1000;

	agent_obj->dir_ptr = debugfs_create_dir("qca_telemetry", NULL);
	if (agent_obj->dir_ptr == NULL)
		return -EPERM;

	return STATUS_SUCCESS;
}

#ifdef TELEMETRY_AGENT_256M
static inline int telemetry_agent_init_relayfs_enhanched(struct telemetry_agent_object *agent_obj)
{
	return STATUS_SUCCESS;
}
#else /* TELEMETRY_AGENT_256M */
static inline int telemetry_agent_init_relayfs_enhanched(struct telemetry_agent_object *agent_obj)
{

	size_t subbuf_size = sizeof(struct telemetry_rm_main_buffer) + 1000;

	agent_obj->rm_telemetry.rfs_channel_main = relay_open("main_telemetry_agent",
			agent_obj->dir_ptr,
			subbuf_size, RM_MAIN_MAX_SUB_BUFFERS,
			&rfs_telemetry_agent_cb, NULL);
	if (!agent_obj->rm_telemetry.rfs_channel_main) {
		return -EPERM;
	}

	agent_obj->rm_telemetry.rfs_channel_energysvc = relay_open("energysvc_telemetry_agent",
			agent_obj->dir_ptr,
			subbuf_size, ENERGY_SVC_MAX_SUB_BUFFERS,
			&rfs_telemetry_agent_cb, NULL);

	if (!agent_obj->rm_telemetry.rfs_channel_energysvc) {
		return -EPERM;
	}

	agent_obj->dir_emesh_ptr = debugfs_create_dir("qca_emesh_stats", NULL);
	if (agent_obj->dir_emesh_ptr == NULL){
		return -EPERM;
	}

	agent_obj->rfs_emesh_channel = relay_open("telemetry_agent",
			agent_obj->dir_emesh_ptr,
			(sizeof(struct telemetry_emesh_buffer) + 1000), EMESH_MAX_SUB_BUFFERS,
			&rfs_telemetry_agent_cb, NULL);
	if (!agent_obj->rfs_emesh_channel) {
		return -EPERM;
	}

	return STATUS_SUCCESS;
}
#endif /* TELEMETRY_AGENT_256M */

int telemetry_agent_deinit_relayfs(struct telemetry_agent_object *agent_obj)
{
	if (g_agent_obj.rm_telemetry.rfs_channel_main)
		relay_close(g_agent_obj.rm_telemetry.rfs_channel_main);

	if (g_agent_obj.rm_telemetry.rfs_channel_energysvc)
		relay_close(g_agent_obj.rm_telemetry.rfs_channel_energysvc);

	debugfs_remove_recursive(g_agent_obj.dir_ptr);
	g_agent_obj.dir_ptr = NULL;

	if (g_agent_obj.rfs_emesh_channel) {
		relay_close(g_agent_obj.rfs_emesh_channel);
	}

	debugfs_remove_recursive(g_agent_obj.dir_emesh_ptr);
	g_agent_obj.dir_emesh_ptr = NULL;

	return STATUS_SUCCESS;
}

int telemetry_agent_init_relayfs(struct telemetry_agent_object *agent_obj)
{
	if(telemetry_agent_init_relayfs_basic(agent_obj) != STATUS_SUCCESS) {
		telemetry_agent_deinit_relayfs(agent_obj);
		return -EPERM;
	}

	if(telemetry_agent_init_relayfs_enhanched(agent_obj) != STATUS_SUCCESS) {
		telemetry_agent_deinit_relayfs(agent_obj);
		return -EPERM;
	}
	return STATUS_SUCCESS;
}

static int telemetry_agent_psoc_create_handler(void *arg, struct agent_psoc_obj *psoc_obj)
{
	int status = STATUS_SUCCESS;
	int soc_idx;
	struct agent_soc_db *psoc_db;

	ta_print_debug("Agent> %s: psoc: %p psoc_id: %d\n",__func__,
			psoc_obj->psoc_back_pointer, psoc_obj->psoc_id);
	if (psoc_obj->psoc_id >= MAX_SOCS_DB)
		return STATUS_FAIL;

	spin_lock_bh(&g_agent_obj.agent_lock);
	soc_idx = psoc_obj->psoc_id;
	psoc_db = &g_agent_obj.agent_db.psoc_db[soc_idx];
	psoc_db->psoc_obj_ptr = psoc_obj->psoc_back_pointer;
	psoc_db->soc_id = psoc_obj->psoc_id;
	psoc_db->num_pdevs = 0;

	ta_print_debug("AgentDB> %s: psoc: %p psoc_id: %d\n",__func__,
			psoc_db->psoc_obj_ptr, psoc_db->soc_id);
	g_agent_obj.agent_db.num_socs++;
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return status;
}


static int telemetry_agent_pdev_create_handler(void *arg, struct agent_pdev_obj *pdev_obj)

{
	int status = STATUS_SUCCESS;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	int pdev_idx;

	if (pdev_obj->psoc_id >= MAX_SOCS_DB)
		return STATUS_FAIL;
#ifndef WLAN_CONFIG_TELEMETRY_AGENT
	if (pdev_obj->pdev_id >= MAX_PDEV_LINKS_DB)
		return STATUS_FAIL;
#endif

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[pdev_obj->psoc_id];
	if (!psoc_db->psoc_obj_ptr) {
		ta_print_error("%s: pdev DB create fail as psoc DB not created for soc_id %d\n",
				__func__, pdev_obj->psoc_id);
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}
#ifdef WLAN_CONFIG_TELEMETRY_AGENT
	pdev_idx = psoc_db->num_pdevs;
#else
	pdev_idx = pdev_obj->pdev_id;
#endif
	if (pdev_idx >= MAX_PDEV_LINKS_DB) {
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}
	pdev_db  = &psoc_db->pdev_db[pdev_idx];

	ta_print_debug("Agent> %s: psoc: %p psoc_id: %d pdev: %p pdev_id: %d\n",__func__,
			pdev_obj->psoc_back_pointer, pdev_obj->psoc_id,
			pdev_obj->pdev_back_pointer, pdev_obj->pdev_id);

	pdev_db->psoc_obj_ptr =  pdev_obj->psoc_back_pointer;
	pdev_db->pdev_obj_ptr = pdev_obj->pdev_back_pointer;
	pdev_db->pdev_id = pdev_idx;
	pdev_db->num_peers = 0;

	spin_lock_init(&pdev_db->peer_db_lock);
	INIT_LIST_HEAD(&(pdev_db->peer_db_list));

	ta_print_debug("AgentDB> %s: psoc: %p psoc_id: %d pdev: %p pdev_id: %d\n",__func__,
			pdev_db->psoc_obj_ptr , pdev_obj->psoc_id,
			pdev_db->pdev_obj_ptr, pdev_db->pdev_id);
	psoc_db->num_pdevs++;
#if 0
	char buffer[200] = {'\0', };
	snprintf(buffer, sizeof(buffer), "Agent> %s: psoc: %p psoc_id: %d pdev: %p pdev_id: %d\n",__func__,
			pdev_obj->psoc_back_pointer, pdev_obj->psoc_id,
			pdev_obj->pdev_back_pointer, pdev_obj->pdev_id
			);

	relay_write(g_agent_obj.rfs_channel, &buffer[0], strlen(buffer));
#endif

	spin_unlock_bh(&g_agent_obj.agent_lock);
	return status;
}

void telemtry_get_telemetry_tx_peer_stats(struct agent_peer_db *peer_db,
					  struct agent_peer_tx_ext_stats *raw_peer_stats)
{
	if (g_agent_ops && g_agent_ops->agent_get_peer_tx_stats)
		g_agent_ops->agent_get_peer_tx_stats(peer_db,
						     (void *)raw_peer_stats);
}

void telemetry_compute_peer_tx_stats(struct agent_peer_db *peer_db,
				     struct agent_peer_tx_ext_stats *raw_peer_stats)
{
	uint64_t last_tx_bytes, temp_avg_throughput_cal;
	uint64_t last_total_retry_count, last_retry_count, curr_tx_cnt;
	int pkt_type_index, mcs_index;

	last_total_retry_count = raw_peer_stats->total_retries -
			peer_db->peer_stats.raw_peer_stats.total_retries;
	last_retry_count = raw_peer_stats->retries -
			peer_db->peer_stats.raw_peer_stats.retries;
	curr_tx_cnt = raw_peer_stats->tx_cnt -
			peer_db->peer_stats.raw_peer_stats.tx_cnt;

	peer_db->peer_stats.derived_peer_stats.avg_counter++;

	last_tx_bytes = peer_db->peer_stats.raw_peer_stats.tx_bytes;
	peer_db->peer_stats.raw_peer_stats.tx_bytes = raw_peer_stats->tx_bytes;
	peer_db->peer_stats.derived_peer_stats.eg_rate = raw_peer_stats->tx_bytes - last_tx_bytes;

	peer_db->peer_stats.raw_peer_stats.tx_cnt = raw_peer_stats->tx_cnt;
	peer_db->peer_stats.raw_peer_stats.avg_ack_rssi = raw_peer_stats->avg_ack_rssi;
	peer_db->peer_stats.raw_peer_stats.tx_failed = raw_peer_stats->tx_failed;
	peer_db->peer_stats.raw_peer_stats.retries = raw_peer_stats->retries;
	peer_db->peer_stats.raw_peer_stats.total_retries = raw_peer_stats->total_retries;
	peer_db->peer_stats.derived_peer_stats.eg_rate = raw_peer_stats->tx_bytes - last_tx_bytes;
	peer_db->peer_stats.derived_peer_stats.avg_counter++;

	if (peer_db->peer_stats.derived_peer_stats.avg_counter == 1) {
		peer_db->peer_stats.derived_peer_stats.min_throughput =
		peer_db->peer_stats.derived_peer_stats.eg_rate;
		peer_db->peer_stats.derived_peer_stats.max_throughput =
		peer_db->peer_stats.derived_peer_stats.eg_rate;
	}
	if (peer_db->peer_stats.derived_peer_stats.eg_rate <
		peer_db->peer_stats.derived_peer_stats.min_throughput) {
		peer_db->peer_stats.derived_peer_stats.min_throughput =
		peer_db->peer_stats.derived_peer_stats.eg_rate;
	}
	if (peer_db->peer_stats.derived_peer_stats.eg_rate >
		peer_db->peer_stats.derived_peer_stats.max_throughput) {
		peer_db->peer_stats.derived_peer_stats.max_throughput =
		peer_db->peer_stats.derived_peer_stats.eg_rate;
	}

	temp_avg_throughput_cal = peer_db->peer_stats.derived_peer_stats.avg_throughput *
				  (peer_db->peer_stats.derived_peer_stats.avg_counter - 1);

	peer_db->peer_stats.derived_peer_stats.avg_throughput = div_u64((temp_avg_throughput_cal +
					 peer_db->peer_stats.derived_peer_stats.eg_rate),
					 peer_db->peer_stats.derived_peer_stats.avg_counter);

	for (pkt_type_index = 0; pkt_type_index < TELEMETRY_DOT11_MAX; pkt_type_index++) {
		for (mcs_index = 0; mcs_index < TELEMETRY_MAX_MCS; mcs_index++) {
			peer_db->peer_stats.raw_peer_stats.packet_type[pkt_type_index].mcs_count[mcs_index] =
			raw_peer_stats->packet_type[pkt_type_index].mcs_count[mcs_index];
		}
	}

	peer_db->peer_stats.peer_per_retries_stats.packet_error_rate =
		div_u64((last_total_retry_count * 100),
			(last_total_retry_count + curr_tx_cnt));
	peer_db->peer_stats.peer_per_retries_stats.retries_percentage =
		div_u64((last_retry_count * 100),
			 curr_tx_cnt);
}

void telemetry_extract_and_detect_peer_breach(struct agent_peer_db *peer_db)
{
	struct agent_peer_tx_ext_stats *raw_peer_stats;
	struct telemetry_pkt_type *curr_mcs_packet_type;
	uint8_t pkt_type_index, mcs_index;
	uint32_t threshold;
	bool mcs_breach = false;
	uint32_t mcs_min_threshold;
	uint32_t mcs_max_threshold;
	uint32_t min_thruput_rate;
	uint32_t max_thruput_rate;

	raw_peer_stats = kzalloc(sizeof(*raw_peer_stats), GFP_ATOMIC);
	if (!raw_peer_stats)
		return;

	curr_mcs_packet_type = kzalloc(sizeof(*curr_mcs_packet_type) * TELEMETRY_DOT11_MAX, GFP_ATOMIC);
	if (!curr_mcs_packet_type) {
		kfree(raw_peer_stats);
		return;
	}

	telemtry_get_telemetry_tx_peer_stats(peer_db, raw_peer_stats);

	telemetry_compute_peer_tx_stats(peer_db, raw_peer_stats);

	for (pkt_type_index = 0; pkt_type_index < TELEMETRY_DOT11_MAX; pkt_type_index++) {
		for (mcs_index = 0; mcs_index < TELEMETRY_MAX_MCS; mcs_index++) {
			curr_mcs_packet_type[pkt_type_index].mcs_count[mcs_index] =
			raw_peer_stats->packet_type[pkt_type_index].mcs_count[mcs_index] -
			peer_db->peer_stats.raw_peer_stats.packet_type[pkt_type_index].mcs_count[mcs_index];
		}
	}

	threshold = peer_db->peer_stats.peer_tx_stats_threshold.packet_error_rate;
	if (threshold) {
		if (peer_db->peer_stats.peer_per_retries_stats.packet_error_rate >
		    100 - threshold) {
			ta_print_error("packet error rate Breach Detected peer MAC %02x:%02x:%02x:%02x:%02x:%02x",
				       peer_db->peer_mac_addr[0],
				       peer_db->peer_mac_addr[1],
				       peer_db->peer_mac_addr[2],
				       peer_db->peer_mac_addr[3],
				       peer_db->peer_mac_addr[4],
				       peer_db->peer_mac_addr[5]);
		}
	}

	threshold = peer_db->peer_stats.peer_tx_stats_threshold.retries_threshold;
	if (threshold) {
		if (peer_db->peer_stats.peer_per_retries_stats.retries_percentage >
		    100 - threshold) {
			ta_print_error("retries percentage Breach Detected peer MAC %02x:%02x:%02x:%02x:%02x:%02x",
				       peer_db->peer_mac_addr[0],
				       peer_db->peer_mac_addr[1],
				       peer_db->peer_mac_addr[2],
				       peer_db->peer_mac_addr[3],
				       peer_db->peer_mac_addr[4],
				       peer_db->peer_mac_addr[5]);
		}
	}

	mcs_min_threshold = peer_db->peer_stats.peer_tx_stats_threshold.mcs_min_threshold;
	mcs_max_threshold = peer_db->peer_stats.peer_tx_stats_threshold.mcs_max_threshold;
	if (mcs_min_threshold && mcs_max_threshold) {
		for (pkt_type_index = 0; pkt_type_index < TELEMETRY_DOT11_MAX; pkt_type_index++) {
			for (mcs_index = 0; mcs_index < mcs_min_threshold; mcs_index++) {
				if (curr_mcs_packet_type[pkt_type_index].mcs_count[mcs_index] > 0) {
					mcs_breach = true;
				}
				if (mcs_breach)
					break;
			}
			for (mcs_index = mcs_max_threshold + 1; mcs_index < TELEMETRY_MAX_MCS && !mcs_breach; mcs_index++) {
				if (curr_mcs_packet_type[pkt_type_index].mcs_count[mcs_index] > 0) {
					mcs_breach = true;
				}
				if (mcs_breach)
					break;
			}
			if (mcs_breach)
				break;
		}
		if (mcs_breach) {
			ta_print_error("mcs bound Breach Detected peer MAC %02x:%02x:%02x:%02x:%02x:%02x",
				       peer_db->peer_mac_addr[0],
				       peer_db->peer_mac_addr[1],
				       peer_db->peer_mac_addr[2],
				       peer_db->peer_mac_addr[3],
				       peer_db->peer_mac_addr[4],
				       peer_db->peer_mac_addr[5]);
		}
	}

	min_thruput_rate = peer_db->peer_stats.peer_tx_stats_threshold.min_thruput_rate;
	if (min_thruput_rate) {
		if (min_thruput_rate > peer_db->peer_stats.derived_peer_stats.eg_rate) {
			ta_print_error("min throuput Breach Detected peer MAC %02x:%02x:%02x:%02x:%02x:%02x",
				       peer_db->peer_mac_addr[0],
				       peer_db->peer_mac_addr[1],
				       peer_db->peer_mac_addr[2],
				       peer_db->peer_mac_addr[3],
				       peer_db->peer_mac_addr[4],
				       peer_db->peer_mac_addr[5]);
		}
	}

	max_thruput_rate = peer_db->peer_stats.peer_tx_stats_threshold.max_thruput_rate;
	if (max_thruput_rate) {
		if (max_thruput_rate < peer_db->peer_stats.derived_peer_stats.eg_rate) {
			ta_print_error("max throuput Breach Detected peer MAC %02x:%02x:%02x:%02x:%02x:%02x",
				       peer_db->peer_mac_addr[0],
				       peer_db->peer_mac_addr[1],
				       peer_db->peer_mac_addr[2],
				       peer_db->peer_mac_addr[3],
				       peer_db->peer_mac_addr[4],
				       peer_db->peer_mac_addr[5]);
		}
	}

	kfree(curr_mcs_packet_type);
	kfree(raw_peer_stats);
	return;
}

static int telemetry_detect_peer_breach(void)
{
	int num_socs_index, num_pdevs_index;

	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	struct list_head *node;

	spin_lock_bh(&g_agent_obj.agent_lock);

	for (num_socs_index = 0; num_socs_index < MAX_SOCS_DB; num_socs_index++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[num_socs_index];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		for (num_pdevs_index = 0; num_pdevs_index < MAX_PDEV_LINKS_DB; num_pdevs_index++) {
			pdev_db = &psoc_db->pdev_db[num_pdevs_index];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db,
						     node);
				if(peer_db)
					telemetry_extract_and_detect_peer_breach(peer_db);
			}
			spin_unlock_bh(&pdev_db->peer_db_lock);
		}
	}
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return 0;
}

void telemetry_detect_peer_stats_per_sec(struct timer_list *timer)
{
	telemetry_detect_peer_breach();
	mod_timer(&g_agent_obj.peer_stats_timer,
		  jiffies + msecs_to_jiffies(STATS_FREQUENCY));
}

void telemetry_peer_stats_timer_init(void)
{
	timer_setup(&g_agent_obj.peer_stats_timer,
		    telemetry_detect_peer_stats_per_sec, 0);
	add_timer(&g_agent_obj.peer_stats_timer);
	mod_timer(&g_agent_obj.peer_stats_timer,
		  jiffies + msecs_to_jiffies(STATS_FREQUENCY));
}

bool telemetry_get_pext_stats_config(struct agent_soc_db *soc_db)
{
	bool pext_stats_enabled = 0;

	if (g_agent_ops && g_agent_ops->agent_get_pext_stats_enabled_flag)
		g_agent_ops->agent_get_pext_stats_enabled_flag(soc_db,
							       &pext_stats_enabled);

	return pext_stats_enabled;
}

void telemetry_peer_stats_timer_stop(void)
{
	if (g_agent_obj.peer_stats_timer_enabled) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
                timer_delete_sync(&g_agent_obj.peer_stats_timer);
#else
                del_timer_sync(&g_agent_obj.peer_stats_timer);
#endif
		g_agent_obj.peer_stats_timer_enabled = false;
	}
}




static inline uint32_t ta_lpf_update(uint32_t previous_rate,
				     uint32_t new_rate)
{
	uint64_t scaled_new_rate =
		(uint64_t)new_rate * DP_ATH_RATE_EP_MULTIPLIER;
	uint64_t filtered;

	if (!previous_rate)
		return (uint32_t)scaled_new_rate;

	filtered = ((uint64_t)previous_rate * 7 + scaled_new_rate) >> 3;
	return (uint32_t)filtered;
}

/* All derived/display fields are computed HERE, in the TA, at flush time —
 * never in wifitelemetry. wifitelemetry only formats and prints.
 */

/* Punctured-BW mode -> MHz lookup, shared by TX and RX derived-stats calc. */
static const uint16_t punc_mhz[WLAN_EXT_RATE_LINK_PUNC_BW_MAX] = {
	0, 20, 40, 80, 120
};

static const uint16_t bw_mhz[WLAN_EXT_RATE_LINK_BW_BUCKET_MAX] = {
	20, 40, 80, 160, 320
};

static void ta_compute_bw_derived(struct wlan_bw_stats *bandwidth_stats)
{
	uint64_t weighted_mhz = 0;
	uint32_t max_packets = 0;
	int bandwidth_idx;

	if (!bandwidth_stats->usage_total) {
		bandwidth_stats->usage_avg = 0;
		bandwidth_stats->usage_max = 0;
		return;
	}

	for (bandwidth_idx = 0;
	     bandwidth_idx < WLAN_EXT_RATE_LINK_BW_BUCKET_MAX;
	     bandwidth_idx++) {
		weighted_mhz +=
			(uint64_t)bandwidth_stats->usage_counter[bandwidth_idx] *
			bw_mhz[bandwidth_idx];
		if (bandwidth_stats->usage_counter[bandwidth_idx] > max_packets)
			max_packets =
				bandwidth_stats->usage_counter[bandwidth_idx];
	}

	/* Export the actual weighted MHz value, never the internal BW enum. */
	uint64_t avg_mhz = weighted_mhz;
	do_div(avg_mhz, bandwidth_stats->usage_total);
	bandwidth_stats->usage_avg = (uint16_t)avg_mhz;
	bandwidth_stats->usage_max =
		(uint16_t)(max_packets * 100 / bandwidth_stats->usage_total);
}

static void ta_compute_punc_bw_derived(struct wlan_punc_bw_stats *punc_stats)
{
	uint64_t weighted_mhz = 0;
	uint64_t avg_punc_mhz = 0;
	uint32_t total_packets = 0;
	uint32_t max_packets = 0;
	int puncture_idx;

	for (puncture_idx = 0;
	     puncture_idx < WLAN_EXT_RATE_LINK_PUNC_BW_MAX;
	     puncture_idx++) {
		total_packets += punc_stats->usage_packets[puncture_idx];
		weighted_mhz +=
			(uint64_t)punc_stats->usage_packets[puncture_idx] *
			punc_mhz[puncture_idx];
		if (punc_stats->usage_packets[puncture_idx] > max_packets)
			max_packets = punc_stats->usage_packets[puncture_idx];
	}

	if (!total_packets) {
		punc_stats->usage_avg = 0;
		punc_stats->usage_max = 0;
		return;
	}

	avg_punc_mhz = weighted_mhz;
	do_div(avg_punc_mhz, total_packets);
	punc_stats->usage_avg = (uint16_t)avg_punc_mhz;
	punc_stats->usage_max =
		(uint8_t)(max_packets * 100 / total_packets);
}

/* TX link: BW, puncturing, packet-error rate, RSSI and SNR. */
static void ta_compute_tx_link_derived(struct wlan_tx_link_stats *link_stats)
{
	uint64_t total_mpdus;

	if (link_stats->num_ppdus) {
		link_stats->phy_rate_actual_su =
			DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_su);
		link_stats->phy_rate_actual_mu =
			DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_mu);
	}
	ta_compute_bw_derived(&link_stats->bw);

	/* PER is the failed-MPDU fraction of all attempted MPDUs.  A
	 * successful MPDU is not the denominator by itself; doing that can
	 * produce values greater than 100% (for example 27 failed / 25
	 * successful = 108%).
	 */
	total_mpdus = (uint64_t)link_stats->mpdu_success +
		      (uint64_t)link_stats->mpdu_failed;
	link_stats->pkt_error_rate = total_mpdus ?
		(uint8_t)div_u64((uint64_t)link_stats->mpdu_failed * 100,
				 total_mpdus) : 0;

	ta_compute_punc_bw_derived(&link_stats->punc_bw);

	link_stats->ack_rssi_avg = link_stats->has_ack_rssi ?
		((int32_t)ewma_ack_rssi_read(&link_stats->ack_rssi_ewma) >> 8) -
		WLAN_RSSI_EWMA_OFFSET : 0;
	link_stats->ack_snr_avg = link_stats->has_ack_snr ?
		(int32_t)ewma_ack_snr_read(&link_stats->ack_snr_ewma) : 0;
}

/* RX link: BW, puncturing, packet-error rate, RSSI and SNR. */
static void ta_compute_rx_link_derived(struct wlan_rx_link_stats *link_stats)
{
	if (link_stats->num_ppdus) {
		link_stats->phy_rate_actual_su =
			DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_su);
		link_stats->phy_rate_actual_mu =
			DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_mu);
	}
	ta_compute_bw_derived(&link_stats->bw);

	/*
	 * Preserve the existing RX metric contract: mpdu_retries is the
	 * retry population reported by the monitor and num_mpdus is the
	 * received-MPDU population.  This path intentionally does not use the
	 * Wi-Fi 8 hardware success_ppdu_count counter.
	 */
	if (link_stats->num_mpdus)
		link_stats->pkt_error_rate =
			(uint8_t)(link_stats->mpdu_retries * 100 /
				  link_stats->num_mpdus);
	else
		link_stats->pkt_error_rate = 0;

	ta_compute_punc_bw_derived(&link_stats->punc_bw);

	link_stats->su_rssi_avg = link_stats->has_su_rssi ?
		((int32_t)ewma_su_rssi_read(&link_stats->su_rssi_ewma) >> 8) -
		WLAN_RSSI_EWMA_OFFSET : 0;
	link_stats->su_snr_avg = link_stats->has_su_snr ?
		(int32_t)ewma_su_snr_read(&link_stats->su_snr_ewma) : 0;
}

/* Build the compact TX-link payload exported to userspace. */
static void
ta_build_tx_link_wire(const struct wlan_tx_link_stats *link_stats,
		      struct wlan_tx_link_stats_wire *wire_stats)
{
	memset(wire_stats, 0, sizeof(*wire_stats));
	wire_stats->bytes = link_stats->bytes;
	wire_stats->num_ppdus = link_stats->num_ppdus;
	wire_stats->phy_rate_lpf_avg_su = link_stats->phy_rate_lpf_avg_su;
	wire_stats->phy_rate_actual_su = link_stats->phy_rate_actual_su;
	wire_stats->phy_rate_lpf_avg_mu = link_stats->phy_rate_lpf_avg_mu;
	wire_stats->phy_rate_actual_mu = link_stats->phy_rate_actual_mu;
	wire_stats->ofdma_usage = link_stats->ofdma_usage;
	wire_stats->mu_mimo_usage = link_stats->mu_mimo_usage;
	wire_stats->bw = link_stats->bw;
	wire_stats->punc_bw = link_stats->punc_bw;
	wire_stats->mpdu_failed = link_stats->mpdu_failed;
	wire_stats->mpdu_success = link_stats->mpdu_success;
	wire_stats->pkt_error_rate = link_stats->pkt_error_rate;
	wire_stats->ack_rssi_avg = link_stats->ack_rssi_avg;
	wire_stats->ack_snr_avg = link_stats->ack_snr_avg;
}

/* Build the compact RX-link payload exported to userspace. */
static void
ta_build_rx_link_wire(const struct wlan_rx_link_stats *link_stats,
		      struct wlan_rx_link_stats_wire *wire_stats)
{
	memset(wire_stats, 0, sizeof(*wire_stats));
	wire_stats->bytes = link_stats->bytes;
	wire_stats->num_ppdus = link_stats->num_ppdus;
	wire_stats->phy_rate_lpf_avg_su = link_stats->phy_rate_lpf_avg_su;
	wire_stats->phy_rate_actual_su = link_stats->phy_rate_actual_su;
	wire_stats->phy_rate_lpf_avg_mu = link_stats->phy_rate_lpf_avg_mu;
	wire_stats->phy_rate_actual_mu = link_stats->phy_rate_actual_mu;
	wire_stats->ofdma_usage = link_stats->ofdma_usage;
	wire_stats->mu_mimo_usage = link_stats->mu_mimo_usage;
	wire_stats->bw = link_stats->bw;
	wire_stats->punc_bw = link_stats->punc_bw;
	wire_stats->mpdu_retries = link_stats->mpdu_retries;
	wire_stats->num_mpdus = link_stats->num_mpdus;
	wire_stats->mpdu_fcs_err = link_stats->mpdu_fcs_err;
	wire_stats->pkt_error_rate = link_stats->pkt_error_rate;
	wire_stats->su_rssi_avg = link_stats->su_rssi_avg;
	wire_stats->su_snr_avg = link_stats->su_snr_avg;
}

/* Calculate MPDU success rate using the TX or RX counter semantics. */
static uint32_t
ta_compute_psr(const struct wlan_rate_avg *average_stats, bool is_tx)
{
	uint64_t success;
	uint64_t total;

	if (is_tx) {
		/* TX num_retry contains failed MPDU attempts. */
		success = average_stats->num_mpdu;
		total = average_stats->num_mpdu + average_stats->num_retry;
	} else {
		/* RX num_retry is a subset of the received MPDU population. */
		total = average_stats->num_mpdu;
		success = total > average_stats->num_retry ?
			total - average_stats->num_retry : 0;
	}

	if (!total)
		return 0;

	/* Round to the nearest whole percentage. */
	return (uint32_t)div_u64(success * 100 + total / 2, total);
}

/* Average-rate entry: avg_mbps, signed driver signal average, psr. */
static void
ta_compute_rate_avg_derived(struct wlan_rate_avg *average_stats, bool is_tx)
{
	uint64_t mbps = 0;

	if (average_stats->num_ppdu) {
		mbps = average_stats->sum_mbps;

		do_div(mbps, average_stats->num_ppdu);
		average_stats->avg_mbps = (uint32_t)mbps;
	} else {
		average_stats->avg_mbps = 0;
	}

	average_stats->psr = ta_compute_psr(average_stats, is_tx);
	average_stats->avg_snr = average_stats->num_snr ?
		(int32_t)(average_stats->sum_snr /
			  (int32_t)average_stats->num_snr) : 0;
}

/*
 * Sojourn: aggregate each TID across rings and combine the driver EWMAs.
 */
static void
ta_compute_sojourn_agg(const struct wlan_peer_sojourn_stats *sojourn_stats,
			struct wlan_peer_sojourn_agg_snap *aggregate_stats)
{
	int tid;
	int ring;
	struct ewma_sojourn_agg avg_sojourn[ATH12K_SOJOURN_TID_MAX];

	memset(aggregate_stats, 0, sizeof(*aggregate_stats));
	for (tid = 0; tid < ATH12K_SOJOURN_TID_MAX; tid++) {
		ewma_sojourn_agg_init(&avg_sojourn[tid]);
		for (ring = 0; ring < ATH12K_SOJOURN_RING_MAX; ring++) {
			aggregate_stats->tid_agg[tid].sum_sojourn_msdu +=
				sojourn_stats->tid_stats[tid][ring].sum_sojourn_msdu;
			aggregate_stats->tid_agg[tid].num_msdus +=
				sojourn_stats->tid_stats[tid][ring].num_msdus;
			ewma_sojourn_agg_add(&avg_sojourn[tid],
				sojourn_stats->tid_stats[tid][ring].avg_sojourn_msdu);
		}
		if (aggregate_stats->tid_agg[tid].num_msdus)
			aggregate_stats->tid_agg[tid].avg_sojourn_msdu =
				ewma_sojourn_agg_read(&avg_sojourn[tid]);
	}
}

/* Build the compact RX-rate payload before sending it to userspace:
 * 1. Decode the signed RSSI EWMA into dBm.
 * 2. Clamp invalid MSDU counts reported by hardware.
 * 3. Export each positive per-chain/per-band SNR EWMA as an s8 value.
 */
static void
ta_build_rx_rate_wire(struct wlan_peer_rx_rate_stats *rx_stats,
		      struct wlan_peer_rx_rate_stats_wire *wire_stats)
{
	struct wlan_rx_rate_stats_slot *rate_slot;
	struct wlan_rx_rate_stats_wire_slot *wire_slot;
	int rate_idx;
	int chain_idx;
	int band_idx;

	memset(wire_stats, 0, sizeof(*wire_stats));
	wire_stats->cur_rate = rx_stats->cur_rate;
	wire_stats->cur_cache_idx = rx_stats->cur_cache_idx;

	for (rate_idx = 0; rate_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
	     rate_idx++) {
		rate_slot = &rx_stats->slots[rate_idx];
		wire_slot = &wire_stats->slots[rate_idx];

		if (!rate_slot->num_ppdus)
			continue;

		wire_slot->ratecode = rate_slot->ratecode;
		wire_slot->rate = rate_slot->rate;
		wire_slot->num_bytes = rate_slot->num_bytes;
		wire_slot->num_msdus = rate_slot->num_msdus;
		wire_slot->num_mpdus = rate_slot->num_mpdus;
		wire_slot->num_ppdus = rate_slot->num_ppdus;
		wire_slot->num_retries = rate_slot->num_retries;
		wire_slot->num_sgi = rate_slot->num_sgi;

		wire_slot->avg_rssi =
			((int32_t)ewma_avg_rssi_read(
				&rate_slot->avg_rssi_ewma) >> 8) -
			WLAN_RSSI_EWMA_OFFSET;
		wire_slot->avg_snr = (int32_t)ewma_avg_snr_read(
			&rate_slot->avg_snr_ewma);

		if (wire_slot->num_msdus > (uint32_t)wire_slot->num_mpdus *
			    WLAN_AMSDU_MAX_SUBFRAMES)
			wire_slot->num_msdus = wire_slot->num_mpdus;

		for (chain_idx = 0;
		     chain_idx < WLAN_EXT_RATE_LINK_SNR_ANT_MAX;
		     chain_idx++) {
			for (band_idx = 0;
			     band_idx < WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX;
			     band_idx++) {
				wire_slot->snr_chain[chain_idx][band_idx] =
					(s8)ewma_snr_chain_read(
						&rate_slot->snr_chain_ewma
							[chain_idx][band_idx]);
			}
		}
	}
}

static bool
ta_tx_rate_has_data(const struct wlan_peer_tx_rate_stats *tx_rate_stats)
{
	int cache_idx;

	if (!tx_rate_stats)
		return false;

	for (cache_idx = 0; cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
	     cache_idx++)
		if (tx_rate_stats->slots[cache_idx].ratecode !=
		    WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX)
			return true;

	return false;
}

static bool
ta_rx_rate_has_data(const struct wlan_peer_rx_rate_stats *rx_rate_stats)
{
	int cache_idx;

	if (!rx_rate_stats)
		return false;

	for (cache_idx = 0; cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
	     cache_idx++)
		if (rx_rate_stats->slots[cache_idx].ratecode !=
		    WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX)
			return true;

	return false;
}

static bool ta_avg_rate_has_data(
	const struct wlan_rate_avg avg_tx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX],
	const struct wlan_rate_avg avg_rx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX])
{
	int ppdu_type;

	for (ppdu_type = 0;
	     ppdu_type < WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX;
	     ppdu_type++)
		if (avg_tx[ppdu_type].num_ppdu || avg_rx[ppdu_type].num_ppdu)
			return true;

	return false;
}

static bool ta_sojourn_agg_has_data(
	const struct wlan_peer_sojourn_agg_snap *aggregate_stats)
{
	int tid;

	for (tid = 0; tid < ATH12K_SOJOURN_TID_MAX; tid++)
		if (aggregate_stats->tid_agg[tid].num_msdus)
			return true;

	return false;
}

/* Raw NL flush send — takes the peer identity fields directly instead of a
 * struct agent_peer_db, so it can be used both from the normal flush path and
 * from the disconnect deferred-flush path (where the peer_db is already gone).
 * Must run in a sleepable context (GFP_KERNEL alloc inside).
 */
static void ta_send_nl_flush_raw(struct wiphy *wiphy, const uint8_t *mac,
				 uint64_t cookie, uint32_t cache_type,
				 void *data, uint32_t data_len)
{
	struct sk_buff *skb;
	int total_len;

	if (!wiphy || !mac || !data || !data_len)
		return;

	total_len = nla_total_size(sizeof(uint32_t))   /* cache type */
		  + nla_total_size(ETH_ALEN)            /* peer mac */
		  + nla_total_size(data_len)            /* stats data */
		  + nla_total_size_64bit(sizeof(uint64_t)); /* cookie */

	skb = cfg80211_vendor_event_alloc(wiphy, NULL, total_len,
					  QCA_NL80211_VENDOR_SUBCMD_PEER_STATS_FLUSH_INDEX,
					  GFP_KERNEL);
	if (!skb)
		return;

	if (nla_put_u32(skb, QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_TYPE,
			cache_type) ||
	    nla_put(skb, QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PEER_MAC,
		    ETH_ALEN, mac) ||
	    nla_put(skb, QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_DATA,
		    data_len, data) ||
	    nla_put_u64_64bit(skb,
			     QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PEER_COOKIE,
			     cookie,
			     QCA_WLAN_VENDOR_ATTR_PEER_STATS_CACHE_PAD)) {
		nlmsg_free(skb);
		return;
	}

	cfg80211_vendor_event(skb, GFP_KERNEL);
}

static void ta_send_nl_flush(struct agent_peer_db *peer_db,
			     uint32_t cache_type, void *data,
			     uint32_t data_len)
{
	if (!peer_db)
		return;

	ta_send_nl_flush_raw(peer_db->wiphy, peer_db->peer_mac_addr,
			     peer_db->peer_cookie, cache_type, data, data_len);
}

/*
 * Send the final peer snapshots from the sleepable destroy worker. The peer
 * has already been removed from the TA lookup lists and its normal flush work
 * has been cancelled, so these objects cannot receive further updates.
 */
static void
ta_final_flush_peer(struct agent_peer_db *peer_db,
		    struct wlan_peer_tx_rate_stats *tx_rate_stats,
		    struct wlan_peer_rx_rate_stats *rx_rate_stats,
		    struct wlan_peer_sojourn_stats *sojourn_stats)
{
	struct {
		struct wlan_rate_avg tx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
		struct wlan_rate_avg rx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
	} average_snapshot;
	struct wlan_peer_sojourn_agg_snap sojourn_snapshot;
	struct wlan_peer_rx_rate_stats_wire *rx_rate_wire = NULL;
	struct wlan_tx_link_stats_wire tx_link_wire;
	struct wlan_rx_link_stats_wire rx_link_wire;
	int average_idx;

	ta_print_debug("final flush peer_id=%u MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
		       peer_db->peer_id, peer_db->peer_mac_addr[0],
		       peer_db->peer_mac_addr[1], peer_db->peer_mac_addr[2],
		       peer_db->peer_mac_addr[3], peer_db->peer_mac_addr[4],
		       peer_db->peer_mac_addr[5]);

	if (ta_tx_rate_has_data(tx_rate_stats)) {
		ta_send_nl_flush_raw(peer_db->wiphy, peer_db->peer_mac_addr,
				     peer_db->peer_cookie,
				     EXT_RATE_LINK_TYPE_TX_RATE,
				     tx_rate_stats, sizeof(*tx_rate_stats));
	}

	/* Sojourn is MLD-level and follows the primary peer's TX-rate flush. */
	if (sojourn_stats) {
		ta_compute_sojourn_agg(sojourn_stats, &sojourn_snapshot);
		if (ta_sojourn_agg_has_data(&sojourn_snapshot)) {
			ta_send_nl_flush_raw(peer_db->wiphy,
					     peer_db->peer_mac_addr,
					     peer_db->peer_cookie,
					     EXT_RATE_LINK_TYPE_SOJOURN,
					     &sojourn_snapshot,
					     sizeof(sojourn_snapshot));
		}
	}

	if (ta_rx_rate_has_data(rx_rate_stats)) {
		rx_rate_wire = kmalloc(sizeof(*rx_rate_wire), GFP_KERNEL);
		if (rx_rate_wire) {
			ta_build_rx_rate_wire(rx_rate_stats, rx_rate_wire);
			ta_send_nl_flush_raw(peer_db->wiphy,
					     peer_db->peer_mac_addr,
					     peer_db->peer_cookie,
					     EXT_RATE_LINK_TYPE_RX_RATE,
					     rx_rate_wire,
					     sizeof(*rx_rate_wire));
			kfree(rx_rate_wire);
		}
	}

	if (peer_db->tx_link.num_ppdus) {
		ta_compute_tx_link_derived(&peer_db->tx_link);
		ta_build_tx_link_wire(&peer_db->tx_link, &tx_link_wire);
		ta_send_nl_flush_raw(peer_db->wiphy, peer_db->peer_mac_addr,
				     peer_db->peer_cookie,
				     EXT_RATE_LINK_TYPE_TX_LINK,
				     &tx_link_wire, sizeof(tx_link_wire));
	}
	if (peer_db->rx_link.num_ppdus) {
		ta_compute_rx_link_derived(&peer_db->rx_link);
		ta_build_rx_link_wire(&peer_db->rx_link, &rx_link_wire);
		ta_send_nl_flush_raw(peer_db->wiphy, peer_db->peer_mac_addr,
				     peer_db->peer_cookie,
				     EXT_RATE_LINK_TYPE_RX_LINK,
				     &rx_link_wire, sizeof(rx_link_wire));
	}

	if (ta_avg_rate_has_data(peer_db->avg_tx, peer_db->avg_rx)) {
		for (average_idx = 0;
		     average_idx < WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX;
		     average_idx++) {
			ta_compute_rate_avg_derived(
				&peer_db->avg_tx[average_idx], true);
			ta_compute_rate_avg_derived(
				&peer_db->avg_rx[average_idx], false);
		}
		memcpy(average_snapshot.tx, peer_db->avg_tx,
		       sizeof(peer_db->avg_tx));
		memcpy(average_snapshot.rx, peer_db->avg_rx,
		       sizeof(peer_db->avg_rx));
		ta_send_nl_flush_raw(peer_db->wiphy, peer_db->peer_mac_addr,
				     peer_db->peer_cookie,
				     EXT_RATE_LINK_TYPE_AVG_RATE,
				     &average_snapshot,
				     sizeof(average_snapshot));
	}
}

/* A primary link can disappear while other links of the same MLD remain.
 * Move the MLD-level accumulator before freeing the old link. If no matching
 * live primary exists, the caller retains the accumulator for final flush.
 */
static bool
ta_migrate_sojourn_on_peer_delete_locked(struct agent_peer_db *peer_db)
{
	struct agent_peer_db *new_primary = NULL;
	struct agent_peer_db *fallback_primary = NULL;
	struct agent_peer_db *sole_survivor = NULL;
	struct agent_peer_db *candidate_peer;
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;
	struct list_head *node;
	u32 survivor_count = 0;
	u8 soc_idx;
	u8 pdev_idx;

	if (!peer_db->sojourn)
		return false;

	lockdep_assert_held(&g_agent_obj.agent_lock);
	for (soc_idx = 0; soc_idx < MAX_SOCS_DB && !new_primary;
	     soc_idx++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[soc_idx];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		for (pdev_idx = 0;
		     pdev_idx < MAX_PDEV_LINKS_DB && !new_primary;
		     pdev_idx++) {
			pdev_db = &psoc_db->pdev_db[pdev_idx];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				candidate_peer =
					list_entry(node, struct agent_peer_db, node);

				if (!candidate_peer->ext_rate_link_enabled ||
				    !candidate_peer->tx_rate_stats ||
				    !ether_addr_equal(candidate_peer->peer_mld_mac_addr,
						      peer_db->peer_mld_mac_addr))
					continue;
				survivor_count++;
				sole_survivor = candidate_peer;

				/*
				 * Prefer the driver's current primary_link_id. During
				 * link teardown that field can still contain the deleting
				 * link, so retain a peer marked primary as a safe fallback.
				 */
				if (candidate_peer->link_id ==
				    peer_db->primary_link_id_cached) {
					new_primary = candidate_peer;
					break;
				}
				if (!fallback_primary && candidate_peer->is_primary_link)
					fallback_primary = candidate_peer;
			}
			spin_unlock_bh(&pdev_db->peer_db_lock);
		}
	}
	if (!new_primary)
		new_primary = fallback_primary;
	if (!new_primary && survivor_count == 1)
		new_primary = sole_survivor;

	if (new_primary) {
		ta_migrate_sojourn_owner(peer_db, new_primary,
					 new_primary->link_id);
	}

	return new_primary && !peer_db->sojourn;
}

static bool
ta_migrate_sojourn_on_peer_delete(struct agent_peer_db *peer_db)
{
	bool migrated;

	spin_lock_bh(&g_agent_obj.agent_lock);
	migrated = ta_migrate_sojourn_on_peer_delete_locked(peer_db);
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return migrated;
}

/*
 * Deferred peer-destroy teardown — process context.
 *
 * telemetry_agent_peer_destroy_handler() runs under driver/TA spinlocks
 * with BH disabled, so it can only do the synchronous part of teardown
 * (list removal, breach-mask clear, num_peers--) and schedule this work
 * item. Everything that must wait on or run after cancel_work_sync() —
 * the cancel itself, snapshotting the caches for the final NL flush, and
 * freeing the caches and this agent_peer_db — happens here, in that order,
 * so nothing is ever read/freed while a flush_work_fn instance could still
 * be concurrently touching it.
 */
static void ta_ext_rate_link_destroy_work_fn(struct work_struct *work)
{
	struct agent_peer_db *peer_db =
		container_of(work, struct agent_peer_db, ext_rate_link_destroy_work);
	struct wlan_peer_tx_rate_stats *destroy_tx = NULL;
	struct wlan_peer_rx_rate_stats *destroy_rx = NULL;
	struct wlan_peer_sojourn_stats *destroy_soj = NULL;

	/*
	 * Wait for any in-flight periodic flush to fully finish before we
	 * touch (and free) the caches it may still be dereferencing. This
	 * peer is already off pdev_db->peer_db_list, so no *new* flush can
	 * be scheduled for it once this returns.
	 */
	cancel_work_sync(&peer_db->ext_rate_link_flush_work);

	/*
	 * Preserve MLD-level sojourn continuity when only the old primary link
	 * is being removed. A complete MLD teardown has no surviving target and
	 * continues to the final-flush snapshot below.
	 */
	ta_migrate_sojourn_on_peer_delete(peer_db);

	spin_lock_bh(&peer_db->ext_rate_link_lock);
	destroy_tx  = peer_db->tx_rate_stats;
	destroy_rx  = peer_db->rx_rate_stats;
	destroy_soj = peer_db->sojourn;
	peer_db->tx_rate_stats = NULL;
	peer_db->rx_rate_stats = NULL;
	peer_db->sojourn       = NULL;
	spin_unlock_bh(&peer_db->ext_rate_link_lock);

	if (peer_db->wiphy)
		ta_final_flush_peer(peer_db, destroy_tx, destroy_rx, destroy_soj);

	kfree(destroy_tx);
	kfree(destroy_rx);
	kfree(destroy_soj);
	kfree(peer_db);
}

/* Flush work handler — process context, GFP_KERNEL safe */

/* Flush TX rate cache and sojourn stats */
static void ta_flush_tx_rate_sojourn(struct agent_peer_db *peer_db)
{
	struct wlan_peer_tx_rate_stats tx_rate_snapshot;
	struct wlan_peer_sojourn_agg_snap sojourn_snapshot;
	bool have_tx_rate = false;
	bool have_sojourn = false;
	int cache_idx;

	/* Serialize this primary-owner decision with sojourn migration. */
	spin_lock_bh(&g_agent_obj.agent_lock);
	spin_lock_bh(&peer_db->ext_rate_link_lock);
	if (peer_db->tx_rate_stats) {
		tx_rate_snapshot = *peer_db->tx_rate_stats;
		have_tx_rate = ta_tx_rate_has_data(&tx_rate_snapshot);
		ta_print_debug("flush TX rate type=1 peer_id=%u cur_rate=%u\n",
			       peer_db->peer_id,
			       peer_db->tx_rate_stats->cur_rate);
		memset(peer_db->tx_rate_stats, 0,
		       sizeof(*peer_db->tx_rate_stats));
		for (cache_idx = 0;
		     cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
		     cache_idx++)
			peer_db->tx_rate_stats->slots[cache_idx].ratecode =
				WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX;
		peer_db->tx_rate_stats->cur_cache_idx = 0;
	}
	if (peer_db->is_primary_link && peer_db->sojourn) {
		ta_compute_sojourn_agg(peer_db->sojourn,
				       &sojourn_snapshot);
		have_sojourn =
			ta_sojourn_agg_has_data(&sojourn_snapshot);
		memset(peer_db->sojourn->tid_stats, 0,
		       sizeof(peer_db->sojourn->tid_stats));
	}
	spin_unlock_bh(&peer_db->ext_rate_link_lock);
	spin_unlock_bh(&g_agent_obj.agent_lock);

	if (have_tx_rate)
		ta_send_nl_flush(peer_db, EXT_RATE_LINK_TYPE_TX_RATE,
				 &tx_rate_snapshot,
				 sizeof(tx_rate_snapshot));
	if (have_sojourn) {
		ta_print_debug("flush sojourn type=3 peer_id=%u tid0: avg=%u sum=%u num=%u\n",
			       peer_db->peer_id,
			       sojourn_snapshot.tid_agg[0].avg_sojourn_msdu,
			       sojourn_snapshot.tid_agg[0].sum_sojourn_msdu,
			       sojourn_snapshot.tid_agg[0].num_msdus);
		ta_send_nl_flush_raw(peer_db->wiphy,
				     peer_db->peer_mac_addr,
				     peer_db->peer_cookie,
				     EXT_RATE_LINK_TYPE_SOJOURN,
				     &sojourn_snapshot,
				     sizeof(sojourn_snapshot));
	}
}

/* Flush RX rate cache */
static void ta_flush_rx_rate(struct agent_peer_db *peer_db)
{
	struct wlan_peer_rx_rate_stats *rx_rate_snapshot = NULL;
	struct wlan_peer_rx_rate_stats_wire *rx_rate_wire = NULL;
	bool have_rx_rate = false;
	int cache_idx;

	rx_rate_snapshot = kmalloc(sizeof(*rx_rate_snapshot), GFP_KERNEL);

	if (rx_rate_snapshot) {
		spin_lock_bh(&peer_db->ext_rate_link_lock);
		/*
		 * Re-check under lock — may have been freed by
		 * peer_destroy_handler() between the unlocked check
		 * above and taking the lock here.
		 */
		if (peer_db->rx_rate_stats) {
			*rx_rate_snapshot = *peer_db->rx_rate_stats;
			have_rx_rate =
				ta_rx_rate_has_data(rx_rate_snapshot);
			memset(peer_db->rx_rate_stats, 0,
			       sizeof(*peer_db->rx_rate_stats));
			for (cache_idx = 0;
			     cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
			     cache_idx++)
				peer_db->rx_rate_stats->slots
					[cache_idx].ratecode =
					WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX;
			peer_db->rx_rate_stats->cur_cache_idx = 0;
		}
		spin_unlock_bh(&peer_db->ext_rate_link_lock);
		if (have_rx_rate) {
			rx_rate_wire =
				kmalloc(sizeof(*rx_rate_wire), GFP_KERNEL);
			if (!rx_rate_wire) {
				pr_err("TA_RATE_FLUSH: RX wire allocation failed peer_id=%u\n",
				       peer_db->peer_id);
			} else {
				ta_build_rx_rate_wire(rx_rate_snapshot,
						  rx_rate_wire);
				ta_send_nl_flush(
					peer_db,
					EXT_RATE_LINK_TYPE_RX_RATE,
					rx_rate_wire,
					sizeof(*rx_rate_wire));
				kfree(rx_rate_wire);
				rx_rate_wire = NULL;
			}
		}
		kfree(rx_rate_snapshot);
	}
}

/* Flush TX link stats */
static void ta_flush_tx_link(struct agent_peer_db *peer_db)
{
	struct wlan_tx_link_stats tx_link_snapshot;
	struct wlan_tx_link_stats_wire tx_link_wire;

	spin_lock_bh(&peer_db->ext_rate_link_lock);
	ta_compute_tx_link_derived(&peer_db->tx_link);
	ta_print_debug("flush TX link type=4 peer_id=%u bytes=%llu ppdus=%u rate_su=%u rate_mu=%u per=%u%% ofdma=%u mu_mimo=%u\n",
		       peer_db->peer_id,
		       peer_db->tx_link.bytes,
		       peer_db->tx_link.num_ppdus,
		       peer_db->tx_link.phy_rate_actual_su,
		       peer_db->tx_link.phy_rate_actual_mu,
		       peer_db->tx_link.pkt_error_rate,
		       peer_db->tx_link.ofdma_usage,
		       peer_db->tx_link.mu_mimo_usage);
	tx_link_snapshot = peer_db->tx_link;
	memset(&peer_db->tx_link, 0, sizeof(peer_db->tx_link));
	spin_unlock_bh(&peer_db->ext_rate_link_lock);
	if (tx_link_snapshot.num_ppdus) {
		ta_build_tx_link_wire(&tx_link_snapshot, &tx_link_wire);
		ta_send_nl_flush(peer_db, EXT_RATE_LINK_TYPE_TX_LINK,
				 &tx_link_wire, sizeof(tx_link_wire));
	}
}

/* Flush RX link stats */
static void ta_flush_rx_link(struct agent_peer_db *peer_db)
{
	struct wlan_rx_link_stats rx_link_snapshot;
	struct wlan_rx_link_stats_wire rx_link_wire;

	spin_lock_bh(&peer_db->ext_rate_link_lock);
	ta_compute_rx_link_derived(&peer_db->rx_link);
	rx_link_snapshot = peer_db->rx_link;
	memset(&peer_db->rx_link, 0, sizeof(peer_db->rx_link));
	spin_unlock_bh(&peer_db->ext_rate_link_lock);
	if (rx_link_snapshot.num_ppdus) {
		ta_build_rx_link_wire(&rx_link_snapshot, &rx_link_wire);
		ta_send_nl_flush(peer_db, EXT_RATE_LINK_TYPE_RX_LINK,
				 &rx_link_wire, sizeof(rx_link_wire));
	}
}

/* Flush average rate stats */
static void ta_flush_avg_rate(struct agent_peer_db *peer_db)
{
	struct {
		struct wlan_rate_avg tx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
		struct wlan_rate_avg rx[WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX];
	} average_snapshot;
	bool have_average = false;
	int average_idx;

	spin_lock_bh(&peer_db->ext_rate_link_lock);
	for (average_idx = 0;
	     average_idx < WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX;
	     average_idx++) {
		ta_compute_rate_avg_derived(
			&peer_db->avg_tx[average_idx], true);
		ta_compute_rate_avg_derived(
			&peer_db->avg_rx[average_idx], false);
	}
	memcpy(average_snapshot.tx, peer_db->avg_tx,
	       sizeof(peer_db->avg_tx));
	memcpy(average_snapshot.rx, peer_db->avg_rx,
	       sizeof(peer_db->avg_rx));
	have_average = ta_avg_rate_has_data(average_snapshot.tx,
					    average_snapshot.rx);
	memset(peer_db->avg_tx, 0, sizeof(peer_db->avg_tx));
	memset(peer_db->avg_rx, 0, sizeof(peer_db->avg_rx));
	spin_unlock_bh(&peer_db->ext_rate_link_lock);
	if (have_average)
		ta_send_nl_flush(peer_db, EXT_RATE_LINK_TYPE_AVG_RATE,
				 &average_snapshot,
				 sizeof(average_snapshot));
}

static void ta_ext_rate_link_flush_work_fn(struct work_struct *work)
{
	struct agent_peer_db *peer_db =
		container_of(work, struct agent_peer_db, ext_rate_link_flush_work);
	uint32_t flush_mask;
	uint32_t pending_flush_mask;

	spin_lock_bh(&peer_db->ext_rate_link_lock);
	flush_mask = peer_db->ext_rate_link_flush_mask;
	peer_db->ext_rate_link_flush_mask = 0;
	spin_unlock_bh(&peer_db->ext_rate_link_lock);

	ta_print_debug("flush start peer_id=%u mask=0x%x is_primary=%d\n",
		       peer_db->peer_id, flush_mask,
		       peer_db->is_primary_link);

	if (flush_mask & EXT_RATE_LINK_FLUSH_TX_RATE && peer_db->tx_rate_stats)
		ta_flush_tx_rate_sojourn(peer_db);
	if (flush_mask & EXT_RATE_LINK_FLUSH_RX_RATE && peer_db->rx_rate_stats)
		ta_flush_rx_rate(peer_db);
	if (flush_mask & EXT_RATE_LINK_FLUSH_TX_LINK)
		ta_flush_tx_link(peer_db);
	if (flush_mask & EXT_RATE_LINK_FLUSH_RX_LINK)
		ta_flush_rx_link(peer_db);
	if (flush_mask & EXT_RATE_LINK_FLUSH_AVG_RATE)
		ta_flush_avg_rate(peer_db);

	/*
	 * A producer can set another bit while this work item is running. Its
	 * queue_work() may observe this item as already pending/running, so make
	 * sure those newly accumulated requests are not stranded.
	 */
	spin_lock_bh(&peer_db->ext_rate_link_lock);
	pending_flush_mask = peer_db->ext_rate_link_flush_mask;
	spin_unlock_bh(&peer_db->ext_rate_link_lock);
	if (pending_flush_mask && ta_ext_rate_link_wq)
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
}

/* Flush and reset all ext-rate/link statistics for every peer on a radio.
 * The cfg80211 command can run in process context, but queue the existing
 * worker so all netlink allocation and cache reset logic stays in one place.
 */
static void telemetry_ext_rate_link_stats_flush_radio(u8 soc_id, u8 pdev_id,
					       struct wiphy *wiphy)
{
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;
	struct agent_peer_db *peer_db;
	struct list_head *node;
	u32 queued = 0;

	if (!ta_ext_rate_link_wq || soc_id >= MAX_SOCS_DB ||
	    pdev_id >= MAX_PDEV_LINKS_DB)
		return;

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[soc_id];
	if (!psoc_db->psoc_obj_ptr)
		goto unlock_agent;

	pdev_db = &psoc_db->pdev_db[pdev_id];
	if (!pdev_db->pdev_obj_ptr)
		goto unlock_agent;

	spin_lock_bh(&pdev_db->peer_db_lock);
	list_for_each(node, &pdev_db->peer_db_list) {
		peer_db = list_entry(node, struct agent_peer_db, node);
		if (!peer_db->ext_rate_link_enabled)
			continue;

		spin_lock_bh(&peer_db->ext_rate_link_lock);
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_ALL;
		if (!peer_db->wiphy)
			peer_db->wiphy = wiphy;
		spin_unlock_bh(&peer_db->ext_rate_link_lock);

		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
		queued++;
	}
	spin_unlock_bh(&pdev_db->peer_db_lock);

unlock_agent:
	spin_unlock_bh(&g_agent_obj.agent_lock);

	/*
	 * cfgtool expects the selected radio's caches to be reset when the
	 * command returns, not at some later scheduler opportunity.
	 */
	if (queued)
		flush_workqueue(ta_ext_rate_link_wq);
}

/* TX rate cache 3-step lookup + accumulate */
static void ta_tx_update_rate_cache(struct agent_peer_db *peer_db,
				    const struct ath12k_tx_ppdu_user_stats *user_stats)
{
	struct wlan_peer_tx_rate_stats *tx_rate_stats = peer_db->tx_rate_stats;
	struct wlan_tx_rate_stats_slot *rate_slot;
	uint32_t mpdu_attempts;
	bool new_rate = false;
	int rate_idx;
	int cache_idx = -1;

	if (!tx_rate_stats)
		return;


	if (user_stats->ratekbps == tx_rate_stats->cur_rate) {
		cache_idx = tx_rate_stats->cur_cache_idx;
		goto update_slot;
	}


	for (rate_idx = 0; rate_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
	     rate_idx++) {
		if (tx_rate_stats->slots[rate_idx].ratecode ==
		    WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX ||
		    tx_rate_stats->slots[rate_idx].rate == user_stats->ratekbps) {
			new_rate = tx_rate_stats->slots[rate_idx].ratecode ==
				   WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX;
			tx_rate_stats->cur_rate = user_stats->ratekbps;
			tx_rate_stats->cur_cache_idx = rate_idx;
			cache_idx = rate_idx;
			goto update_slot;
		}
	}


	peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_TX_RATE;
	queue_work(ta_ext_rate_link_wq, &peer_db->ext_rate_link_flush_work);
	return;

update_slot:
	rate_slot = &tx_rate_stats->slots[cache_idx];
	rate_slot->ratecode = user_stats->ratecode;
	rate_slot->rate = user_stats->ratekbps;

	mpdu_attempts = user_stats->mpdu_tried >= user_stats->succ_mpdu ?
		user_stats->mpdu_tried : user_stats->succ_mpdu;
	rate_slot->num_ppdus++;
	rate_slot->mpdu_attempts += mpdu_attempts;
	rate_slot->mpdu_success += user_stats->succ_mpdu;
	rate_slot->num_msdus += user_stats->succ_msdu;
	rate_slot->num_bytes += user_stats->succ_bytes;

	if (user_stats->mpdu_tried >= user_stats->succ_mpdu)
		rate_slot->num_retries +=
			user_stats->mpdu_tried - user_stats->succ_mpdu;


	if (new_rate && cache_idx == WLAN_EXT_RATE_LINK_CACHE_SIZE - 1) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_TX_RATE;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}
}


static void ta_rx_update_rate_cache(struct agent_peer_db *peer_db,
				    const struct ath12k_rx_ppdu_user_stats *user_stats)
{
	struct wlan_peer_rx_rate_stats *rx_rate_stats = peer_db->rx_rate_stats;
	struct wlan_rx_rate_stats_slot *rate_slot;
	s8 chain_snr;
	bool new_rate = false;
	int chain_idx;
	int band_idx;
	int rate_idx;
	int cache_idx = -1;

	if (!rx_rate_stats)
		return;


	if (user_stats->ratekbps == rx_rate_stats->cur_rate) {
		cache_idx = rx_rate_stats->cur_cache_idx;
		goto update_slot;
	}


	for (rate_idx = 0; rate_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
	     rate_idx++) {
		if (rx_rate_stats->slots[rate_idx].ratecode ==
		    WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX ||
		    rx_rate_stats->slots[rate_idx].rate == user_stats->ratekbps) {

			if (rx_rate_stats->slots[rate_idx].ratecode ==
			    WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX) {
				new_rate = true;
				ewma_avg_rssi_init(
					&rx_rate_stats->slots[rate_idx].avg_rssi_ewma);
				ewma_avg_snr_init(
					&rx_rate_stats->slots[rate_idx].avg_snr_ewma);
				for (chain_idx = 0;
				     chain_idx < WLAN_EXT_RATE_LINK_SNR_ANT_MAX;
				     chain_idx++)
					for (band_idx = 0;
					     band_idx < WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX;
					     band_idx++)
						ewma_snr_chain_init(
							&rx_rate_stats->slots[rate_idx]
								.snr_chain_ewma
								[chain_idx][band_idx]);
			}
			rx_rate_stats->cur_rate = user_stats->ratekbps;
			rx_rate_stats->cur_cache_idx = rate_idx;
			cache_idx = rate_idx;
			goto update_slot;
		}
	}


	peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_RX_RATE;
	queue_work(ta_ext_rate_link_wq, &peer_db->ext_rate_link_flush_work);
	return;

update_slot:
	rate_slot = &rx_rate_stats->slots[cache_idx];
	rate_slot->ratecode = user_stats->ratecode;
	rate_slot->rate = user_stats->ratekbps;
	rate_slot->num_bytes += user_stats->num_bytes;
	rate_slot->num_msdus += user_stats->num_msdus;
	rate_slot->num_mpdus += user_stats->num_mpdus;
	rate_slot->num_ppdus++;
	rate_slot->num_retries += user_stats->mpdu_retries;
	if (user_stats->sgi)
		rate_slot->num_sgi++;
	if (user_stats->ppdu_snr > 0)
		ewma_avg_snr_add(&rate_slot->avg_snr_ewma,
				 (unsigned long)user_stats->ppdu_snr);
	if (user_stats->ppdu_rssi >= RSSI_MIN_VALID)
		ewma_avg_rssi_add(
			&rate_slot->avg_rssi_ewma,
			(unsigned long)(user_stats->ppdu_rssi +
					WLAN_RSSI_EWMA_OFFSET) << 8);


	for (chain_idx = 0; chain_idx < WLAN_EXT_RATE_LINK_SNR_ANT_MAX;
	     chain_idx++) {
		for (band_idx = 0;
		     band_idx < WLAN_EXT_RATE_LINK_SNR_BW_SUBBAND_MAX;
		     band_idx++) {
			chain_snr = user_stats->snr_chain[chain_idx][band_idx];
			if (chain_snr <= 0 || chain_snr == WLAN_SNR_CHAIN_INVAL)
				continue;

			ewma_snr_chain_add(
				&rate_slot->snr_chain_ewma[chain_idx][band_idx],
				(unsigned long)chain_snr);
		}
	}


	if (new_rate && cache_idx == WLAN_EXT_RATE_LINK_CACHE_SIZE - 1) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_RX_RATE;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}
}


static void ta_tx_update_link_avg(
	struct agent_peer_db *peer_db,
	const struct ath12k_tx_ppdu_user_stats *user_stats)
{
	struct wlan_tx_link_stats *link_stats = &peer_db->tx_link;
	struct wlan_rate_avg *average_stats;
	uint32_t mpdu_failed;
	uint8_t ppdu_type;

	ppdu_type = user_stats->ppdu_type < WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX ?
		user_stats->ppdu_type : 0;

	mpdu_failed = user_stats->mpdu_tried > user_stats->succ_mpdu ?
		(uint32_t)(user_stats->mpdu_tried - user_stats->succ_mpdu) : 0;


	link_stats->bytes += user_stats->succ_bytes;

	link_stats->num_ppdus++;
	link_stats->mpdu_success += user_stats->succ_mpdu;
	link_stats->mpdu_failed += mpdu_failed;

	if (TA_IS_SU(user_stats->ppdu_type))
		link_stats->phy_rate_lpf_avg_su =
			ta_lpf_update(link_stats->phy_rate_lpf_avg_su,
				      user_stats->ratekbps);
	else {
		link_stats->phy_rate_lpf_avg_mu =
			ta_lpf_update(link_stats->phy_rate_lpf_avg_mu,
				      user_stats->ratekbps);
		if (TA_IS_OFDMA(user_stats->ppdu_type))
			link_stats->ofdma_usage++;
		else if (TA_IS_MU_MIMO(user_stats->ppdu_type))
			link_stats->mu_mimo_usage++;
	}


	if (user_stats->bw < WLAN_EXT_RATE_LINK_BW_BUCKET_MAX) {
		link_stats->bw.usage_counter[user_stats->bw]++;
		link_stats->bw.usage_total++;
	}

	if (user_stats->punc_mode < WLAN_EXT_RATE_LINK_PUNC_BW_MAX)
		link_stats->punc_bw.usage_packets[user_stats->punc_mode]++;


	if (!user_stats->is_mcast && user_stats->ack_rssi &&
	    user_stats->ack_rssi >= RSSI_MIN_VALID) {
		ewma_ack_rssi_add(
			&link_stats->ack_rssi_ewma,
			(unsigned long)(user_stats->ack_rssi +
					WLAN_RSSI_EWMA_OFFSET) << 8);
		link_stats->has_ack_rssi = true;
	}
	if (!user_stats->is_mcast && user_stats->ppdu_snr > 0) {
		ewma_ack_snr_add(&link_stats->ack_snr_ewma,
				 (unsigned long)user_stats->ppdu_snr);
		link_stats->has_ack_snr = true;
	}


	if (link_stats->num_ppdus & EXT_RATE_LINK_OVERFLOW_CHECK) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_TX_LINK;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}


	average_stats = &peer_db->avg_tx[ppdu_type];
	average_stats->num_ppdu++;
	if (user_stats->succ_mpdu > 0)
		average_stats->num_ppdu_success++;
	average_stats->sum_mbps += user_stats->ratekbps / 1000;
	if (!user_stats->is_mcast && user_stats->ppdu_snr > 0) {
		average_stats->sum_snr += (int32_t)user_stats->ppdu_snr;
		average_stats->num_snr++;
	}
	average_stats->num_mpdu += user_stats->succ_mpdu;
	average_stats->num_retry += mpdu_failed;

	if (average_stats->num_ppdu & EXT_RATE_LINK_OVERFLOW_CHECK) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_AVG_RATE;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}

	ta_print_debug("TX link+avg update peer_id=%u ppdu_type=%u bytes=%llu ppdus=%u lpf_su=%u lpf_mu=%u mpdu_ok=%u mpdu_fail=%u avg[%u]: num_ppdu=%u sum_mbps=%llu num_mpdu=%llu\n",
		       peer_db->peer_id, user_stats->ppdu_type,
		       link_stats->bytes, link_stats->num_ppdus,
		       DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_su),
		       DP_ATH_RATE_OUT(link_stats->phy_rate_lpf_avg_mu),
		       link_stats->mpdu_success, link_stats->mpdu_failed,
		       ppdu_type, average_stats->num_ppdu,
		       (unsigned long long)average_stats->sum_mbps,
		       average_stats->num_mpdu);
}

static void ta_rx_update_link_avg(
	struct agent_peer_db *peer_db,
	const struct ath12k_rx_ppdu_user_stats *user_stats)
{
	struct wlan_rx_link_stats *link_stats = &peer_db->rx_link;
	struct wlan_rate_avg *average_stats;
	uint8_t reception_type;

	reception_type =
		user_stats->reception_type < WLAN_EXT_RATE_LINK_PPDU_TYPE_MAX ?
		user_stats->reception_type : 0;


	link_stats->bytes += user_stats->num_bytes;
	link_stats->num_ppdus++;
	link_stats->num_mpdus += user_stats->num_mpdus;
	link_stats->mpdu_retries += user_stats->mpdu_retries;
	link_stats->mpdu_fcs_err += user_stats->mpdu_fcs_err;

	if (TA_RX_IS_SU(user_stats->reception_type))
		link_stats->phy_rate_lpf_avg_su =
			ta_lpf_update(link_stats->phy_rate_lpf_avg_su,
				      user_stats->ratekbps);
	else {
		link_stats->phy_rate_lpf_avg_mu =
			ta_lpf_update(link_stats->phy_rate_lpf_avg_mu,
				      user_stats->ratekbps);
		if (TA_RX_IS_OFDMA(user_stats->reception_type))
			link_stats->ofdma_usage++;
		else if (TA_RX_IS_MIMO(user_stats->reception_type))
			link_stats->mu_mimo_usage++;
	}


	if (user_stats->bw < WLAN_EXT_RATE_LINK_BW_BUCKET_MAX) {
		link_stats->bw.usage_counter[user_stats->bw]++;
		link_stats->bw.usage_total++;
	}

	if (user_stats->punc_mode < WLAN_EXT_RATE_LINK_PUNC_BW_MAX)
		link_stats->punc_bw.usage_packets[user_stats->punc_mode]++;


	if (TA_RX_IS_SU(user_stats->reception_type)) {
		if (user_stats->ppdu_rssi >= RSSI_MIN_VALID) {
			ewma_su_rssi_add(
				&link_stats->su_rssi_ewma,
				(unsigned long)(user_stats->ppdu_rssi +
						WLAN_RSSI_EWMA_OFFSET) << 8);
			link_stats->has_su_rssi = true;
		}
		if (user_stats->ppdu_snr > 0) {
			ewma_su_snr_add(&link_stats->su_snr_ewma,
					(unsigned long)user_stats->ppdu_snr);
			link_stats->has_su_snr = true;
		}
	}


	if (link_stats->num_ppdus & EXT_RATE_LINK_OVERFLOW_CHECK) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_RX_LINK;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}


	average_stats = &peer_db->avg_rx[reception_type];
	average_stats->num_ppdu++;
	if (user_stats->num_mpdus > 0)
		average_stats->num_ppdu_success++;
	average_stats->sum_mbps += user_stats->ratekbps / 1000;
	if (user_stats->ppdu_snr > 0) {
		average_stats->sum_snr += (int32_t)user_stats->ppdu_snr;
		average_stats->num_snr++;
	}
	average_stats->num_mpdu += user_stats->num_mpdus;
	average_stats->num_retry += user_stats->mpdu_retries;

	if (average_stats->num_ppdu & EXT_RATE_LINK_OVERFLOW_CHECK) {
		peer_db->ext_rate_link_flush_mask |= EXT_RATE_LINK_FLUSH_AVG_RATE;
		queue_work(ta_ext_rate_link_wq,
			   &peer_db->ext_rate_link_flush_work);
	}
}


static int ta_ext_rate_link_tx_stats_cb(struct notifier_block *nb,
					unsigned long event, void *data)
{
	struct ath12k_ppdu_stats_event *stats_event = data;
	struct ath12k_ppdu_tx_stats_info *tx_stats;
	const struct ath12k_tx_ppdu_user_stats *user_stats;
	struct agent_peer_db *candidate_peer;
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;
	struct list_head *node;
	uint8_t user_idx;
	uint8_t soc_id;
	uint8_t pdev_id;

	if (event != ATH12K_EVENT_TX_PPDU_STATS_VAL)
		return NOTIFY_DONE;

	if (!stats_event || !stats_event->skb)
		return NOTIFY_OK;

	if (stats_event->skb->len < sizeof(*tx_stats))
		return NOTIFY_OK;

	tx_stats = (struct ath12k_ppdu_tx_stats_info *)stats_event->skb->data;
	if (tx_stats->num_users > ATH12K_PPDU_STATS_MAX_USERS_EXT)
		return NOTIFY_OK;
	soc_id = tx_stats->device_id;
	pdev_id = tx_stats->pdev_id;
	if (soc_id >= MAX_SOCS_DB || pdev_id >= MAX_PDEV_LINKS_DB)
		return NOTIFY_OK;

	psoc_db = &g_agent_obj.agent_db.psoc_db[soc_id];
	if (!psoc_db->psoc_obj_ptr)
		return NOTIFY_OK;
	pdev_db = &psoc_db->pdev_db[pdev_id];
	if (!pdev_db->pdev_obj_ptr)
		return NOTIFY_OK;

	for (user_idx = 0; user_idx < tx_stats->num_users; user_idx++) {
		user_stats = &tx_stats->users[user_idx];
		if (!user_stats->ratekbps)
			continue;


		spin_lock_bh(&pdev_db->peer_db_lock);
		list_for_each(node, &pdev_db->peer_db_list) {
			candidate_peer =
				list_entry(node, struct agent_peer_db, node);
			if (candidate_peer &&
			    candidate_peer->peer_id == user_stats->peer_id &&
			    candidate_peer->peer_cookie == user_stats->peer_cookie &&
			    user_stats->peer_cookie &&
			    candidate_peer->tx_rate_stats) {
				spin_lock_bh(&candidate_peer->ext_rate_link_lock);
				ta_tx_update_rate_cache(candidate_peer, user_stats);
				ta_tx_update_link_avg(candidate_peer, user_stats);
				spin_unlock_bh(&candidate_peer->ext_rate_link_lock);
				break;
			}
		}
		spin_unlock_bh(&pdev_db->peer_db_lock);
	}

	return NOTIFY_OK;
}


static int ta_ext_rate_link_rx_stats_cb(struct notifier_block *nb,
					unsigned long event, void *data)
{
	struct ath12k_ppdu_stats_event *stats_event = data;
	struct ath12k_ppdu_rx_stats_info *rx_stats;
	const struct ath12k_rx_ppdu_user_stats *user_stats;
	struct agent_peer_db *candidate_peer;
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;
	struct list_head *node;
	uint8_t user_idx;
	uint8_t soc_id;
	uint8_t pdev_id;

	if (event != ATH12K_EVENT_RX_PPDU_STATS_VAL)
		return NOTIFY_DONE;

	if (!stats_event || !stats_event->skb)
		return NOTIFY_OK;

	if (stats_event->skb->len < sizeof(*rx_stats))
		return NOTIFY_OK;

	rx_stats = (struct ath12k_ppdu_rx_stats_info *)stats_event->skb->data;
	if (rx_stats->num_users > ATH12K_PPDU_STATS_MAX_USERS_EXT)
		return NOTIFY_OK;
	soc_id = rx_stats->device_id;
	pdev_id = rx_stats->pdev_id;
	if (soc_id >= MAX_SOCS_DB || pdev_id >= MAX_PDEV_LINKS_DB)
		return NOTIFY_OK;

	psoc_db = &g_agent_obj.agent_db.psoc_db[soc_id];
	if (!psoc_db->psoc_obj_ptr)
		return NOTIFY_OK;
	pdev_db = &psoc_db->pdev_db[pdev_id];
	if (!pdev_db->pdev_obj_ptr)
		return NOTIFY_OK;

	for (user_idx = 0; user_idx < rx_stats->num_users; user_idx++) {
		user_stats = &rx_stats->users[user_idx];
		if (!user_stats->ratekbps)
			continue;

		spin_lock_bh(&pdev_db->peer_db_lock);
		list_for_each(node, &pdev_db->peer_db_list) {
			candidate_peer =
				list_entry(node, struct agent_peer_db, node);
			if (candidate_peer &&
			    candidate_peer->peer_id == user_stats->peer_id &&
			    candidate_peer->peer_cookie == user_stats->peer_cookie &&
			    user_stats->peer_cookie &&
			    candidate_peer->rx_rate_stats) {
				spin_lock_bh(&candidate_peer->ext_rate_link_lock);
				ta_rx_update_rate_cache(candidate_peer, user_stats);
				ta_rx_update_link_avg(candidate_peer, user_stats);
				spin_unlock_bh(&candidate_peer->ext_rate_link_lock);
				break;
			}
		}
		spin_unlock_bh(&pdev_db->peer_db_lock);
	}

	return NOTIFY_OK;
}

static struct notifier_block ta_tx_stats_nb = {
	.notifier_call = ta_ext_rate_link_tx_stats_cb,
};

static struct notifier_block ta_rx_stats_nb = {
	.notifier_call = ta_ext_rate_link_rx_stats_cb,
};

static void
ta_merge_sojourn_stats(struct wlan_peer_sojourn_stats *destination,
			const struct wlan_peer_sojourn_stats *source)
{
	int tid;
	int ring;

	for (tid = 0; tid < ATH12K_SOJOURN_TID_MAX; tid++) {
		for (ring = 0; ring < ATH12K_SOJOURN_RING_MAX; ring++) {
			if (!source->tid_stats[tid][ring].num_msdus)
				continue;

			destination->tid_stats[tid][ring].sum_sojourn_msdu +=
				source->tid_stats[tid][ring].sum_sojourn_msdu;
			destination->tid_stats[tid][ring].num_msdus +=
				source->tid_stats[tid][ring].num_msdus;
			/*
			 * source is the accumulator owner being migrated. Preserve its
			 * driver-provided EWMA; never average EWMA values in the TA.
			 */
			destination->tid_stats[tid][ring].avg_sojourn_msdu =
				source->tid_stats[tid][ring].avg_sojourn_msdu;
		}
	}
}

/*
 * Move the single MLD sojourn accumulator to the current primary peer.
 * g_agent_obj.agent_lock must be held so neither peer can be removed while
 * the ownership transfer is in progress.
 */
static void
ta_migrate_sojourn_owner(struct agent_peer_db *old_primary,
			 struct agent_peer_db *new_primary,
			 u8 primary_link_id)
{
	struct agent_peer_db *first_lock_peer;
	struct agent_peer_db *second_lock_peer;
	struct wlan_peer_sojourn_stats *duplicate_stats = NULL;
	struct wlan_peer_sojourn_stats *new_stats = NULL;

	if (!new_primary)
		return;

	if (!old_primary || (!old_primary->sojourn && !new_primary->sojourn))
		new_stats = kzalloc(sizeof(*new_stats), GFP_ATOMIC);

	if (!old_primary || old_primary == new_primary) {
		spin_lock_bh(&new_primary->ext_rate_link_lock);
		if (!new_primary->sojourn && new_stats) {
			new_primary->sojourn = new_stats;
			new_stats = NULL;
		}
		new_primary->is_primary_link = true;
		new_primary->primary_link_id_cached = primary_link_id;
		if (new_primary->sojourn)
			new_primary->sojourn->primary_link_id = primary_link_id;
		spin_unlock_bh(&new_primary->ext_rate_link_lock);
		kfree(new_stats);
		return;
	}

	if ((unsigned long)old_primary < (unsigned long)new_primary) {
		first_lock_peer = old_primary;
		second_lock_peer = new_primary;
	} else {
		first_lock_peer = new_primary;
		second_lock_peer = old_primary;
	}

	spin_lock_bh(&first_lock_peer->ext_rate_link_lock);
	spin_lock_nested(&second_lock_peer->ext_rate_link_lock,
			 SINGLE_DEPTH_NESTING);

	if (old_primary->sojourn) {
		if (!new_primary->sojourn) {
			new_primary->sojourn = old_primary->sojourn;
		} else if (new_primary->sojourn != old_primary->sojourn) {
			ta_merge_sojourn_stats(new_primary->sojourn,
					       old_primary->sojourn);
			duplicate_stats = old_primary->sojourn;
		}
		old_primary->sojourn = NULL;
	} else if (!new_primary->sojourn && new_stats) {
		new_primary->sojourn = new_stats;
		new_stats = NULL;
	}

	old_primary->is_primary_link = false;
	old_primary->primary_link_id_cached = primary_link_id;
	new_primary->is_primary_link = true;
	new_primary->primary_link_id_cached = primary_link_id;
	if (new_primary->sojourn)
		new_primary->sojourn->primary_link_id = primary_link_id;

	spin_unlock(&second_lock_peer->ext_rate_link_lock);
	spin_unlock_bh(&first_lock_peer->ext_rate_link_lock);

	kfree(duplicate_stats);
	kfree(new_stats);
}

/* Sojourn event callback — accumulates per-MSDU TX latency per TID/ring */
static int ta_sojourn_stats_cb(struct notifier_block *nb,
				unsigned long event, void *data)
{
	struct ath12k_ppdu_stats_event *stats_event = data;
	const struct ath12k_ppdu_sojourn_stats_info *sojourn_stats;
	struct agent_peer_db *source_peer = NULL;
	struct agent_peer_db *old_primary = NULL;
	struct agent_peer_db *new_primary = NULL;
	struct agent_peer_db *candidate_peer;
	struct agent_soc_db *psoc_db;
	struct agent_soc_db *mld_psoc_db;
	struct agent_pdev_db *pdev_db;
	struct list_head *node;
	uint8_t soc_idx;
	uint8_t pdev_idx;
	uint8_t source_soc_id;
	uint8_t source_pdev_id;

	if (event != ATH12K_EVENT_SOJOURN_STATS_VAL)
		return NOTIFY_DONE;

	if (!stats_event || !stats_event->skb ||
	    stats_event->skb->len < sizeof(*sojourn_stats))
		return NOTIFY_DONE;

	sojourn_stats = (const struct ath12k_ppdu_sojourn_stats_info *)
		stats_event->skb->data;

	/* The TA accumulator is per TID, but validate the driver's ring field
	 * because the event ABI still identifies the source REO ring. The REO
	 * destination ring can be 0..5; gating on ring >= 4 would silently drop
	 * valid sojourn samples.
	 */
	if (sojourn_stats->tid >= ATH12K_SOJOURN_TID_MAX ||
	    sojourn_stats->ring >= ATH12K_SOJOURN_RING_MAX)
		return NOTIFY_DONE;

	source_soc_id = sojourn_stats->device_id;
	source_pdev_id = sojourn_stats->pdev_id;
	if (source_soc_id >= MAX_SOCS_DB ||
	    source_pdev_id >= MAX_PDEV_LINKS_DB)
		return NOTIFY_DONE;

	/*
	 * agent_lock keeps peer objects alive across the source lookup, MLD
	 * primary lookup, ownership migration, and current-sample update.
	 */
	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[source_soc_id];
	if (!psoc_db->psoc_obj_ptr)
		goto unlock_agent;

	/* Resolve the source using the SoC-, pdev- and peer-qualified key. */
	pdev_db = &psoc_db->pdev_db[source_pdev_id];
	if (!pdev_db->pdev_obj_ptr)
		goto unlock_agent;

	spin_lock_bh(&pdev_db->peer_db_lock);
	list_for_each(node, &pdev_db->peer_db_list) {
		candidate_peer = list_entry(node, struct agent_peer_db, node);

		if (candidate_peer->dp_peer_id == sojourn_stats->peer_id &&
		    candidate_peer->peer_cookie == sojourn_stats->peer_cookie &&
		    sojourn_stats->peer_cookie) {
			source_peer = candidate_peer;
			break;
		}
	}
	spin_unlock_bh(&pdev_db->peer_db_lock);

	if (!source_peer)
		goto unlock_agent;

	/* Fast path: ownership is already correct. */
	if (source_peer->is_primary_link &&
	    source_peer->link_id == sojourn_stats->primary_link_id &&
	    source_peer->sojourn)
		goto update_sojourn;

	/*
	 * Find both the current accumulator owner and the new primary using
	 * the MLD MAC. peer_id alone is not globally unique across SoCs.
	 */
	for (soc_idx = 0; soc_idx < MAX_SOCS_DB; soc_idx++) {
		mld_psoc_db = &g_agent_obj.agent_db.psoc_db[soc_idx];
		if (!mld_psoc_db->psoc_obj_ptr)
			continue;
		for (pdev_idx = 0; pdev_idx < MAX_PDEV_LINKS_DB; pdev_idx++) {
			pdev_db = &mld_psoc_db->pdev_db[pdev_idx];
			if (!pdev_db->pdev_obj_ptr)
				continue;
			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				candidate_peer =
					list_entry(node, struct agent_peer_db, node);

				if (!ether_addr_equal(
					    candidate_peer->peer_mld_mac_addr,
					    source_peer->peer_mld_mac_addr))
					continue;
				if (candidate_peer->sojourn)
					old_primary = candidate_peer;
				if (candidate_peer->link_id ==
				    sojourn_stats->primary_link_id)
					new_primary = candidate_peer;
			}
			spin_unlock_bh(&pdev_db->peer_db_lock);
		}
	}

	if (!new_primary)
		goto unlock_agent;

	ta_migrate_sojourn_owner(old_primary, new_primary,
				 sojourn_stats->primary_link_id);
	source_peer = new_primary;

update_sojourn:
	spin_lock_bh(&source_peer->ext_rate_link_lock);

	/* Accumulate into sojourn stats */
	if (source_peer->is_primary_link && source_peer->sojourn) {
		source_peer->sojourn->tid_stats[sojourn_stats->tid]
			[sojourn_stats->ring].sum_sojourn_msdu +=
			sojourn_stats->delta_us;
		source_peer->sojourn->tid_stats[sojourn_stats->tid]
			[sojourn_stats->ring].num_msdus++;
		source_peer->sojourn->tid_stats[sojourn_stats->tid]
			[sojourn_stats->ring].avg_sojourn_msdu =
			sojourn_stats->ewma_us;
		source_peer->sojourn->primary_link_id =
			sojourn_stats->primary_link_id;
		source_peer->primary_link_id_cached =
			sojourn_stats->primary_link_id;
	}

	spin_unlock_bh(&source_peer->ext_rate_link_lock);
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return NOTIFY_OK;

unlock_agent:
	spin_unlock_bh(&g_agent_obj.agent_lock);
	return NOTIFY_DONE;
}

static struct notifier_block ta_sojourn_stats_nb = {
	.notifier_call = ta_sojourn_stats_cb,
};

static int
ath12k_register_ppdu_stats_notifier(struct notifier_block *nb,
					unsigned long event_mask)
{
	if (!nb)
		return -EINVAL;

	ta_print_debug("PPDU stats notifier register, mask=0x%lx\n", event_mask);

	return atomic_notifier_chain_register(&ath12k_ppdu_stats_notifier_chain,
					      nb);
}

static int
ath12k_unregister_ppdu_stats_notifier(struct notifier_block *nb,
					  unsigned long event_mask)
{
	if (!nb)
		return -EINVAL;

	ta_print_debug("PPDU stats notifier unregister, mask=0x%lx\n", event_mask);

	return atomic_notifier_chain_unregister(&ath12k_ppdu_stats_notifier_chain,
						 nb);
}

static int  telemetry_agent_peer_create_handler(void *arg, struct agent_peer_obj *peer_obj)

{
	int status = STATUS_SUCCESS;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	int cache_idx;

	if (peer_obj->psoc_id >= MAX_SOCS_DB ||
	    peer_obj->pdev_id >= MAX_PDEV_LINKS_DB)
		return STATUS_FAIL;

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[peer_obj->psoc_id];
	if (!psoc_db->psoc_obj_ptr) {
		ta_print_error("%s: peer DB create fail as psoc DB not created for soc_id %d\n",
				__func__, peer_obj->psoc_id);
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}

	pdev_db = &psoc_db->pdev_db[peer_obj->pdev_id];
	if (!pdev_db->pdev_obj_ptr) {
		ta_print_error("%s: peer DB creation failed as pdev DB not creted for pdev_id: %d\n",
				__func__,peer_obj->pdev_id);
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}


	peer_db = kzalloc(sizeof(struct agent_peer_db), GFP_ATOMIC);
	if (!peer_db) {
		ta_print_error("peer context allocation failed");
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}

	peer_db->psoc_obj_ptr = peer_obj->psoc_back_pointer;
	peer_db->pdev_obj_ptr = peer_obj->pdev_back_pointer;
	peer_db->peer_obj_ptr = peer_obj->peer_back_pointer;
	peer_db->peer_id = peer_obj->peer_id;
	peer_db->dp_peer_id = peer_obj->dp_peer_id;
	peer_db->hw_link_id = peer_obj->hw_link_id;
	memcpy(&peer_db->peer_mac_addr[0], &peer_obj->peer_mac_addr[0], 6);
	memcpy(&peer_db->peer_mld_mac_addr[0],
	       &peer_obj->peer_mld_mac_addr[0], 6);

	/* Initialize per-peer rate and sojourn stats fields */
	spin_lock_init(&peer_db->ext_rate_link_lock);
	INIT_WORK(&peer_db->ext_rate_link_flush_work,
		  ta_ext_rate_link_flush_work_fn);
	INIT_WORK(&peer_db->ext_rate_link_destroy_work,
		  ta_ext_rate_link_destroy_work_fn);
	peer_db->ext_rate_link_flush_mask = 0;
	peer_db->wiphy            = peer_obj->wiphy;
	/*
	 * The driver/cfg80211 owns wiphy. TA keeps it opaque and only passes it
	 * back to cfg80211 while producing telemetry vendor events.
	 */
	peer_db->peer_cookie      = peer_obj->peer_cookie;
	peer_db->is_primary_link       = peer_obj->is_primary_link;
	peer_db->ext_rate_link_enabled = peer_obj->ext_rate_link_enabled;
	peer_db->link_id               = peer_obj->ieee_link_id;
	peer_db->primary_link_id_cached = peer_obj->primary_link_id;

	/* Allocate rate caches — only when dp_stats_mask knob is enabled */
	if (peer_db->ext_rate_link_enabled) {
		peer_db->tx_rate_stats = kzalloc(
			sizeof(struct wlan_peer_tx_rate_stats), GFP_ATOMIC);
		peer_db->rx_rate_stats = kzalloc(
			 sizeof(struct wlan_peer_rx_rate_stats), GFP_ATOMIC);

		if (peer_db->tx_rate_stats) {
			for (cache_idx = 0;
			     cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
			     cache_idx++)
				peer_db->tx_rate_stats->slots[cache_idx].ratecode =
					WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX;
		}
		if (peer_db->rx_rate_stats) {
			for (cache_idx = 0;
			     cache_idx < WLAN_EXT_RATE_LINK_CACHE_SIZE;
			     cache_idx++)
				peer_db->rx_rate_stats->slots[cache_idx].ratecode =
					WLAN_EXT_RATE_LINK_INVALID_CACHE_IDX;
		}

		/* Sojourn accumulator: only for primary link peer */
		if (peer_obj->is_primary_link) {
			peer_db->sojourn = kzalloc(
				sizeof(struct wlan_peer_sojourn_stats), GFP_ATOMIC);
			if (peer_db->sojourn)
				peer_db->sojourn->primary_link_id =
					peer_obj->ieee_link_id;
		}
	}
	/*
	 * link_metrics (tx_link/rx_link) and avg stats (avg_tx/avg_rx) are
	 * embedded in agent_peer_db — already zeroed by the parent kzalloc.
	 * They accumulate only when ext_rate_link_enabled; callbacks check
	 * tx_rate_stats/rx_rate_stats != NULL before updating.
	 */

	spin_lock_bh(&pdev_db->peer_db_lock);
	list_add_tail(&peer_db->node, &pdev_db->peer_db_list);

	ta_print_debug("AgentDB> %s: psoc: %p psoc_id: %d pdev: %p pdev_id: %d \n peer: %p peer_mac: %s\n",__func__,
			peer_db->psoc_obj_ptr, peer_obj->psoc_id,
			peer_db->pdev_obj_ptr, peer_obj->pdev_id,
			peer_db->peer_obj_ptr, print_mac_addr(&peer_db->peer_mac_addr[0]));

	if (telemetry_get_pext_stats_config(psoc_db)) {
		if (!g_agent_obj.peer_stats_timer_enabled) {
			telemetry_peer_stats_timer_init();
			g_agent_obj.peer_stats_timer_enabled = true;
		}
	}

	pdev_db->num_peers++;
	spin_unlock_bh(&pdev_db->peer_db_lock);
	spin_unlock_bh(&g_agent_obj.agent_lock);
	return status;
}


static int telemetry_agent_psoc_destroy_handler(void *arg, struct agent_psoc_obj *psoc_obj)
{
	int status = STATUS_SUCCESS;
	struct agent_soc_db *psoc_db = NULL;

	ta_print_debug("Agent> %s: psoc: %p psoc_id: %d\n",__func__,
			psoc_obj->psoc_back_pointer, psoc_obj->psoc_id);
	if (psoc_obj->psoc_id >= MAX_SOCS_DB)
		return STATUS_FAIL;

	/*
	 * Peer-destroy work carries a wiphy pointer for its final event. Drain
	 * it before the SoC/radio lifetime can end.
	 */
	if (ta_ext_rate_link_wq)
		flush_workqueue(ta_ext_rate_link_wq);

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[psoc_obj->psoc_id];
	psoc_db->psoc_obj_ptr = NULL;
	psoc_db->num_pdevs = 0;
	g_agent_obj.agent_db.num_socs--;
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return status;
}

static int telemetry_agent_pdev_destroy_handler(void *arg, struct agent_pdev_obj *pdev_obj)

{
	int status = STATUS_SUCCESS;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	int bit_type, bit_idx;
	uint16_t peer_id;

	ta_print_debug("Agent> %s: psoc: %p psoc_id: %d pdev: %p pdev_id: %d \n",__func__,
			pdev_obj->psoc_back_pointer, pdev_obj->psoc_id,
			pdev_obj->pdev_back_pointer, pdev_obj->pdev_id);
	if (pdev_obj->psoc_id >= MAX_SOCS_DB ||
	    pdev_obj->pdev_id >= MAX_PDEV_LINKS_DB)
		return STATUS_FAIL;

	/* Complete deferred final events while this pdev's wiphy is valid. */
	if (ta_ext_rate_link_wq)
		flush_workqueue(ta_ext_rate_link_wq);

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[pdev_obj->psoc_id];
	pdev_db = &psoc_db->pdev_db[pdev_obj->pdev_id];

	/* Clear all breach notification bits for this PDEV */
	for (peer_id = 0; peer_id < ATH12K_MAX_PEER_ID; peer_id++) {
		for (bit_type = 0; bit_type < BREACH_TYPE_MAX; bit_type++) {
			bit_idx = BREACH_BIT_INDEX(peer_id, bit_type);
			clear_bit(bit_idx, pdev_db->breach_notified_mask);
		}
	}

	pdev_db->psoc_obj_ptr = NULL;
	pdev_db->pdev_obj_ptr = NULL;
	psoc_db->num_pdevs--;
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return status;
}

static int  telemetry_agent_peer_destroy_handler(void *arg, struct agent_peer_obj *peer_obj)
{
	int status = STATUS_SUCCESS;
	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct list_head *node;
	struct list_head *node_remove = NULL;
	struct agent_peer_db *peer_db = NULL;
	struct agent_peer_db *peer_db_remove = NULL;
	bool destroy_peer_removed = false;
	int i, bit_idx;

	if (peer_obj->psoc_id >= MAX_SOCS_DB ||
	    peer_obj->pdev_id >= MAX_PDEV_LINKS_DB)
		return STATUS_FAIL;

	spin_lock_bh(&g_agent_obj.agent_lock);
	psoc_db = &g_agent_obj.agent_db.psoc_db[peer_obj->psoc_id];
	if (!psoc_db->psoc_obj_ptr) {
		ta_print_error("%s: peer DB destroy failed as psoc DB not created for soc_id: %d\n",
				__func__, peer_obj->psoc_id);
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}

	pdev_db = &psoc_db->pdev_db[peer_obj->pdev_id];
	if (!pdev_db->pdev_obj_ptr) {
		ta_print_error("%s: peer DB destroy failed as pdev DB not pdev_id: %d\n",
				__func__, peer_obj->pdev_id);
		spin_unlock_bh(&g_agent_obj.agent_lock);
		return STATUS_FAIL;
	}

	spin_lock_bh(&pdev_db->peer_db_lock);
		list_for_each(node, &pdev_db->peer_db_list) {
			peer_db = list_entry(node, struct agent_peer_db, node);
			if (!peer_db) {
				ta_print_error("Peer ctx is null");
				continue;
			}

			if (peer_obj->peer_back_pointer ==
			    peer_db->peer_obj_ptr) {
				node_remove = node;
				peer_db_remove = peer_db;
				break;
			}
		}

	if (node_remove && peer_db_remove) {
		destroy_peer_removed = true;
		peer_db_remove->primary_link_id_cached =
			peer_obj->primary_link_id;
		peer_db_remove->is_primary_link = peer_obj->is_primary_link;
		if (peer_db_remove->peer_id < ATH12K_MAX_PEER_ID) {
			for (i = 0; i < BREACH_TYPE_MAX; i++) {
				bit_idx = BREACH_BIT_INDEX(peer_db_remove->peer_id, i);
				clear_bit(bit_idx, pdev_db->breach_notified_mask);
			}
		} else {
			ta_print_debug("%s: Invalid peer_id %u, skipping breach mask clear\n",
				       __func__, peer_db_remove->peer_id);
		}
		list_del(node_remove);
		/*
		 * cancel_work_sync(), final event delivery, and freeing may sleep,
		 * so those teardown steps are deferred to process context.  The
		 * pointer-only sojourn ownership transfer is safe below while the
		 * database spinlocks still serialize peer lifetime.
		 */

		pdev_db->num_peers--;
	} else {
		ta_print_error("%s: Node not found\n", __func__);
	}

	spin_unlock_bh(&pdev_db->peer_db_lock);
	/*
	 * Move MLD sojourn ownership before releasing agent_lock so a flush on
	 * the surviving primary cannot observe the pre-migration ownership.  The
	 * deferred worker repeats the lookup as a second chance if the target was
	 * not present yet.
	 */
	if (destroy_peer_removed && peer_db_remove->ext_rate_link_enabled)
		ta_migrate_sojourn_on_peer_delete_locked(peer_db_remove);
	spin_unlock_bh(&g_agent_obj.agent_lock);

	if (destroy_peer_removed && peer_db_remove) {
		if (peer_db_remove->ext_rate_link_enabled) {
			if (!ta_ext_rate_link_wq) {
				pr_err("TA_FINAL_FLUSH: workqueue unavailable peer_id=%u\n",
				       peer_db_remove->peer_id);
				kfree(peer_db_remove->tx_rate_stats);
				kfree(peer_db_remove->rx_rate_stats);
				kfree(peer_db_remove->sojourn);
				kfree(peer_db_remove);
			} else if (!queue_work(ta_ext_rate_link_wq,
					       &peer_db_remove->ext_rate_link_destroy_work)) {
				ta_print_debug("final flush destroy work already queued peer_id=%u\n",
					       peer_db_remove->peer_id);
			}
		} else {
			kfree(peer_db_remove);
		}
	}
	return status;
}

static int telemetry_agent_set_param_handler(int command, int value)
{
	int status = STATUS_SUCCESS;

	switch (command)
	{
	case AGENT_SET_DEBUG_LEVEL:
		g_agent_obj.debug_mask = value;
		ta_print_debug("Agent > %s debug_mask=%d",
			       __func__, g_agent_obj.debug_mask);
		break;
	default:
		break;
	}
	return status;
}

static int telemetry_agent_get_param_handler(int command)
{
	int status = STATUS_SUCCESS;

	return status;
}


int telemetry_mac_addr_cmp(uint8_t *mac_a, uint8_t *mac_b)
{
	int i;

	for (i = 0; i < TELEMETRY_MAC_ADDR_SIZE; i++) {
		if (mac_a[i] != mac_b[i])
			return 1;
	}

	return 0;
}

static int telemetry_peer_sla_detect(uint8_t *peer_mac,
				     uint32_t packet_error_rate,
				     uint32_t retries_threshold,
				     uint32_t mcs_min_threshold,
				     uint32_t mcs_max_threshold,
				     uint32_t min_thruput_rate,
				     uint32_t max_thruput_rate)
{
	int num_socs_index, num_pdevs_index;

	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	struct list_head *node;

	spin_lock_bh(&g_agent_obj.agent_lock);
	for (num_socs_index = 0; num_socs_index < MAX_SOCS_DB; num_socs_index++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[num_socs_index];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		for (num_pdevs_index = 0; num_pdevs_index < MAX_PDEV_LINKS_DB; num_pdevs_index++) {
			pdev_db = &psoc_db->pdev_db[num_pdevs_index];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db,
						     node);
				if (peer_db &&
				   (telemetry_mac_addr_cmp(peer_mac, peer_db->peer_mac_addr)) == 0) {
					peer_db->peer_stats.peer_tx_stats_threshold.packet_error_rate =
										 packet_error_rate;
					peer_db->peer_stats.peer_tx_stats_threshold.retries_threshold =
										 retries_threshold;
					peer_db->peer_stats.peer_tx_stats_threshold.mcs_min_threshold =
										 mcs_min_threshold;
					peer_db->peer_stats.peer_tx_stats_threshold.mcs_max_threshold =
										 mcs_max_threshold;
					peer_db->peer_stats.peer_tx_stats_threshold.min_thruput_rate =
										 min_thruput_rate;
					peer_db->peer_stats.peer_tx_stats_threshold.max_thruput_rate =
										 max_thruput_rate;
				}
			}
			spin_unlock_bh(&pdev_db->peer_db_lock);
		}
	}
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return 0;

}

static int telemetry_agent_pull_tx_peer_stats(uint8_t *peer_mac,
					      uint32_t *min_tput,
					      uint32_t *max_tput,
					      uint32_t *avg_tput,
					      uint32_t *per,
					      uint32_t *retries_pct)
{
	int num_socs_index, num_pdevs_index;

	struct agent_soc_db *psoc_db = NULL;
	struct agent_pdev_db *pdev_db = NULL;
	struct agent_peer_db *peer_db = NULL;
	struct list_head *node;

	spin_lock_bh(&g_agent_obj.agent_lock);
	for (num_socs_index = 0; num_socs_index < MAX_SOCS_DB; num_socs_index++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[num_socs_index];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		for (num_pdevs_index = 0; num_pdevs_index < MAX_PDEV_LINKS_DB; num_pdevs_index++) {
			pdev_db = &psoc_db->pdev_db[num_pdevs_index];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			spin_lock_bh(&pdev_db->peer_db_lock);
			list_for_each(node, &pdev_db->peer_db_list) {
				peer_db = list_entry(node, struct agent_peer_db,
						     node);
				if (peer_db &&
				   (telemetry_mac_addr_cmp(peer_mac, peer_db->peer_mac_addr)) == 0) {
					*min_tput = peer_db->peer_stats.derived_peer_stats.min_throughput;
					*max_tput = peer_db->peer_stats.derived_peer_stats.max_throughput;
					*avg_tput = peer_db->peer_stats.derived_peer_stats.avg_throughput;
					*per = peer_db->peer_stats.peer_per_retries_stats.packet_error_rate;
					*retries_pct = peer_db->peer_stats.peer_per_retries_stats.retries_percentage;
					spin_unlock_bh(&pdev_db->peer_db_lock);
					spin_unlock_bh(&g_agent_obj.agent_lock);
					return 0;
				}
			}
			spin_unlock_bh(&pdev_db->peer_db_lock);
		}
	}
	spin_unlock_bh(&g_agent_obj.agent_lock);

	return 0;

}

static int telemetry_set_rssi_rate_threshold(uint8_t type, uint32_t value)
{
	switch (type) {
	case THRESHOLD_RSSI_MIN:
		g_agent_obj.rssi_rate_thresh.rssi_min_threshold = (int32_t)value;
		ta_print_debug("Agent > Set rssi_min_threshold: %d\n", (int32_t)value);
		break;
	case THRESHOLD_RSSI_MAX:
		g_agent_obj.rssi_rate_thresh.rssi_max_threshold = (int32_t)value;
		ta_print_debug("Agent > Set rssi_max_threshold: %d\n", (int32_t)value);
		break;
	case THRESHOLD_ACKRSSI_MIN:
		g_agent_obj.rssi_rate_thresh.ackrssi_min_threshold = (int32_t)value;
		ta_print_debug("Agent > Set ackrssi_min_threshold: %d\n", (int32_t)value);
		break;
	case THRESHOLD_ACKRSSI_MAX:
		g_agent_obj.rssi_rate_thresh.ackrssi_max_threshold = (int32_t)value;
		ta_print_debug("Agent > Set ackrssi_max_threshold: %d\n", (int32_t)value);
		break;
	case THRESHOLD_TXRATE_MIN:
		g_agent_obj.rssi_rate_thresh.txrate_min_threshold = value;
		ta_print_debug("Agent > Set txrate_min_threshold: %u\n", value);
		break;
	case THRESHOLD_TXRATE_MAX:
		g_agent_obj.rssi_rate_thresh.txrate_max_threshold = value;
		ta_print_debug("Agent > Set txrate_max_threshold: %u\n", value);
		break;
	case THRESHOLD_RXRATE_MIN:
		g_agent_obj.rssi_rate_thresh.rxrate_min_threshold = value;
		ta_print_debug("Agent > Set rxrate_min_threshold: %u\n", value);
		break;
	case THRESHOLD_RXRATE_MAX:
		g_agent_obj.rssi_rate_thresh.rxrate_max_threshold = value;
		ta_print_debug("Agent > Set rxrate_max_threshold: %u\n", value);
		break;
	default:
		ta_print_error("Agent > Invalid threshold type: %u\n", type);
		return -1;
	}

	return 0;
}

static int telemetry_print_rssi_rate_thresholds(void)
{
	struct agent_rssi_rate_thresholds *thresh = &g_agent_obj.rssi_rate_thresh;
	uint8_t enabled_mask = thresh->enabled_mask;

	ta_print_info("========================================================================\n");
	ta_print_info("                    RSSI/Rate Thresholds Status\n");
	ta_print_info("========================================================================\n");
	ta_print_info("%-20s | %-10s | %-10s\n",
	       "Threshold Type", "Value", "Enabled");
	ta_print_info("------------------------------------------------------------------------\n");
	ta_print_info("%-20s | %-10d | %-10s\n",
	       "RSSI Min",
	       thresh->rssi_min_threshold,
	       (enabled_mask & (1 << THRESHOLD_RSSI_MIN)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10d | %-10s\n",
	       "RSSI Max",
	       thresh->rssi_max_threshold,
	       (enabled_mask & (1 << THRESHOLD_RSSI_MAX)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10d | %-10s\n",
	       "ACK RSSI Min",
	       thresh->ackrssi_min_threshold,
	       (enabled_mask & (1 << THRESHOLD_ACKRSSI_MIN)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10d | %-10s\n",
	       "ACK RSSI Max",
	       thresh->ackrssi_max_threshold,
	       (enabled_mask & (1 << THRESHOLD_ACKRSSI_MAX)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10u | %-10s\n",
	       "TX Rate Min",
	       thresh->txrate_min_threshold,
	       (enabled_mask & (1 << THRESHOLD_TXRATE_MIN)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10u | %-10s\n",
	       "TX Rate Max",
	       thresh->txrate_max_threshold,
	       (enabled_mask & (1 << THRESHOLD_TXRATE_MAX)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10u | %-10s\n",
	       "RX Rate Min",
	       thresh->rxrate_min_threshold,
	       (enabled_mask & (1 << THRESHOLD_RXRATE_MIN)) ? "Yes" : "No");
	ta_print_info("%-20s | %-10u | %-10s\n",
	       "RX Rate Max",
	       thresh->rxrate_max_threshold,
	       (enabled_mask & (1 << THRESHOLD_RXRATE_MAX)) ? "Yes" : "No");
	ta_print_info("========================================================================\n");
	ta_print_info("\n");
	ta_print_info("Enabled Mask: %u\n", enabled_mask);
	ta_print_info("Breach notification status is tracked per-peer.\n");

	return 0;
}

static int telemetry_set_rssi_rate_breach_mask(uint8_t new_mask)
{
	uint8_t old_mask = g_agent_obj.rssi_rate_thresh.enabled_mask;
	uint8_t disabled_bits = old_mask & ~new_mask;
	int soc_idx, pdev_idx, bit_type, bit_idx;
	uint16_t peer_id;
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;

	g_agent_obj.rssi_rate_thresh.enabled_mask = new_mask;

	if (!disabled_bits) {
		ta_print_debug("Agent > Set breach mask: 0x%02X (no bits disabled)\n", new_mask);
		return 0;
	}

	/* Clear notification bits for disabled breach types across all PDevs */
	for (soc_idx = 0; soc_idx < MAX_SOCS_DB; soc_idx++) {
		psoc_db = &g_agent_obj.agent_db.psoc_db[soc_idx];
		if (!psoc_db->psoc_obj_ptr)
			continue;

		for (pdev_idx = 0; pdev_idx < MAX_PDEV_LINKS_DB; pdev_idx++) {
			pdev_db = &psoc_db->pdev_db[pdev_idx];
			if (!pdev_db->pdev_obj_ptr)
				continue;

			for (peer_id = 0; peer_id < ATH12K_MAX_PEER_ID; peer_id++) {
				for (bit_type = 0; bit_type < BREACH_TYPE_MAX; bit_type++) {
					if (disabled_bits & (1 << bit_type)) {
						bit_idx = BREACH_BIT_INDEX(peer_id, bit_type);
						clear_bit(bit_idx, pdev_db->breach_notified_mask);
					}
				}
			}
		}
	}

	ta_print_debug("Agent > Set breach mask: 0x%02X (cleared bits 0x%02X from all peers)\n",
	               new_mask, disabled_bits);

	return 0;
}

static int telemetry_get_rssi_rate_threshold(uint8_t type)
{
	switch (type) {
	case THRESHOLD_RSSI_MIN:
		return g_agent_obj.rssi_rate_thresh.rssi_min_threshold;
	case THRESHOLD_RSSI_MAX:
		return g_agent_obj.rssi_rate_thresh.rssi_max_threshold;
	case THRESHOLD_ACKRSSI_MIN:
		return g_agent_obj.rssi_rate_thresh.ackrssi_min_threshold;
	case THRESHOLD_ACKRSSI_MAX:
		return g_agent_obj.rssi_rate_thresh.ackrssi_max_threshold;
	case THRESHOLD_TXRATE_MIN:
		return g_agent_obj.rssi_rate_thresh.txrate_min_threshold;
	case THRESHOLD_TXRATE_MAX:
		return g_agent_obj.rssi_rate_thresh.txrate_max_threshold;
	case THRESHOLD_RXRATE_MIN:
		return g_agent_obj.rssi_rate_thresh.rxrate_min_threshold;
	case THRESHOLD_RXRATE_MAX:
		return g_agent_obj.rssi_rate_thresh.rxrate_max_threshold;
	default:
		return 0;
	}
}

static uint8_t telemetry_get_rssi_rate_breach_mask(void)
{
	return g_agent_obj.rssi_rate_thresh.enabled_mask;
}

static int telemetry_set_hysteresis(uint8_t type, uint32_t value)
{
	if (type == HYSTERESIS_TYPE_RSSI) {
		g_agent_obj.rssi_rate_thresh.rssi_hysteresis = value;
		ta_print_debug("Agent > Set rssi_hysteresis: %u\n", value);
	} else if (type == HYSTERESIS_TYPE_RATE) {
		g_agent_obj.rssi_rate_thresh.rate_hysteresis = value;
		ta_print_debug("Agent > Set rate_hysteresis: %u\n", value);
	} else {
		return -EINVAL;
	}
	return 0;
}

static int telemetry_get_hysteresis(uint8_t type, uint64_t *hyst_value)
{
	if (!hyst_value)
		return -EINVAL;

	if (type == HYSTERESIS_TYPE_RSSI) {
		*hyst_value = g_agent_obj.rssi_rate_thresh.rssi_hysteresis;
		return 0;
	} else if (type == HYSTERESIS_TYPE_RATE) {
		*hyst_value = g_agent_obj.rssi_rate_thresh.rate_hysteresis;
		return 0;
	}

	return -EINVAL;
}

static inline void calculate_rssi_band(int32_t threshold, uint32_t hysteresis,
                                       int32_t *lower, int32_t *upper)
{
	/* Calculate lower bound */
	if (hysteresis > (uint32_t)(threshold - RSSI_MIN_VALID)) {
		*lower = RSSI_MIN_VALID;
	} else {
		*lower = threshold - (int32_t)hysteresis;
	}

	/* Calculate upper bound */
	if (hysteresis > (uint32_t)(0 - threshold)) {
		*upper = 0;
	} else {
		*upper = threshold + (int32_t)hysteresis;
	}
}

static inline void calculate_rate_band(uint32_t threshold, uint32_t hysteresis,
                                       uint32_t *lower, uint32_t *upper)
{
	/* Calculate lower bound */
	if (hysteresis > threshold) {
		*lower = 0;
	} else {
		*lower = threshold - hysteresis;
	}

	/* Calculate upper bound */
	if (hysteresis > U32_MAX - threshold) {
		*upper = U32_MAX;
	} else {
		*upper = threshold + hysteresis;
	}
}

static int telemetry_notify_rssi_rate_breach(struct agent_pdev_db *pdev_db,
					      uint16_t peer_id,
					      uint8_t *peer_mac,
					      uint8_t breach_type,
					      uint32_t threshold_value,
					      uint32_t detected_value,
					      bool set_clear)
{
	int bit_idx = BREACH_BIT_INDEX(peer_id, breach_type);
	bool already_notified = test_bit(bit_idx, pdev_db->breach_notified_mask);

	if (already_notified == set_clear) {
		return 0;
	}

	if (set_clear) {
		set_bit(bit_idx, pdev_db->breach_notified_mask);
	} else {
		clear_bit(bit_idx, pdev_db->breach_notified_mask);
	}

	if (g_agent_ops && g_agent_ops->agent_notify_rssi_rate_breach) {
		g_agent_ops->agent_notify_rssi_rate_breach(peer_mac, breach_type,
							    threshold_value,
							    detected_value,
							    set_clear);
	}

	return 0;
}

/**
 * telemetry_update_rssi_rate_breach - Unified breach detection handler
 * @soc_id: SOC ID
 * @pdev_id: PDEV ID
 * @peer_id: Peer ID
 * @peer_mac: Peer MAC address
 * @path_type: PATH_TYPE_RX (0) or PATH_TYPE_TX (1)
 * @rssi_value: RSSI (if path_type=0) or ACK RSSI (if path_type=1)
 * @rate_value: RX rate (if path_type=0) or TX rate (if path_type=1)
 */
static int telemetry_update_rssi_rate_breach(uint8_t soc_id,
					     uint8_t pdev_id,
					     uint16_t peer_id,
					     uint8_t *peer_mac,
					     uint8_t path_type,
					     int32_t rssi_value,
					     uint32_t rate_value)
{
	struct agent_rssi_rate_thresholds *thresh = &g_agent_obj.rssi_rate_thresh;
	struct agent_soc_db *psoc_db;
	struct agent_pdev_db *pdev_db;
	uint8_t enabled_mask = thresh->enabled_mask;

	uint32_t rssi_hyst = thresh->rssi_hysteresis;
	uint32_t rate_hyst = thresh->rate_hysteresis;

	int32_t rssi_thresh, rssi_lower, rssi_upper;
	uint32_t rate_thresh, rate_lower, rate_upper;
	uint8_t breach_type;

	if (!peer_mac) {
		ta_print_error("Agent > peer_mac is NULL\n");
		return -EINVAL;
	}

	if (peer_id >= ATH12K_MAX_PEER_ID) {
		ta_print_error("Agent > Invalid peer_id: %u\n", peer_id);
		return -EINVAL;
	}

	if (soc_id >= MAX_SOCS_DB) {
		ta_print_error("Agent > Invalid soc_id: %u\n", soc_id);
		return -EINVAL;
	}

	psoc_db = &g_agent_obj.agent_db.psoc_db[soc_id];
	if (!psoc_db->psoc_obj_ptr) {
		ta_print_error("Agent > SOC not initialized for soc_id: %u\n", soc_id);
		return -EINVAL;
	}

	if (pdev_id >= MAX_PDEV_LINKS_DB) {
		ta_print_error("Agent > Invalid pdev_id: %u\n", pdev_id);
		return -EINVAL;
	}

	pdev_db = &psoc_db->pdev_db[pdev_id];
	if (!pdev_db->pdev_obj_ptr) {
		ta_print_error("Agent > PDEV not initialized for pdev_id: %u\n", pdev_id);
		return -EINVAL;
	}

	if (path_type == PATH_TYPE_RX) {
		/* RSSI Min */
		breach_type = BREACH_TYPE_RSSI_MIN;
		if (enabled_mask & (1 << breach_type)) {
			rssi_thresh = thresh->rssi_min_threshold;
			calculate_rssi_band(rssi_thresh, rssi_hyst, &rssi_lower, &rssi_upper);

			if (rssi_value < rssi_lower) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, true);
			} else if ((rssi_hyst == 0 && rssi_value >= rssi_upper) ||
			           (rssi_hyst > 0 && rssi_value > rssi_upper)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, false);
			}
		}

		/* RSSI Max */
		breach_type = BREACH_TYPE_RSSI_MAX;
		if (enabled_mask & (1 << breach_type)) {
			rssi_thresh = thresh->rssi_max_threshold;
			calculate_rssi_band(rssi_thresh, rssi_hyst, &rssi_lower, &rssi_upper);

			if (rssi_value > rssi_upper) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, true);
			} else if ((rssi_hyst == 0 && rssi_value <= rssi_lower) ||
			           (rssi_hyst > 0 && rssi_value < rssi_lower)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, false);
			}
		}

		/* RX Rate Min */
		breach_type = BREACH_TYPE_RXRATE_MIN;
		if (enabled_mask & (1 << breach_type)) {
			rate_thresh = thresh->rxrate_min_threshold;
			calculate_rate_band(rate_thresh, rate_hyst, &rate_lower, &rate_upper);

			if (rate_value < rate_lower) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, true);
			} else if ((rate_hyst == 0 && rate_value >= rate_upper) ||
			           (rate_hyst > 0 && rate_value > rate_upper)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, false);
			}
		}

		/* RX Rate Max */
		breach_type = BREACH_TYPE_RXRATE_MAX;
		if (enabled_mask & (1 << breach_type)) {
			rate_thresh = thresh->rxrate_max_threshold;
			calculate_rate_band(rate_thresh, rate_hyst, &rate_lower, &rate_upper);

			if (rate_value > rate_upper) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, true);
			} else if ((rate_hyst == 0 && rate_value <= rate_lower) ||
			           (rate_hyst > 0 && rate_value < rate_lower)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, false);
			}
		}

	} else if (path_type == PATH_TYPE_TX) {
		/* ACK RSSI Min */
		breach_type = BREACH_TYPE_ACKRSSI_MIN;
		if (enabled_mask & (1 << breach_type)) {
			rssi_thresh = thresh->ackrssi_min_threshold;
			calculate_rssi_band(rssi_thresh, rssi_hyst, &rssi_lower, &rssi_upper);

			if (rssi_value < rssi_lower) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, true);
			} else if ((rssi_hyst == 0 && rssi_value >= rssi_upper) ||
			           (rssi_hyst > 0 && rssi_value > rssi_upper)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, false);
			}
		}

		/* ACK RSSI Max */
		breach_type = BREACH_TYPE_ACKRSSI_MAX;
		if (enabled_mask & (1 << breach_type)) {
			rssi_thresh = thresh->ackrssi_max_threshold;
			calculate_rssi_band(rssi_thresh, rssi_hyst, &rssi_lower, &rssi_upper);

			if (rssi_value > rssi_upper) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, true);
			} else if ((rssi_hyst == 0 && rssi_value <= rssi_lower) ||
			           (rssi_hyst > 0 && rssi_value < rssi_lower)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, (uint32_t)rssi_thresh,
								   (uint32_t)rssi_value, false);
			}
		}

		/* TX Rate Min */
		breach_type = BREACH_TYPE_TXRATE_MIN;
		if (enabled_mask & (1 << breach_type)) {
			rate_thresh = thresh->txrate_min_threshold;
			calculate_rate_band(rate_thresh, rate_hyst, &rate_lower, &rate_upper);

			if (rate_value < rate_lower) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, true);
			} else if ((rate_hyst == 0 && rate_value >= rate_upper) ||
			           (rate_hyst > 0 && rate_value > rate_upper)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, false);
			}
		}

		/* TX Rate Max */
		breach_type = BREACH_TYPE_TXRATE_MAX;
		if (enabled_mask & (1 << breach_type)) {
			rate_thresh = thresh->txrate_max_threshold;
			calculate_rate_band(rate_thresh, rate_hyst, &rate_lower, &rate_upper);

			if (rate_value > rate_upper) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, true);
			} else if ((rate_hyst == 0 && rate_value <= rate_lower) ||
			           (rate_hyst > 0 && rate_value < rate_lower)) {
				telemetry_notify_rssi_rate_breach(pdev_db, peer_id, peer_mac,
								   breach_type, rate_thresh,
								   rate_value, false);
			}
		}
	}

	return 0;
}

struct telemetry_agent_ops agent_ops = {
	agent_psoc_create_handler:telemetry_agent_psoc_create_handler,
	agent_psoc_destroy_handler:telemetry_agent_psoc_destroy_handler,
	agent_pdev_create_handler:telemetry_agent_pdev_create_handler,
	agent_pdev_destroy_handler:telemetry_agent_pdev_destroy_handler,
	agent_peer_create_handler:telemetry_agent_peer_create_handler,
	agent_peer_destroy_handler:telemetry_agent_peer_destroy_handler,
	agent_set_param:telemetry_agent_set_param_handler,
	agent_get_param:telemetry_agent_get_param_handler,
	agent_notify_app_event:telemetry_agent_notify_app_init,
	agent_notify_emesh_event:telemetry_agent_notifiy_emesh_init_deinit,
	agent_dynamic_app_init_deinit_notify:telemetry_agent_dynamic_app_init_deinit_notify,
	agent_peer_sla_stats_threshold:telemetry_peer_sla_detect,
	agent_pull_tx_peer_stats: telemetry_agent_pull_tx_peer_stats,

	/* SAWF-ops */
	sawf_set_sla_dtct_cfg: telemetry_sawf_set_sla_detect_cfg,
	sawf_set_sla_cfg: telemetry_sawf_set_sla_cfg,
	sawf_set_svclass_cfg: telemetry_sawf_set_svclass_cfg,
	sawf_updt_delay_mvng: telemetry_sawf_set_mov_avg_params,
	sawf_updt_sla_params: telemetry_sawf_set_sla_params,
	sawf_alloc_peer: telemetry_sawf_alloc_peer,
	sawf_updt_queue_info: telemetry_sawf_update_queue_info,
	sawf_update_msduq_info: telemetry_sawf_update_msdu_queue_info,
	sawf_clear_msduq_info: telemetry_sawf_clear_msdu_queue_info,
	sawf_free_peer: telemetry_sawf_free_peer,
	sawf_peer_stats_reset: telemetry_sawf_peer_stats_reset,
	sawf_push_delay: telemetry_sawf_update_peer_delay,
	sawf_push_delay_mvng: telemetry_sawf_update_peer_delay_mov_avg,
	sawf_push_msdu_drop: telemetry_sawf_update_msdu_drop,
	sawf_pull_rate: telemetry_sawf_get_rate,
	sawf_pull_tx_rate: telemetry_sawf_get_tx_rate,
	sawf_pull_mov_avg: telemetry_sawf_pull_mov_avg,
	sawf_reset_peer_stats: telemetry_sawf_reset_peer_stats,
	sawf_set_sla_detect_config:telemetry_sawf_set_sla_detect_config,
	sawf_set_sla_config: telemetry_sawf_set_sla_config,
	agent_set_rssi_rate_threshold: telemetry_set_rssi_rate_threshold,
	agent_print_rssi_rate_thresholds: telemetry_print_rssi_rate_thresholds,
	agent_set_rssi_rate_breach_mask: telemetry_set_rssi_rate_breach_mask,
	agent_get_rssi_rate_threshold: telemetry_get_rssi_rate_threshold,
	agent_get_rssi_rate_breach_mask: telemetry_get_rssi_rate_breach_mask,
	agent_update_rssi_rate_breach: telemetry_update_rssi_rate_breach,
	agent_set_hysteresis: telemetry_set_hysteresis,
	agent_get_hysteresis: telemetry_get_hysteresis,
	agent_ext_rate_link_stats_flush_radio:
		telemetry_ext_rate_link_stats_flush_radio,
};

static int telemetry_agent_init_module_basic(void)
{
	int status = 0;

	INIT_DELAYED_WORK(&g_agent_obj.rm_telemetry.stats_work_init_main, telemetry_agent_stats_work_init_main);
	INIT_DELAYED_WORK(&g_agent_obj.rm_telemetry.stats_work_dynamic_init_main, telemetry_agent_stats_work_dynamic_init_main);

	return status;
}

static inline void telemetry_agent_free_basic_mem(void)
{
}

static inline void telemetry_agent_remove_workqueues_basic(void)
{
	cancel_delayed_work_sync(&g_agent_obj.rm_telemetry.stats_work_init_main);
	cancel_delayed_work_sync(&g_agent_obj.rm_telemetry.stats_work_dynamic_init_main);
}

#ifdef TELEMETRY_AGENT_256M
static inline void telemetry_agent_free_enhanched_mem(void)
{
}

static inline int telemetry_agent_init_module_enhanched(void)
{
	return 0;
}

static inline void telemetry_agent_remove_workqueues_enhanched(void)
{
}

#else /* TELEMETRY_AGENT_256M */

static inline void telemetry_agent_remove_workqueues_enhanched(void)
{
	cancel_delayed_work_sync(&g_agent_obj.emesh_stats_work_periodic);
	cancel_delayed_work_sync(&g_agent_obj.rm_telemetry.stats_work_init_energysvc);
	cancel_delayed_work_sync(&g_agent_obj.rm_telemetry.stats_work_periodic_energysvc);
}

static inline int telemetry_agent_init_module_enhanched(void)
{
	int status = 0;

	emesh_stats_buffer = kzalloc(sizeof(struct telemetry_emesh_buffer),GFP_ATOMIC);
	if (!emesh_stats_buffer)
	{
		ta_print_error("emesh stats buffer alloc failed");
		return -EPERM;
	}

	energysvc_stats_buffer = kzalloc(sizeof(struct telemetry_energysvc_buffer),GFP_ATOMIC);
	if (!energysvc_stats_buffer)
	{
		ta_print_error("energy service stats buffer alloc failed");
		kfree(emesh_stats_buffer);
		emesh_stats_buffer = NULL;
		return -EPERM;
	}

	INIT_DELAYED_WORK(&g_agent_obj.emesh_stats_work_periodic, telemetry_emesh_stats_work_periodic);
	INIT_DELAYED_WORK(&g_agent_obj.rm_telemetry.stats_work_init_energysvc, telemetry_agent_stats_work_init_energysvc);
	INIT_DELAYED_WORK(&g_agent_obj.rm_telemetry.stats_work_periodic_energysvc, telemetry_agent_stats_work_periodic_energysvc);

	return status;
}

static inline void telemetry_agent_free_enhanched_mem(void)
{
	kfree(emesh_stats_buffer);
	kfree(energysvc_stats_buffer);
	return;
}
#endif /* TELEMETRY_AGENT_256M*/

static int telemetry_agent_init_module(void)
{
	int ret;

	spin_lock_init(&g_agent_obj.agent_lock);

	if (telemetry_agent_init_module_basic())
		return -EPERM;

	/*
	 * Must exist before any peer create/destroy can queue ext-rate-link
	 * deferred work, and must be drained in telemetry_agent_exit_module()
	 * before the module goes away.
	 */
	ta_ext_rate_link_wq = alloc_workqueue("ta_ext_rate_link", WQ_UNBOUND, 0);
	if (!ta_ext_rate_link_wq) {
		pr_err("TA_REGISTER: ta_ext_rate_link_wq alloc failed\n");
		return -ENOMEM;
	}

	ret = register_telemetry_agent_ops(&agent_ops);
	if (ret)
		goto err_destroy_ext_wq;

	/* Subscribe to TX/RX PPDU and sojourn notifier chains. */
	ret = ath12k_register_ppdu_stats_notifier(&ta_tx_stats_nb,
						  BIT(ATH12K_EVENT_TX_PPDU_STATS_VAL));
	if (ret)
		goto err_unregister_ops;

	ret = ath12k_register_ppdu_stats_notifier(&ta_rx_stats_nb,
						  BIT(ATH12K_EVENT_RX_PPDU_STATS_VAL));
	if (ret)
		goto err_unregister_tx;

	ret = ath12k_register_ppdu_stats_notifier(&ta_sojourn_stats_nb,
						  BIT(ATH12K_EVENT_SOJOURN_STATS_VAL));
	if (ret)
		goto err_unregister_rx;

	if(telemetry_agent_init_relayfs(&g_agent_obj) != STATUS_SUCCESS) {
		ret = -EPERM;
		goto err_unregister_sojourn;
	}

	g_agent_obj.debug_mask = TA_PRINT_ERROR;
	telemetry_sawf_init_ctx();

	ret = telemetry_agent_init_module_enhanched();
	if (!ret)
		return 0;

	telemetry_agent_free_enhanched_mem();
	telemetry_sawf_free_ctx();
	telemetry_agent_deinit_relayfs(&g_agent_obj);
err_unregister_sojourn:
	ath12k_unregister_ppdu_stats_notifier(&ta_sojourn_stats_nb,
					      BIT(ATH12K_EVENT_SOJOURN_STATS_VAL));
err_unregister_rx:
	ath12k_unregister_ppdu_stats_notifier(&ta_rx_stats_nb,
					      BIT(ATH12K_EVENT_RX_PPDU_STATS_VAL));
err_unregister_tx:
	ath12k_unregister_ppdu_stats_notifier(&ta_tx_stats_nb,
					      BIT(ATH12K_EVENT_TX_PPDU_STATS_VAL));
err_unregister_ops:
	telemetry_peer_stats_timer_stop();
	telemetry_agent_remove_workqueues_basic();
	unregister_telemetry_agent_ops(&agent_ops);
err_destroy_ext_wq:
	destroy_workqueue(ta_ext_rate_link_wq);
	ta_ext_rate_link_wq = NULL;
	return ret;
}

static void telemetry_agent_exit_module(void)
{
	/* Unsubscribe from notifier chains. */
	ath12k_unregister_ppdu_stats_notifier(&ta_tx_stats_nb,
					      BIT(ATH12K_EVENT_TX_PPDU_STATS_VAL));
	ath12k_unregister_ppdu_stats_notifier(&ta_rx_stats_nb,
					      BIT(ATH12K_EVENT_RX_PPDU_STATS_VAL));
	ath12k_unregister_ppdu_stats_notifier(&ta_sojourn_stats_nb,
					      BIT(ATH12K_EVENT_SOJOURN_STATS_VAL));
	telemetry_peer_stats_timer_stop();
	telemetry_agent_remove_workqueues_basic();
	telemetry_agent_remove_workqueues_enhanched();
	telemetry_agent_deinit_relayfs(&g_agent_obj);
	telemetry_agent_free_basic_mem();
	telemetry_agent_free_enhanched_mem();
	unregister_telemetry_agent_ops(&agent_ops);

	/*
	 * Drain all pending ext_rate_link_flush_work and
	 * ext_rate_link_destroy_work before the module is unmapped. Must run
	 * after unregister_telemetry_agent_ops(), which is what drives the final
	 * synchronous peer-destroy sweep that queues the last wave of this
	 * work.
	 */
	if (ta_ext_rate_link_wq) {
		destroy_workqueue(ta_ext_rate_link_wq);
		ta_ext_rate_link_wq = NULL;
	}

	memset(&g_agent_obj, 0, sizeof(struct telemetry_agent_object));
	telemetry_sawf_free_ctx();
	return;
}

module_init(telemetry_agent_init_module);
module_exit(telemetry_agent_exit_module);
MODULE_LICENSE("Dual BSD/GPL");
