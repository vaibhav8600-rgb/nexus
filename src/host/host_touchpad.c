/*
 * The host's track and app, passed on to the NEXUS Touchpad: see
 * host_touchpad.h. Everything here runs on the NEXUS work queue, as the
 * parser that calls it does, so nothing needs a lock.
 */

#include <nexus/status.h>
#include <zephyr/kernel.h>

#include <zmk/behavior.h>
#include <zmk/split/central.h>

#include "../nexus_priv.h"
#include "host_priv.h"
#include "host_touchpad.h"

/* The halves pair first, as ZMK's peripherals 0 and 1 (split_conn.c). A
 * peripheral without the behavior ignores it. */
#define TOUCHPAD 2

/* One message at a time: ZMK queues five, for every use it has for them,
 * and drops the oldest when a sixth comes. */
#define GAP_MS 25

static struct host_pad g_pad;
static uint8_t g_at;

static void send_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(g_send, send_work_fn);

static void send_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	struct host_pad_msg m;

	if (!host_pad_next(&g_pad, &g_at, &m)) {
		return;
	}

	struct zmk_behavior_binding binding = {
		.behavior_dev = "tp_host",
		.param1 = m.param1,
		.param2 = m.param2,
	};
	struct zmk_behavior_binding_event event = {
		.position = m.position,
		.timestamp = k_uptime_get(),
	};

	(void)zmk_split_central_invoke_behavior(TOUCHPAD, &binding, event, true);
	k_work_reschedule_for_queue(nexus_workq(), &g_send, K_MSEC(GAP_MS));
}

/* All of it, from the start, whatever was on its way. */
static void send_all(void)
{
	g_at = 0;
	k_work_reschedule_for_queue(nexus_workq(), &g_send, K_MSEC(GAP_MS));
}

void host_touchpad_line(char key, const char *val)
{
	switch (key) {
	case 'N':
		host_pad_text(g_pad.title, val);
		break;
	case 'A':
		host_pad_text(g_pad.artist, val);
		break;
	case 'P':
		/* The last of the track's three lines. Sent on even when
		 * nothing changed: the companion repeats them every ten
		 * seconds, and that is how a touchpad that was asleep or out
		 * of range catches up. */
		g_pad.paused = val[0] == '0';
		g_pad.link = true;
		send_all();
		break;
	case 'W':
		if (val[0] >= '0' && val[0] <= '9' && val[1] == '\0' &&
		    g_pad.page != val[0] - '0') {
			g_pad.page = val[0] - '0';
			g_pad.link = true;
			send_all();
		}
		break;
	default:
		break;
	}
}

void host_touchpad_forget(void)
{
	if (g_pad.link) {
		g_pad = (struct host_pad){ .link = false };
		send_all();
	}
}
