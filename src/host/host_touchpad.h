/*
 * What the NEXUS Touchpad is told about the host: the track playing, and
 * which of its shortcut pages fits the app in front. RTOS-free, so
 * tests/host/test_host_touchpad.c can run it.
 *
 * It travels as presses of a behavior on the touchpad ("tp_host", in its own
 * module: src/host_info.h there reads what this writes): ZMK already carries
 * those from a dongle to a peripheral, eight bytes of parameter and a
 * position each, so the split link gains nothing new.
 *
 *     position 0x00 + n: the title's characters 8n to 8n + 7
 *     position 0x10 + n: the artist's
 *     position 0x20:     that was all of it. param1's first byte: bit 0 a
 *                        companion is linked, bit 1 playing. Its second:
 *                        the page, from 1, or 0 for none.
 */
#ifndef NEXUS_HOST_TOUCHPAD_H_
#define NEXUS_HOST_TOUCHPAD_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NEXUS_HOST_TEXT, and a whole number of messages. */
#define HOST_PAD_TEXT 40

struct host_pad {
	/* As the companion sent them, lower case and all: the touchpad's font
	 * has it. NULs to the end. */
	char title[HOST_PAD_TEXT];
	char artist[HOST_PAD_TEXT];
	bool link;
	bool paused;
	uint8_t page;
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
	if (*at > 0x20) {
		return false;
	}

	*m = (struct host_pad_msg){ .position = *at };
	if (*at == 0x20) {
		m->param1 = (h->link ? 1U : 0U) | (h->paused ? 0U : 2U) |
			    (uint32_t)h->page << 8;
		*at = 0x21;
		return true;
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

#endif /* NEXUS_HOST_TOUCHPAD_H_ */
