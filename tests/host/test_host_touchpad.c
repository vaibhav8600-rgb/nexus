/*
 * What the touchpad is told (src/host/host_touchpad.h), put together again
 * the way the touchpad does.
 *
 *   cc -std=c11 -Isrc/host tests/host/test_host_touchpad.c -o t && ./t
 */
#include <stdio.h>
#include <stdlib.h>

#include "host_touchpad.h"

#define CHECK(c)                                                               \
	do {                                                                   \
		if (!(c)) {                                                    \
			printf("FAIL line %d: %s\n", __LINE__, #c);            \
			exit(1);                                               \
		}                                                              \
	} while (0)

/* Send h, starting over a title and artist full of an older one's letters.
 * Returns how many messages it took. */
static int round_trip(const struct host_pad *h)
{
	char got[2][HOST_PAD_TEXT];
	struct host_pad_msg m;
	uint8_t at = 0;
	int n = 0;
	uint32_t last = 0;

	memset(got, '#', sizeof(got));
	while (host_pad_next(h, &at, &m)) {
		CHECK(++n <= 11);
		last = m.position;
		if (m.position == 0x20) {
			CHECK((m.param1 & 1) == h->link);
			CHECK(!(m.param1 & 2) == h->paused);
			CHECK(m.param1 >> 8 == h->page && m.param2 == 0);
			continue;
		}
		char *to = got[m.position >> 4] + (m.position & 15) * 8;

		CHECK((m.position & 15) < HOST_PAD_TEXT / 8);
		for (int i = 0; i < 4; i++) {
			to[i] = (char)(m.param1 >> (8 * i));
			to[4 + i] = (char)(m.param2 >> (8 * i));
		}
	}
	CHECK(last == 0x20);
	CHECK(!strcmp(got[0], h->title) && !strcmp(got[1], h->artist));
	return n;
}

int main(void)
{
	struct host_pad h = { .link = true, .page = 4 };
	char longest[80];

	host_pad_text(h.title, "So What");
	host_pad_text(h.artist, "Miles Davis");
	CHECK(round_trip(&h) == 4);

	/* Every length, on and either side of a message's eight. */
	memset(longest, 0, sizeof(longest));
	for (size_t n = 0; n < sizeof(longest) - 1; n++) {
		host_pad_text(h.title, longest);
		host_pad_text(h.artist, longest);
		CHECK(strlen(h.title) == (n < 39 ? n : 39));
		h.paused = n & 1;
		round_trip(&h);
		longest[n] = (char)('a' + n % 26);
	}
	CHECK(round_trip(&h) == 11);

	/* Nothing the font cannot draw; the case kept. */
	host_pad_text(h.title, "Sigur R\xC3\xB3s \x01~");
	CHECK(!strcmp(h.title, "Sigur Rs ~"));

	/* Nothing at all still says so. */
	h = (struct host_pad){ .link = false };
	CHECK(round_trip(&h) == 3);

	puts("host touchpad: all passed");
	return 0;
}
