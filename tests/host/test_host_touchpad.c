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
		CHECK(++n <= 13);
		last = m.position;
		if (m.position == 0x20) {
			CHECK((m.param1 & 1) == h->link);
			CHECK(!(m.param1 & 2) == h->paused);
			CHECK(m.param1 >> 8 == h->page && m.param2 == 0);
			continue;
		}
		if (m.position == 0x21) {
			CHECK((m.param1 & 0xFFFF) == h->pos);
			CHECK(m.param1 >> 16 == h->len);
			CHECK((m.param2 & 0x1FFFF) == (h->clock & 0x1FFFF));
			CHECK(m.param2 >> 24 == h->volume);
			continue;
		}
		if (m.position == 0x22) {
			CHECK((m.param1 & 0xFFFF) == h->cover);
			CHECK(m.param1 >> 16 == h->accent);
			CHECK((m.param2 & 0xFFFF) == h->hue);
			CHECK(m.param2 >> 16 == h->ready);
			continue;
		}
		CHECK(m.position < 0x20);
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

/* Part n of a cover, as the companion writes it after "J ". */
static void part(char line[80], const uint8_t *from, int n)
{
	static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
				  "abcdefghijklmnopqrstuvwxyz0123456789+/";
	uint8_t sum = 0;
	int len = sprintf(line, "%02X", n);

	for (int i = 0; i < HOST_COVER_PART; i += 3) {
		const uint8_t *b = from + n * HOST_COVER_PART + i;
		uint32_t v = (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2];

		for (int k = 18; k >= 0; k -= 6) {
			line[len++] = set[v >> k & 63];
		}
	}
	for (int i = 0; i < len; i++) {
		sum += (uint8_t)line[i];
	}
	sprintf(line + len, "%02X", sum);
}

static void test_play(void)
{
	static const char *const bad[] = {
		"", " ", "1", "1 2", "1 2 ", "1 2 3 4", "-1 2 3", "1  2 3",
		"65536 2 3", "1 99999999999 3", "1 2 256", "1 2 3x", "a 2 3",
	};
	struct host_pad h = { .pos = 7, .len = 8, .volume = 9 };

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!host_pad_play(&h, bad[i]));
		CHECK(h.pos == 7 && h.len == 8 && h.volume == 9);
	}
	CHECK(host_pad_play(&h, "84 232 55"));
	CHECK(h.pos == 84 && h.len == 232 && h.volume == 55);
	CHECK(host_pad_play(&h, "0 65535 255") && h.volume == 255);
}

static void test_cover(void)
{
	static uint8_t bc1[HOST_COVER_PARTS * HOST_COVER_PART];
	struct host_pad h = { .link = true };
	struct host_cover c = { .got = 0 };
	char line[80], torn[80];

	for (size_t i = 0; i < sizeof(bc1); i++) {
		bc1[i] = (uint8_t)(i * 167 + i / 256);
	}
	part(line, bc1, 0);
	CHECK(strlen(line) == 68);
	CHECK(!host_pad_part(&h, &c, line) && !c.got); /* no cover named */

	CHECK(!host_pad_cover(&h, &c, "") && !host_pad_cover(&h, &c, "12G4 0000 0000"));
	CHECK(!host_pad_cover(&h, &c, "1234 0000 000") && !h.cover);
	CHECK(host_pad_cover(&h, &c, "12AB A37F 69D6"));
	CHECK(h.cover == 0x12AB && h.accent == 0xA37F && h.hue == 0x69D6);
	CHECK(!host_pad_cover(&h, &c, "12AB A37F 69D6")); /* said again */

	/* Cut, stretched, or one character changed: not taken. */
	for (size_t i = 0; i < 68; i++) {
		strcpy(torn, line);
		torn[i] = torn[i] == 'Q' ? 'R' : 'Q';
		CHECK(!host_pad_part(&h, &c, torn) && !c.got);
		strcpy(torn, line);
		torn[i] = 0;
		CHECK(!host_pad_part(&h, &c, torn) && !c.got);
	}
	strcat(strcpy(torn, line), "0");
	CHECK(!host_pad_part(&h, &c, torn) && !c.got);

	/* Any order, twice over; news once, when the last one is in. */
	for (int i = 0; i < 2 * HOST_COVER_PARTS; i++) {
		part(line, bc1, i * 5 % HOST_COVER_PARTS);
		CHECK(host_pad_part(&h, &c, line) == (i == HOST_COVER_PARTS - 1));
	}
	CHECK(h.ready && !memcmp(c.bc1, bc1, sizeof(bc1)));
	for (int n = 0; n < HOST_COVER_BLOCKS; n++) {
		struct host_pad_msg m = host_cover_block(&c, (uint8_t)n);

		CHECK(m.position == (uint32_t)n);
		for (int i = 0; i < 8; i++) {
			CHECK((uint8_t)((i < 4 ? m.param1 : m.param2) >> (i % 4 * 8)) ==
			      bc1[n * 8 + i]);
		}
	}

	/* Other colours keep it; another number does not. */
	CHECK(host_pad_cover(&h, &c, "12AB 0001 0002") && h.ready);
	CHECK(host_pad_cover(&h, &c, "12AC 0001 0002") && !h.ready && !c.got);
	part(line, bc1, HOST_COVER_PARTS);
	CHECK(!host_pad_part(&h, &c, line) && !c.got);
	CHECK(host_pad_cover(&h, &c, "0000 0000 0000") && !h.cover);
}

int main(void)
{
	struct host_pad h = { .link = true, .page = 4 };
	char longest[80];

	host_pad_text(h.title, "So What");
	host_pad_text(h.artist, "Miles Davis");
	CHECK(round_trip(&h) == 6);
	h.pos = 84;
	h.len = 65535;
	h.clock = UINT32_MAX;
	h.volume = 255;
	h.cover = 0xFFFF;
	h.accent = 0xA37F;
	h.hue = 0x69D6;
	h.ready = true;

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
	CHECK(round_trip(&h) == 13);

	/* Nothing the font cannot draw; the case kept. */
	host_pad_text(h.title, "Sigur R\xC3\xB3s \x01~");
	CHECK(!strcmp(h.title, "Sigur Rs ~"));

	/* Nothing at all still says so. */
	h = (struct host_pad){ .link = false };
	CHECK(round_trip(&h) == 5);

	test_play();
	test_cover();

	puts("host touchpad: all passed");
	return 0;
}
