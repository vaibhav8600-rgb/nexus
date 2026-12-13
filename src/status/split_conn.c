/*
 * Split half connect / disconnect, observed rather than guessed.
 *
 * ZMK's split central raises no events at all - not for connect, not for
 * disconnect (`grep raise_zmk_ app/src/split/bluetooth/central.c` returns
 * nothing), and snake-module's peripheral_status.c handler is an empty stub
 * with "do we need this ?" in it. So there is nothing in ZMK to subscribe to.
 *
 * The previous attempt inferred a disconnect from a half going quiet for
 * 150 s. That was wrong twice over: it announced nothing for two and a half
 * minutes after a half actually went away, and it announced a disconnect
 * every time a half simply dozed off between battery reports - which is what
 * the random beeping was.
 *
 * Zephyr's own connection callbacks are the real signal, and they are
 * available on the dongle because the dongle IS the BLE central for both
 * halves. ZMK itself registers three separate callback sets (ble.c,
 * split/central.c, split/peripheral.c), so registering a fourth is the
 * intended way to use this API, not a trick.
 *
 * Role is what separates a half from the host: on a link to a keyboard half
 * the dongle is the central, on the link to the PC it is the peripheral.
 */

#include <nexus/sound.h>
#include <nexus/status.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zmk/ble.h>

#include "../nexus_priv.h"

LOG_MODULE_DECLARE(nexus, CONFIG_NEXUS_LOG_LEVEL);

/*
 * Slots are keyed by peer address, assigned in first-seen order - the same
 * order ZMK's own reserve_peripheral_slot() uses, so slot 0 here is slot 0
 * there and the chirp agrees with the battery card. If a board ever pairs in
 * the other order, CONFIG_NEXUS_SPLIT_SWAP_SIDES flips both together, because
 * both go through the same slot-to-side mapping in status.c.
 */
static bt_addr_le_t g_peer[2];
static bool g_used[2];
static bool g_up[2];

/*
 * Address -> slot, with a fallback that matters more than the fast path.
 *
 * A BLE peer does not have to present the same address every time. With
 * privacy enabled a peripheral advertises a resolvable private address that
 * rotates, and what `bt_conn_get_dst()` hands back can differ between one
 * connection and the next for the same physical half.
 *
 * The first version of this only matched on the address and then took a free
 * slot. After one disconnect/reconnect cycle that produced exactly the bug
 * reported: the disconnect matched the recorded address and chirped, the
 * reconnect arrived under a new address, found no match and no free slot,
 * returned -1, and the connect cue was silently dropped. "Disconnect works,
 * connect does not" is that -1.
 *
 * So an unrecognised address now claims a slot that is currently down, which
 * is almost certainly the same half coming back under a new address. Only a
 * genuine third peripheral - two halves already connected - is refused.
 */
static int slot_for(const bt_addr_le_t *addr)
{
	for (int i = 0; i < 2; i++) {
		if (g_used[i] && bt_addr_le_cmp(&g_peer[i], addr) == 0) {
			return i;
		}
	}
	for (int i = 0; i < 2; i++) {
		if (!g_used[i]) {
			bt_addr_le_copy(&g_peer[i], addr);
			g_used[i] = true;
			return i;
		}
	}
	for (int i = 0; i < 2; i++) {
		if (!g_up[i]) {
			bt_addr_le_copy(&g_peer[i], addr);
			return i;
		}
	}
	/* ponytail: two halves is the only split topology NEXUS renders.
	 * A third peripheral is ignored rather than evicting a live one. */
	return -1;
}

/*
 * A peripheral past the two halves: the NEXUS Touchpad, or anything else a
 * dongle built with CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS above 2 takes.
 * ZMK numbers peripherals by pairing order and keeps it in settings, and
 * the halves pair first, so its number tells: 0 and 1 are halves. Asking
 * is free for a peripheral ZMK already connected (its address is stored,
 * the call only looks it up). Without this the slot_for() fallback below
 * would hand a touchpad a half's slot whenever that half was down.
 */
static bool is_extra_peripheral(const bt_addr_le_t *addr)
{
#if defined(CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS) && CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS > 2
	return zmk_ble_put_peripheral_addr(addr) >= 2;
#else
	ARG_UNUSED(addr);
	return false;
#endif
}

/* True when this link is one of the keyboard halves rather than the host. */
static bool is_peripheral_half(struct bt_conn *conn)
{
	struct bt_conn_info info;

	if (bt_conn_get_info(conn, &info) != 0) {
		return false;
	}
	if (info.type != BT_CONN_TYPE_LE) {
		return false;
	}
	return info.role == BT_CONN_ROLE_CENTRAL;
}

/* Slot for an address we have already seen, or -1. No allocation. */
static int known_slot(const bt_addr_le_t *addr)
{
	for (int i = 0; i < 2; i++) {
		if (g_used[i] && bt_addr_le_cmp(&g_peer[i], addr) == 0) {
			return i;
		}
	}
	return -1;
}

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	if (err != 0U) {
		return;
	}

	const bt_addr_le_t *addr = bt_conn_get_dst(conn);
	int slot = known_slot(addr);

	/*
	 * An address we have already accepted as a half is a half, whatever
	 * bt_conn_get_info() reports this time round. The role test is only
	 * needed to tell a NEW peer from the host, and leaning on it for every
	 * event made the connect path strictly more fragile than the
	 * disconnect path - which is the shape of the bug being chased here:
	 * powering a half off chirps every time, powering it back on does not.
	 */
	if (slot < 0) {
		if (!is_peripheral_half(conn)) {
			LOG_DBG("ignoring connection: not a peripheral half");
			return;
		}
		if (is_extra_peripheral(addr)) {
			LOG_DBG("ignoring connection: a peripheral past the halves");
			return;
		}
		slot = slot_for(addr);
	}

	if (slot >= 0) {
		LOG_DBG("half %d connected", slot);
		g_up[slot] = true;
		nexus_status_half_link(slot, true);
	}
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	ARG_UNUSED(reason);

	const bt_addr_le_t *addr = bt_conn_get_dst(conn);
	int slot = known_slot(addr);

	if (slot < 0) {
		if (!is_peripheral_half(conn) || is_extra_peripheral(addr)) {
			return;
		}
		slot = slot_for(addr);
	}

	if (slot >= 0) {
		LOG_DBG("half %d disconnected (reason %u)", slot, reason);
		g_up[slot] = false;
		nexus_status_half_link(slot, false);
	}
}

#if NEXUS_THIRD_PERIPHERAL
/*
 * A stale bond for the third peripheral, forgotten so it can pair again.
 *
 * The NEXUS Touchpad loses its keys whenever it is reset or moved between its
 * standalone and dongle firmware. This dongle then still holds the old bond:
 * every connection asks for encryption with a key the touchpad no longer has,
 * fails with "PIN or key missing", drops, and comes straight back - the
 * touchpad cycles between connected and "Ready to pair", its movement never
 * arrives (that characteristic needs encryption), and with no bond it
 * advertises openly to every computer around. ZMK has no way out but a
 * settings_reset here, which unpairs the halves and phones too.
 *
 * So for the third peripheral only, the dongle drops its own half of the bond
 * and ZMK pairs it afresh on the next connect (its address slot is kept, so
 * it stays number 2). The halves keep ZMK's stricter rule. The cost is that a
 * device spoofing the touchpad's address could pair in its place; it is a
 * pointer on a desk dongle, and the same is true of any freshly reset one.
 *
 * bt_unpair() disconnects, so it runs from a work item, not from inside the
 * Bluetooth callback that reported the failure.
 */
static bt_addr_le_t g_stale;

static void forget_stale_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	int err = bt_unpair(BT_ID_DEFAULT, &g_stale);

	LOG_INF("third peripheral lost its keys: stale bond dropped (%d), pairing again", err);
}

static K_WORK_DEFINE(g_forget_stale, forget_stale_fn);

static void on_security_changed(struct bt_conn *conn, bt_security_t level,
				enum bt_security_err err)
{
	ARG_UNUSED(level);

	const bt_addr_le_t *addr = bt_conn_get_dst(conn);

	if (err == BT_SECURITY_ERR_PIN_OR_KEY_MISSING && is_peripheral_half(conn) &&
	    is_extra_peripheral(addr)) {
		bt_addr_le_copy(&g_stale, addr);
		k_work_submit(&g_forget_stale);
	}
}
#endif

/*
 * Split links keep the timing this dongle's config chose.
 *
 * ZMK connects each peripheral with CONFIG_ZMK_SPLIT_BLE_PREF_INT/_TIMEOUT,
 * but a few seconds later every peripheral asks for its own preference (ZMK's
 * default 7.5-15 ms, 4 s), and Zephyr grants it - so those settings only held
 * for the first moments of a link. With a third peripheral, three links at
 * 7.5 ms plus the computer and the scanning crowded the radio: the touchpad's
 * link kept timing out, and the computer's Bluetooth link dropped every few
 * minutes. Requests are now held to at least the configured interval and
 * timeout. With ZMK's defaults (7.5 ms, 4 s) that changes nothing.
 *
 * Except the interval of a third peripheral: the NEXUS Touchpad asks for
 * 7.5 ms, as a pointer's delay is felt, and gets it. One fast link beside
 * two slow halves is far lighter on the radio than three fast ones. Its
 * timeout is still held.
 */
static bool on_le_param_req(struct bt_conn *conn, struct bt_le_conn_param *param)
{
#if defined(CONFIG_ZMK_SPLIT_BLE_PREF_INT) && defined(CONFIG_ZMK_SPLIT_BLE_PREF_TIMEOUT)
	if (is_peripheral_half(conn)) {
		if (!is_extra_peripheral(bt_conn_get_dst(conn))) {
			param->interval_min = MAX(param->interval_min,
						  CONFIG_ZMK_SPLIT_BLE_PREF_INT);
			param->interval_max = MAX(param->interval_max, param->interval_min);
		}
		param->timeout = MAX(param->timeout, CONFIG_ZMK_SPLIT_BLE_PREF_TIMEOUT);
	}
#else
	ARG_UNUSED(conn);
	ARG_UNUSED(param);
#endif
	return true;
}

BT_CONN_CB_DEFINE(nexus_split_conn) = {
	.connected = on_connected,
	.disconnected = on_disconnected,
	.le_param_req = on_le_param_req,
#if NEXUS_THIRD_PERIPHERAL
	.security_changed = on_security_changed,
#endif
};
