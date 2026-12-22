/*
 * What the NEXUS Touchpad is told about the host: the track playing with its
 * cover, the volume, the time, and which of its shortcut pages fits the app
 * in front. RTOS-free, so tests/host/test_host_touchpad.c can run it.
 *
 * It travels as presses of a behavior on the touchpad ("tp_host", in its own
 * module: src/host_info.h there reads what this writes): ZMK already carries
 * those from a dongle to a peripheral, eight bytes of parameter and a
 * position each, so the split link gains nothing new.
 *
 *     position 0x00 + n: the title's characters 8n to 8n + 7
 *     position 0x10 + n: the artist's
 *     position 0x21:     param1: seconds into the track, and its length (0:
 *                        not known), 16 bits each. param2: the time of day
 *                        in seconds, 17 bits (all ones: not known), and in
 *                        the top byte the volume, 0-100 (255: not known).
 *     position 0x22:     param1: the cover's number (0: none), and the
 *                        controls' colour. param2: the colour behind them,
 *                        and bit 16 when the cover is here to be asked for.
 *                        Colours are RGB565.
 *     position 0x20:     that was all of it. param1's first byte: bit 0 a
 *                        companion is linked, bit 1 playing. Its second:
 *                        the page, from 1, or 0 for none.
 *
 * The cover is 2 KB, so it goes only when the touchpad asks, from the block
 * it asks for: an input event of type INPUT_EV_MSC, code HOST_PAD_ASK, its
 * value the cover's number and, in the low byte, the first block missing. A
 * block is a release of the behavior, its number the position: 4 x 4 pixels
 * of BC1. One lost on the way is asked for again.
 */
#ifndef NEXUS_HOST_TOUCHPAD_H_
#define NEXUS_HOST_TOUCHPAD_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NEXUS_HOST_TEXT, and a whole number of messages. */
#define HOST_PAD_TEXT 40

#define HOST_PAD_ASK 0x4e58

#define HOST_COVER_BLOCKS 256
#define HOST_COVER_PART 48 /* bytes a line carries */
#define HOST_COVER_PARTS 43

struct host_cover {
	uint8_t bc1[HOST_COVER_PARTS * HOST_COVER_PART];
	uint64_t got; /* a bit for each line */
};

struct host_pad {
	/* As the companion sent them, lower case and all: the touchpad's font
	 * has it. NULs to the end. */
	char title[HOST_PAD_TEXT];
	char artist[HOST_PAD_TEXT];
	bool link;
	bool paused;
	uint8_t page;
	uint8_t volume;
	uint16_t pos, len;
	uint32_t clock;
	uint16_t cover, accent, hue;
	bool ready;
};

struct host_pad_msg {
	uint32_t position, param1, param2;
};

/* A host string, cut to size, without what is not printable ASCII. */
static inline void host_pad_text(char dst[HOST_PAD_TEXT], const char *src)
{
	size_t n = 0;

	memset(dst, 0, HOST_PAD_TEXT);
	for (; *src && n < HOST_PAD_TEXT - 1U; src++) {
		if (*src >= ' ' && *src <= '~') {
			dst[n++] = *src;
		}
	}
}

/*
 * The message at @p *at, which starts at 0 and is moved to the next one. A
 * text stops at the message its NUL is in. False once the last is out.
 */
static inline bool host_pad_next(const struct host_pad *h, uint8_t *at,
				 struct host_pad_msg *m)
{
	*m = (struct host_pad_msg){ .position = *at };
	switch (*at) {
	case 0x20: /* after the artist; 0x20 itself goes last */
		m->position = 0x21;
		m->param1 = h->pos | (uint32_t)h->len << 16;
		m->param2 = (h->clock & 0x1FFFF) | (uint32_t)h->volume << 24;
		*at = 0x22;
		return true;
	case 0x22:
		m->param1 = h->cover | (uint32_t)h->accent << 16;
		m->param2 = h->hue | (h->ready ? 1UL << 16 : 0U);
		*at = 0x23;
		return true;
	case 0x23:
		m->position = 0x20;
		m->param1 = (h->link ? 1U : 0U) | (h->paused ? 0U : 2U) |
			    (uint32_t)h->page << 8;
		*at = 0x24;
		return true;
	case 0x24:
		return false;
	default:
		break;
	}

	const char *s = (*at & 0x10 ? h->artist : h->title) +
			(*at & 0x0F) * 8;

	for (int i = 0; i < 4; i++) {
		m->param1 |= (uint32_t)(uint8_t)s[i] << (8 * i);
		m->param2 |= (uint32_t)(uint8_t)s[4 + i] << (8 * i);
	}
	if (s[7] == '\0') {
		*at = (*at & 0x10) + 0x10;
	} else {
		(*at)++;
	}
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
		c->got = 0;
		h->ready = false;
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

/*
 * "J <part, 2 hex><48 bytes, base64><the sum of those characters, 2 hex>".
 * The sum, because the serial ring drops what does not fit, and two torn
 * lines can add up to one of the right length. True when this was the last
 * part missing.
 */
static inline bool host_pad_part(struct host_pad *h, struct host_cover *c,
				 const char *val)
{
	enum { TEXT = HOST_COVER_PART / 3 * 4 };
	uint8_t sum = 0;

	if (!h->cover || h->ready || strlen(val) != TEXT + 4) {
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
	c->got |= 1ULL << n;
	h->ready = c->got == (1ULL << HOST_COVER_PARTS) - 1U;
	return h->ready;
}

/* Block @p n of the cover, as the release that carries it. */
static inline struct host_pad_msg host_cover_block(const struct host_cover *c,
						   uint8_t n)
{
	struct host_pad_msg m = { .position = n };

	for (int i = 0; i < 4; i++) {
		m.param1 |= (uint32_t)c->bc1[n * 8 + i] << (8 * i);
		m.param2 |= (uint32_t)c->bc1[n * 8 + 4 + i] << (8 * i);
	}
	return m;
}

#endif /* NEXUS_HOST_TOUCHPAD_H_ */
