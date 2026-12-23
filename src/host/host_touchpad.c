/*
 * The host's track, its cover and the app, passed on to the NEXUS Touchpad:
 * see host_touchpad.h. Everything here runs on the NEXUS work queue, as the
 * parser that calls it does, so nothing needs a lock - but for on_input().
 */

#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/atomic.h>
#include <string.h>

#include <nexus/host.h>
#include <nexus/status.h>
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

/* The load moves every second; it goes no more often than this. */
#define LOAD_GAP_MS 3000

/* The cover's blocks, two at a time: about 1.5 s for the small one and 6 s
 * more for the large, much of it while the companion is still sending. The
 * touchpad's link is polled every 7.5 ms whether or not there is something
 * to say. */
#define COVER_GAP_MS 12
#define COVER_BURST 2
/* None while the pointer moves, and this long after. */
#define COVER_HOLD_MS 300

static struct host_pad g_pad = HOST_PAD_NOTHING;
static struct host_cover g_cover;
static int64_t g_pos_at;      /* when g_pad.pos was right */
static uint8_t g_at = HOST_PAD_DONE;
static int64_t g_load_at;     /* when the load last went */
static uint16_t g_block = HOST_COVER_BLOCKS; /* the next one to go */

static atomic_t g_asked;      /* what the touchpad asked for; 0: nothing */
static atomic_t g_moved;      /* when the pointer last moved, k_uptime_get_32() */

static atomic_t g_wave_on;    /* the touchpad draws the music's levels */
static uint32_t g_wave;       /* the newest */
static bool g_wave_due;       /* and they have not gone yet */

static void send_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(g_send, send_work_fn);

/* Where the track is by now: O says only now and then. */
static uint16_t pos_now(void)
{
	return g_pad.paused ? g_pad.pos
			    : MIN(g_pad.pos + (k_uptime_get() - g_pos_at) /
						      MSEC_PER_SEC,
				  g_pad.len);
}

static uint16_t here(void)
{
	return host_cover_here(&g_pad, &g_cover);
}

static void send(const struct host_pad_msg *m, const char *to, bool press,
		 uint32_t gap_ms)
{
	struct zmk_behavior_binding binding = {
		.behavior_dev = to,
		.param1 = m->param1,
		.param2 = m->param2,
	};
	struct zmk_behavior_binding_event event = {
		.position = m->position,
		.timestamp = k_uptime_get(),
	};

	(void)zmk_split_central_invoke_behavior(TOUCHPAD, &binding, event,
						press);
	k_work_reschedule_for_queue(nexus_workq(), &g_send, K_MSEC(gap_ms));
}

static bool moving(void)
{
	return k_uptime_get_32() - (uint32_t)atomic_get(&g_moved) <
	       COVER_HOLD_MS;
}

static void send_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	struct host_pad now = g_pad;
	struct host_pad_msg m;

	/* Between whatever else is on its way: late, they are worthless. */
	if (g_wave_due) {
		g_wave_due = false;
		if (!moving()) {
			m = (struct host_pad_msg){ 0x26, g_wave, 0 };
			send(&m, "tp_host", true, COVER_GAP_MS);
			return;
		}
	}

	now.pos = pos_now();
	now.clock = nexus_host_clock();
	now.day = nexus_host_day();
	if (now.day == UINT32_MAX) {
		now.day = 0;
	}

	const struct nexus_status *st = nexus_status_get();

	now.out = st->endpoint == NEXUS_ENDPOINT_USB   ? 1U
		  : st->endpoint == NEXUS_ENDPOINT_BLE ? 2U + st->bt_profile
						       : 0U;
	if (host_pad_next(&now, &g_at, &m)) {
		send(&m, "tp_host", true, GAP_MS);
		return;
	}
	if (g_block >= here()) {
		return;
	}
	if (moving()) {
		k_work_reschedule_for_queue(nexus_workq(), &g_send,
					    K_MSEC(COVER_HOLD_MS / 3));
		return;
	}

	static const char *const to[] = { "tp_host", "tp_c1", "tp_c2", "tp_c3",
					  "tp_c4" };

	for (int i = 0; i < COVER_BURST && g_block < here(); i++, g_block++) {
		m = host_cover_block(&g_cover, g_block);
		send(&m, to[g_block >> 8], false, COVER_GAP_MS);
	}
}

/* The touchpad has seen the cover's number and lacks some of it. */
static void asked_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	uint32_t ask = (uint32_t)atomic_set(&g_asked, 0);

	if (!g_pad.ready || ask >> 16 != g_pad.cover || !g_pad.cover) {
		return;
	}
	g_block = ask & 0xFFFF;
	/* Not sooner than what is already on its way. */
	k_work_schedule_for_queue(nexus_workq(), &g_send, K_MSEC(COVER_GAP_MS));
}

static K_WORK_DEFINE(g_asked_work, asked_work_fn);

#if IS_ENABLED(CONFIG_INPUT)
/* Every pointer's events, on the input thread: the least it can do. */
static void on_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);

	if (evt->type == INPUT_EV_REL) {
		atomic_set(&g_moved, (atomic_val_t)k_uptime_get_32());
	} else if (evt->type == INPUT_EV_MSC && evt->code == HOST_PAD_ASK) {
		atomic_set(&g_asked, (atomic_val_t)evt->value);
		k_work_submit_to_queue(nexus_workq(), &g_asked_work);
	} else if (evt->type == INPUT_EV_MSC && evt->code == HOST_PAD_WAVE) {
		atomic_set(&g_wave_on, evt->value);
	}
}

INPUT_CALLBACK_DEFINE(NULL, on_input, NULL);
#endif

/* All of it, from the start, whatever was on its way. */
static void send_all(void)
{
	g_at = 0;
	k_work_reschedule_for_queue(nexus_workq(), &g_send, K_MSEC(GAP_MS));
}

/* The numbers alone, if nothing is on its way: a cover is not put off for
 * them, and the next full round has them anyway. */
static void send_load(void)
{
	int64_t now = k_uptime_get();

	if (g_at == HOST_PAD_DONE && now - g_load_at >= LOAD_GAP_MS &&
	    g_block >= here()) {
		g_load_at = now;
		g_at = HOST_PAD_NUMBERS;
		k_work_reschedule_for_queue(nexus_workq(), &g_send, K_NO_WAIT);
	}
}

/* Into dst, of size bytes, if it is another text. */
static bool take(char *dst, size_t size, const char *src)
{
	char now[HOST_PAD_TEXT];

	host_pad_cut(now, size, src);
	if (!memcmp(dst, now, size)) {
		return false;
	}
	memcpy(dst, now, size);
	return true;
}

void host_touchpad_line(char key, const char *val)
{
	/* Any line says the companion is there: after a quiet spell the
	 * touchpad gets back what it had, without waiting for the track. */
	bool news = !g_pad.link;

	g_pad.link = true;
	switch (key) {
	case 'N':
		/* From the start again, so a title is never half one track's
		 * and half the next's. */
		news |= take(g_pad.title, HOST_PAD_TEXT, val);
		break;
	case 'A':
		news |= take(g_pad.artist, HOST_PAD_TEXT, val);
		break;
	case 'Q':
		news |= take(g_pad.album, HOST_PAD_TEXT, val);
		break;
	case 'H':
		news |= take(g_pad.name, HOST_PAD_PLACE, val);
		break;
	case 'U':
		host_pad_health(&g_pad, val);
		break;
	case 'C':
		g_pad.cpu = host_pad_alone(val, 100, 255);
		send_load();
		break;
	case 'M':
		g_pad.mem = host_pad_alone(val, 100, 255);
		break;
	case 'G':
		g_pad.mem_free = host_pad_alone(val, UINT16_MAX, 0);
		break;
	case 'R':
		news |= host_pad_modes(&g_pad, val);
		break;
	case 'Y':
		news |= host_pad_weather(&g_pad, val);
		break;
	case 'P':
		/* The last of the track's three lines. Sent on even when
		 * nothing changed: the companion repeats them every ten
		 * seconds, and that is how a touchpad that was asleep or out
		 * of range catches up. */
		if (g_pad.paused != (val[0] == '0')) {
			g_pad.pos = pos_now();
			g_pos_at = k_uptime_get();
			g_pad.paused = val[0] == '0';
		}
		news = true;
		break;
	case 'O':
		if (host_pad_play(&g_pad, val)) {
			g_pos_at = k_uptime_get();
			news = true;
		}
		break;
	case 'I':
		if (host_pad_cover(&g_pad, &g_cover, val)) {
			g_block = HOST_COVER_BLOCKS;
			news = true;
		}
		break;
	case 'J':
		news |= host_pad_part(&g_pad, &g_cover, val);
		if (g_block < here()) { /* it was waiting for more */
			k_work_schedule_for_queue(nexus_workq(), &g_send,
						  K_MSEC(COVER_GAP_MS));
		}
		break;
	case 'Z':
		if (atomic_get(&g_wave_on) && host_pad_wave(val) >= 0) {
			g_wave = (uint32_t)host_pad_wave(val);
			g_wave_due = true;
			/* Not sooner than the gap after the last message. */
			k_work_schedule_for_queue(nexus_workq(), &g_send,
						  K_NO_WAIT);
		}
		break;
	case 'W':
		if (val[0] >= '0' && val[0] <= '9' && val[1] == '\0' &&
		    g_pad.page != val[0] - '0') {
			g_pad.page = val[0] - '0';
			news = true;
		}
		break;
	default:
		break;
	}
	if (news) {
		send_all();
	}
}

void host_touchpad_quiet(void)
{
	if (g_pad.link) {
		g_pad.link = false;
		send_all();
	}
}

void host_touchpad_forget(void)
{
	host_touchpad_quiet();
	g_pad = HOST_PAD_NOTHING;
	memset(g_cover.got, 0, sizeof(g_cover.got));
	g_block = HOST_COVER_BLOCKS;
}
