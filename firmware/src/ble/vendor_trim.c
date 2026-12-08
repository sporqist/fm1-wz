/* SPDX-License-Identifier: GPL-3.0-only */
/* Link-time trim of the JieLi radio libraries (docs/experiments/vendor-trim.md).
 *
 * The libraries are LLVM bitcode. GNU ld extracts an archive member for any
 * symbol that is still undefined before LTO runs, so whole TWS and profile
 * members were pulled in by references that LTO later proved dead. Their
 * surviving remains were KEEP tables, a few always-false checks and their
 * RAM. Every definition below is weak and bitcode (compiled like
 * headphone_radio.c), so the linker resolves these names here and never
 * extracts the member. If a member is pulled in anyway, its strong symbols
 * win and tools/vendor_trim.py fails the build.
 *
 * Unreachable entry points call wz_trim_unreachable(). It is noinline and has
 * a side effect, so a call that LTO cannot prove dead keeps the symbol in
 * fit.elf, and tools/vendor_trim.py rejects the build. Nothing here is
 * reached at run time in either edition.
 *
 * Three groups are kept on purpose. Each one does exactly what the vendor
 * code did in this configuration:
 *  - avrcp_image_handle (bip.c) first returns when bip_info is NULL. bip_info
 *    is only assigned by BIP initialisation. LTO drops that code because
 *    bip_profile_support is 0, so fit.elf has no store to it.
 *  - tws_phone_link_state_change (tws_pair.c) only writes tws_conn when a
 *    byte of tws_conn equals 2. In fit.elf, tws_conn is referenced only by
 *    that function and stays zero.
 *  - The tws_ble_link.c hooks are `rts` and `r0 = 0; rts` in the pinned
 *    archive (sha256 in tools/ble_libs.py).
 * PSM_L2CAP_OBEX is a zero-initialised int. l2cap.c and avctp.c compare
 * against it, and only BIP initialisation sets it, so it stays 0. */
#include <stdint.h>

extern void cpu_assert_debug(void);
__attribute__((noinline)) int wz_trim_unreachable(void)
{
    cpu_assert_debug();
    return 0;
}
#define DEAD(name) __attribute__((weak, noinline)) int name(void) { return wz_trim_unreachable(); }
#define DEAD_DATA(name, size) __attribute__((weak, aligned(4))) unsigned char name[size];

/* ---- Same behaviour in this configuration (see above) ---- */
__attribute__((weak)) const int PSM_L2CAP_OBEX = 0;
__attribute__((weak)) void avrcp_image_handle(void *conn, const uint8_t *attr, int len)
{
    (void)conn; (void)attr; (void)len;
}
__attribute__((weak)) void tws_phone_link_state_change(void *link, int state) { (void)link; (void)state; }
__attribute__((weak)) void tws_phone_ble_link_connection(void) {}
__attribute__((weak)) void tws_phone_ble_link_disconnection(void) {}
__attribute__((weak)) void tws_link_ble_slave_conn_establish_handler(void) {}
__attribute__((weak)) void tws_link_ble_slave_conn_establish_probe_handler(void) {}
__attribute__((weak)) int tws_link_get_ble_role_slave(void) { return 0; }

/* ---- btstack.a profiles we never register: BIP, IAP, PAN/BNEP, SPP, OPP/OBEX/vCard ---- */
DEAD(bip_cmd_io_ctrl)
DEAD(iap_check_conn_for_rfcomm_id)
DEAD(pan_init) DEAD(pan_cmd_io_ctrl)
DEAD(spp_handl_init) DEAD(spp_send_cmd_ioctrl) DEAD(spp_check_conn_for_rfcomm_id)
DEAD(spp_update_handl_init)
DEAD(opp_init) DEAD(opp_cmd_io_ctrl)

/* ---- btctrler.a TWS (true wireless stereo earbud pairs) ---- */
DEAD(tws_le_acc_generation)
DEAD(adv_disable_for_connect_timeout) DEAD(scan_disable_for_connect_timeout)
DEAD(le_tws_connect_timer_handle) DEAD(link_le_adv_try_start_disable) DEAD(link_le_scan_try_start_disable)
DEAD(tws_ble_connect_switch_bredr) DEAD(tws_connect_pause_in_esco) DEAD(tws_le_adv_scan_parm_init)
DEAD(tws_le_clr_esco_indicate) DEAD(tws_le_esco_connect_handle) DEAD(tws_le_get_esco_indicate)
DEAD(tws_le_set_esco_indicate)
DEAD_DATA(tws_link, 80)
DEAD(bredr_esco_tws_link_open) DEAD(bredr_esco_tws_link_close) DEAD(bredr_get_tws_esco_packet)
DEAD(tws_esco_acl_communication) DEAD(tws_esco_suspend_resume) DEAD(tws_esco_transmit_deal)
DEAD(sbc_sync_packet_len)
DEAD_DATA(tws_conn, 176)
DEAD_DATA(fast_search_data, 4)
DEAD_DATA(tws_link_task_ops, 8)
DEAD(get_esco_wait_start_monitor) DEAD(tws_check_can_setup_esco) DEAD(tws_conn_role_switch_lock_ms)
DEAD(tws_conn_switch_is_master) DEAD(tws_conn_tx_event_handler) DEAD(tws_esco_remove_clear_state)
DEAD(tws_esco_role_switch_post) DEAD(tws_host_channel_match) DEAD(tws_link_conn_rx_handler_in_irq)
DEAD(tws_link_conn_start_in_irq) DEAD(tws_lmp_esco_link_setup) DEAD(tws_master_notice_slave_step_fun)
DEAD(tws_phone_link_abandon_sbc_data) DEAD(tws_phone_link_connection)
DEAD(tws_phone_link_connection_wait_role_switch) DEAD(tws_phone_link_del) DEAD(tws_phone_link_detach)
DEAD(tws_phone_link_sbc_data_len) DEAD(tws_post_remove_esco_link) DEAD(tws_post_remove_esco_link_super_timeout)
DEAD(tws_rx_bulk_alloc_in_irq)
DEAD_DATA(tws_sniff, 36)
DEAD(tws_tx_unsniff_req) DEAD(tws_unsniff_with_phone)
DEAD(tws_api_detach) DEAD(tws_api_get_role_internal) DEAD(tws_api_get_tws_state)
DEAD(tws_api_send_data_to_slave) DEAD(tws_api_set_sibling_addr)
