/*
 * What the NEXUS Touchpad is told about the host: the track playing with its
 * cover, the volume, the time and date, the host's name and load, the
 * weather, and which of its shortcut pages fits the app in front. RTOS-free,
 * so tests/host/test_host_touchpad.c can run it.
 *
 * It travels as presses of a behavior on the touchpad ("tp_host", in its own
 * module: src/host_info.h there reads what this writes): ZMK already carries
 * those from a dongle to a peripheral, eight bytes of parameter and a
 * position each, so the split link gains nothing new.
 *
 *     position 0x00 + n: the title's characters 8n to 8n + 7
 *     position 0x10 + n: the artist's
 *     position 0x30 + n: the album's
 *     position 0x40 + n: those of the weather's place, 16 at most
 *     position 0x50 + n: those of the host's name, 16 at most
 *     position 0x21:     param1: seconds into the track, and its length (0:
 *                        not known), 16 bits each. param2: the time of day
 *                        in seconds, 17 bits (all ones: not known), and in
 *                        the top byte the volume, 0-100 (255: not known).
 *     position 0x22:     param1: the cover's number (0: none), and the
 *                        controls' colour. param2: the colour behind them,
 *                        and bit 16 when the small cover is here to be asked
 *                        for, bit 17 when the large one is. Colours are
 *                        RGB565.
 *     position 0x23:     param1: the processor's load and the memory used,
 *                        0-100 (255: not known), 8 bits each, and the memory
 *                        free in tenths of a GB (0: not known). param2: the
 *                        date in days since 1970 (0: not known), 24 bits, and
 *                        where the dongle's keys go: 1 USB, 2 + n Bluetooth
 *                        profile n, 0 nowhere.
 *     position 0x24:     param1: the temperature, the day's high and its low
 *                        in degrees C, a signed byte each (-128: no weather),
 *                        and the sky, as the companion's Y line has it
 *                        (docs/host-link.md).
 *     position 0x25:     param1: minutes since the host started (0: not
 *                        known). param2: its network's traffic in tenths of
 *                        a KB/s, 24 bits (all ones: not known), and how full
 *                        its disk is, 0-100 (255: not known).
 *     position 0x26:     how loud the music is right now, 0-255: param1's
 *                        bytes are low, middle and high. By itself, some
 *                        twenty times a second, and only while the touchpad
 *                        draws it: it says so with an input event of code
 *                        HOST_PAD_WAVE, value 1, and 0 when it stops.
 *     position 0x20:     that was all of it. param1's first byte: bit 0 a
 *                        companion is linked, bit 1 playing. Its second:
 *                        the page, from 1, or 0 for none. Its third: the
 *                        player's modes, as the companion's R line has them.
 *                        param2: the memory there is, in tenths of a GB (0:
 *                        not known).
 *
 * The cover is there twice, 64 x 64 pixels in 2 KB and then 128 x 128 in 8,
 * so there is something to show while the good one is on its way. It goes
 * only when the touchpad asks, from the block it asks for: an input event of
 * type INPUT_EV_MSC, code HOST_PAD_ASK, its value the cover's number << 16 |
 * the first block missing. A block is a release, 4 x 4 pixels of BC1, its
 * number's low byte the position; the behavior says the rest, tp_host for the
 * first 256 and tp_c1 to tp_c4 for the next. One lost is asked for again.
 */
#ifndef NEXUS_HOST_TOUCHPAD_H_
#define NEXUS_HOST_TOUCHPAD_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NEXUS_HOST_TEXT, and a whole number of messages. */
#define HOST_PAD_TEXT 40

#define HOST_PAD_PLACE 16

#define HOST_PAD_ASK 0x4e58
#define HOST_PAD_WAVE 0x4e59

/* The first message after the texts: from here on, what changes by itself. */
#define HOST_PAD_NUMBERS 0x21
#define HOST_PAD_DONE 0xff

#define HOST_PAD_NO_TEMP (-128)

#define HOST_COVER_SMALL 256   /* blocks: 64 x 64 pixels */
#define HOST_COVER_BLOCKS 1280 /* and 128 x 128 after them */
#define HOST_COVER_PART 48     /* bytes a line carries */
#define HOST_COVER_SMALL_PARTS 43
#define HOST_COVER_PARTS 214

struct host_cover {
	uint8_t bc1[HOST_COVER_PARTS * HOST_COVER_PART];
	uint32_t got[HOST_COVER_PARTS / 32 + 1]; /* a bit for each line */
};

struct host_pad {
	/* As the companion sent them, lower case and all: the touchpad's font
	 * has it. NULs to the end. */
	char title[HOST_PAD_TEXT];
	char artist[HOST_PAD_TEXT];
	char album[HOST_PAD_TEXT];
	char place[HOST_PAD_PLACE];
	char name[HOST_PAD_PLACE];
	bool link;
	bool paused;
	uint8_t page;
	uint8_t volume;
	uint16_t pos, len;
	uint32_t clock;
	uint16_t cover, accent, hue;
	bool ready, fine; /* the small cover is here; the large one too */
	uint8_t cpu, mem;
	uint16_t mem_free, mem_all;
	uint8_t modes;
	uint32_t day;
	uint8_t out;
	int8_t temp, high, low;
	uint8_t sky;
	uint32_t up, net;
	uint8_t disk;
};

#define HOST_PAD_NO_NET 0xFFFFFFU

/* Nothing known yet. */
#define HOST_PAD_NOTHING                                                       \
	((struct host_pad){ .volume = 255,                                     \
			    .clock = UINT32_MAX,                               \
			    .cpu = 255,                                        \
			    .mem = 255,                                        \
			    .net = HOST_PAD_NO_NET,                            \
			    .disk = 255,                                       \
			    .temp = HOST_PAD_NO_TEMP })

struct host_pad_msg {
	uint32_t position, param1, param2;
};

/* A host string, cut to size, without what is not printable ASCII. */
static inline void host_pad_cut(char *dst, size_t size, const char *src)
{
	size_t n = 0;

	memset(dst, 0, size);
	for (; *src && n < size - 1U; src++) {
		if (*src >= ' ' && *src <= '~') {
			dst[n++] = *src;
		}
	}
}

static inline void host_pad_text(char dst[HOST_PAD_TEXT], const char *src)
{
	host_pad_cut(dst, HOST_PAD_TEXT, src);
}

/*
 * The message at @p *at, its position, which is moved to the next one: the
 * texts from 0, then the numbers from HOST_PAD_NUMBERS. A text stops at the
 * message its NUL is in. False once the last is out.
 */
static inline bool host_pad_next(const struct host_pad *h, uint8_t *at,
				 struct host_pad_msg *m)
{
	const char *s;
	uint8_t after;

	*m = (struct host_pad_msg){ .position = *at };
	switch (*at) {
	case 0x21:
		m->param1 = h->pos | (uint32_t)h->len << 16;
		m->param2 = (h->clock & 0x1FFFF) | (uint32_t)h->volume << 24;
		*at = 0x22;
		return true;
	case 0x22:
		m->param1 = h->cover | (uint32_t)h->accent << 16;
		m->param2 = h->hue | (h->ready ? 1UL << 16 : 0U) |
			    (h->fine ? 1UL << 17 : 0U);
		*at = 0x23;
		return true;
	case 0x23:
		m->param1 = h->cpu | (uint32_t)h->mem << 8 |
			    (uint32_t)h->mem_free << 16;
		m->param2 = (h->day & 0xFFFFFF) | (uint32_t)h->out << 24;
		*at = 0x24;
		return true;
	case 0x24:
		m->param1 = (uint8_t)h->temp | (uint32_t)(uint8_t)h->high << 8 |
			    (uint32_t)(uint8_t)h->low << 16 |
			    (uint32_t)h->sky << 24;
		*at = 0x25;
		return true;
	case 0x25:
		m->param1 = h->up;
		m->param2 = (h->net & HOST_PAD_NO_NET) | (uint32_t)h->disk << 24;
		*at = 0x20;
		return true;
	case 0x20:
		m->param1 = (h->link ? 1U : 0U) | (h->paused ? 0U : 2U) |
			    (uint32_t)h->page << 8 | (uint32_t)h->modes << 16;
		m->param2 = h->mem_all;
		*at = HOST_PAD_DONE;
		return true;
	case HOST_PAD_DONE:
		return false;
	default:
		break;
	}

	switch (*at & 0xF0) {
	case 0x00:
		s = h->title;
		after = 0x10;
		break;
	case 0x10:
		s = h->artist;
		after = 0x30;
		break;
	case 0x30:
		s = h->album;
		after = 0x40;
		break;
	case 0x40:
		s = h->place;
		after = 0x50;
		break;
	default:
		s = h->name;
		after = HOST_PAD_NUMBERS;
		break;
	}
	s += (*at & 0x0F) * 8;
	for (int i = 0; i < 4; i++) {
		m->param1 |= (uint32_t)(uint8_t)s[i] << (8 * i);
		m->param2 |= (uint32_t)(uint8_t)s[4 + i] << (8 * i);
	}
	*at = s[7] == '\0' ? after : *at + 1;
	return true;
}

/* Decimal, up to @p max, moving @p s past it and one space. */
static inline bool host_pad_number(const char **s, uint32_t max, uint32_t *to)
{
	uint32_t v = 0;
	const char *p = *s;

	for (; *p >= '0' && *p <= '9' && v <= max; p++) {
		v = v * 10U + (uint32_t)(*p - '0');
	}
	if (p == *s || v > max || (*p != ' ' && *p != '\0')) {
		return false;
	}
	*s = *p ? p + 1 : p;
	*to = v;
	return true;
}

/* A number alone, or @p none. */
static inline uint32_t host_pad_alone(const char *val, uint32_t max,
				      uint32_t none)
{
	uint32_t v;

	return host_pad_number(&val, max, &v) && !*val ? v : none;
}

/* "Y <now> <high> <low> <sky> <place>", degrees C; "Y" alone: no weather.
 * True if that is news; false, and nothing taken, if it is not weather. */
static inline bool host_pad_weather(struct host_pad *h, const char *val)
{
	int8_t t[3] = { HOST_PAD_NO_TEMP, 0, 0 };
	uint32_t v = 0;
	char place[HOST_PAD_PLACE];

	for (int i = 0; *val && i < 3; i++) {
		bool below = *val == '-';

		val += below;
		if (!host_pad_number(&val, 99, &v)) {
			return false;
		}
		t[i] = (int8_t)(below ? -(int)v : (int)v);
		v = 16; /* past any sky: the line must go on */
	}
	if (v && (!host_pad_number(&val, 15, &v) || v == 0)) {
		return false;
	}
	host_pad_cut(place, sizeof(place), val);
	if (h->temp == t[0] && h->high == t[1] && h->low == t[2] &&
	    h->sky == v && !memcmp(h->place, place, sizeof(place))) {
		return false;
	}
	h->temp = t[0];
	h->high = t[1];
	h->low = t[2];
	h->sky = (uint8_t)v;
	memcpy(h->place, place, sizeof(place));
	return true;
}

/* "U <minutes up> <disk, percent> <network, tenths of a KB/s>". Anything
 * else: none of the three is known. */
static inline void host_pad_health(struct host_pad *h, const char *val)
{
	uint32_t up, disk, net;

	if (!host_pad_number(&val, 99999999, &up) ||
	    !host_pad_number(&val, 255, &disk) ||
	    !host_pad_number(&val, HOST_PAD_NO_NET, &net) || *val) {
		up = 0;
		disk = 255;
		net = HOST_PAD_NO_NET;
	}
	h->up = up;
	h->disk = disk > 100U ? 255U : (uint8_t)disk;
	h->net = net;
}

/* "R <memory there is, tenths of a GB> <the player's modes>". True if that is
 * news; false, and nothing taken, if it is anything else. */
static inline bool host_pad_modes(struct host_pad *h, const char *val)
{
	uint32_t all, modes;

	if (!host_pad_number(&val, UINT16_MAX, &all) ||
	    !host_pad_number(&val, 31, &modes) || *val ||
	    (h->mem_all == all && h->modes == modes)) {
		return false;
	}
	h->mem_all = (uint16_t)all;
	h->modes = (uint8_t)modes;
	return true;
}

/* @p n capital hex digits, or -1. */
static inline int32_t host_pad_hex(const char *s, int n)
{
	int32_t v = 0;

	for (; n > 0; n--, s++) {
		if (*s >= '0' && *s <= '9') {
			v = v << 4 | (*s - '0');
		} else if (*s >= 'A' && *s <= 'F') {
			v = v << 4 | (*s - 'A' + 10);
		} else {
			return -1;
		}
	}
	return v;
}

/* "Z <low, middle, high, 2 hex digits each>" as message 0x26 has them, or -1. */
static inline int32_t host_pad_wave(const char *val)
{
	int32_t v = strlen(val) == 6 ? host_pad_hex(val, 6) : -1;

	return v < 0 ? v : v >> 16 | (v & 0xFF00) | (v & 0xFF) << 16;
}

/* "O <seconds in> <length> <volume>". False, and nothing taken, if it is
 * anything else. */
static inline bool host_pad_play(struct host_pad *h, const char *val)
{
	uint32_t pos, len, vol;

	if (!host_pad_number(&val, UINT16_MAX, &pos) ||
	    !host_pad_number(&val, UINT16_MAX, &len) ||
	    !host_pad_number(&val, 255, &vol) || *val) {
		return false;
	}
	h->pos = pos;
	h->len = len;
	h->volume = vol > 100U ? 255U : vol;
	return true;
}

/* "I <cover's number> <accent> <hue>", hex. True if that is news; a new
 * number starts the cover over. */
static inline bool host_pad_cover(struct host_pad *h, struct host_cover *c,
				  const char *val)
{
	if (strlen(val) != 14 || val[4] != ' ' || val[9] != ' ') {
		return false;
	}

	int32_t id = host_pad_hex(val, 4), accent = host_pad_hex(val + 5, 4),
		hue = host_pad_hex(val + 10, 4);

	if (id < 0 || accent < 0 || hue < 0 ||
	    (h->cover == id && h->accent == accent && h->hue == hue)) {
		return false;
	}
	if (h->cover != id) {
		memset(c->got, 0, sizeof(c->got));
		h->ready = false;
		h->fine = false;
	}
	h->cover = id;
	h->accent = accent;
	h->hue = hue;
	return true;
}

static inline int host_pad_base64(char c)
{
	return c >= 'A' && c <= 'Z'   ? c - 'A'
	       : c >= 'a' && c <= 'z' ? c - 'a' + 26
	       : c >= '0' && c <= '9' ? c - '0' + 52
	       : c == '+'             ? 62
	       : c == '/'             ? 63
				      : -1;
}

/* How many of the lines are in, up to the first one missing. */
static inline int host_cover_parts(const struct host_cover *c)
{
	int n = 0;

	while (n < HOST_COVER_PARTS && c->got[n / 32] >> (n % 32) & 1U) {
		n++;
	}
	return n;
}

/*
 * "J <part, 2 hex><48 bytes, base64><the sum of those characters, 2 hex>".
 * The sum, because the serial ring drops what does not fit, and two torn
 * lines can add up to one of the right length. True when this was the last
 * part missing of the small cover, or of the large one.
 */
static inline bool host_pad_part(struct host_pad *h, struct host_cover *c,
				 const char *val)
{
	enum { TEXT = HOST_COVER_PART / 3 * 4 };
	uint8_t sum = 0;

	if (!h->cover || h->fine || strlen(val) != TEXT + 4) {
		return false;
	}
	for (int i = 0; i < TEXT + 2; i++) {
		sum += (uint8_t)val[i];
	}

	int32_t n = host_pad_hex(val, 2);

	if (n < 0 || n >= HOST_COVER_PARTS ||
	    host_pad_hex(val + TEXT + 2, 2) != sum) {
		return false;
	}

	uint8_t *to = c->bc1 + n * HOST_COVER_PART;

	for (const char *s = val + 2; s < val + 2 + TEXT; s += 4) {
		uint32_t v = 0;

		for (int i = 0; i < 4; i++) {
			int d = host_pad_base64(s[i]);

			if (d < 0) {
				return false;
			}
			v = v << 6 | (uint32_t)d;
		}
		*to++ = v >> 16;
		*to++ = v >> 8;
		*to++ = v;
	}
	c->got[n / 32] |= 1UL << (n % 32);

	bool had = h->ready;
	int in = host_cover_parts(c);

	h->ready = in >= HOST_COVER_SMALL_PARTS;
	h->fine = in == HOST_COVER_PARTS;
	return h->fine || h->ready != had;
}

/* How many of the cover's blocks can be sent: all of the small one, and of
 * the large one what is here, so it is on its way before the last line is. */
static inline uint16_t host_cover_here(const struct host_pad *h,
				       const struct host_cover *c)
{
	int in = h->ready ? host_cover_parts(c) * HOST_COVER_PART / 8 : 0;

	return (uint16_t)(in < HOST_COVER_BLOCKS ? in : HOST_COVER_BLOCKS);
}

/* Block @p n of the cover, as the release that carries it. */
static inline struct host_pad_msg host_cover_block(const struct host_cover *c,
						   uint16_t n)
{
	struct host_pad_msg m = { .position = n & 0xFFU };

	for (int i = 0; i < 4; i++) {
		m.param1 |= (uint32_t)c->bc1[n * 8 + i] << (8 * i);
		m.param2 |= (uint32_t)c->bc1[n * 8 + 4 + i] << (8 * i);
	}
	return m;
}

#endif /* NEXUS_HOST_TOUCHPAD_H_ */
