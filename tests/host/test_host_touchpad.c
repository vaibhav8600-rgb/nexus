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
	char got[6][HOST_PAD_TEXT];
	struct host_pad_msg m;
	uint8_t at = 0;
	int n = 0;
	uint32_t last = 0;

	memset(got, '#', sizeof(got));
	while (host_pad_next(h, &at, &m)) {
		CHECK(++n <= 25);
		last = m.position;
		if (m.position == 0x20) {
			CHECK((m.param1 & 1) == h->link);
			CHECK(!(m.param1 & 2) == h->paused);
			CHECK((m.param1 >> 8 & 0xFF) == h->page);
			CHECK(m.param1 >> 16 == h->modes);
			CHECK(m.param2 == h->mem_all);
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
			CHECK(m.param2 >> 16 == (h->ready | (uint32_t)h->fine << 1));
			continue;
		}
		if (m.position == 0x23) {
			CHECK((m.param1 & 0xFF) == h->cpu);
			CHECK((m.param1 >> 8 & 0xFF) == h->mem);
			CHECK(m.param1 >> 16 == h->mem_free);
			CHECK((m.param2 & 0xFFFFFF) == h->day);
			CHECK(m.param2 >> 24 == h->out);
			continue;
		}
		if (m.position == 0x24) {
			CHECK((int8_t)m.param1 == h->temp);
			CHECK((int8_t)(m.param1 >> 8) == h->high);
			CHECK((int8_t)(m.param1 >> 16) == h->low);
			CHECK(m.param1 >> 24 == h->sky);
			continue;
		}
		if (m.position == 0x25) {
			CHECK(m.param1 == h->up);
			CHECK((m.param2 & 0xFFFFFF) == h->net);
			CHECK(m.param2 >> 24 == h->disk);
			continue;
		}
		CHECK(m.position < 0x20 ||
		      (m.position >= 0x30 && m.position < 0x52));
		char *to = got[m.position >> 4] + (m.position & 15) * 8;

		CHECK((m.position & 15) < HOST_PAD_TEXT / 8);
		for (int i = 0; i < 4; i++) {
			to[i] = (char)(m.param1 >> (8 * i));
			to[4 + i] = (char)(m.param2 >> (8 * i));
		}
	}
	CHECK(last == 0x20);
	CHECK(!strcmp(got[0], h->title) && !strcmp(got[1], h->artist));
	CHECK(!strcmp(got[3], h->album) && !strcmp(got[4], h->place));
	CHECK(!strcmp(got[5], h->name));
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

static void test_modes(void)
{
	static const char *const bad[] = { "", "160", "160 ", "160 32", "65536 1",
					   "160 1 2", "x 1", "160 -1" };
	struct host_pad h = HOST_PAD_NOTHING;

	CHECK(!h.mem_all && !h.modes);
	CHECK(host_pad_modes(&h, "157 7") && h.mem_all == 157 && h.modes == 7);
	CHECK(!host_pad_modes(&h, "157 7"));
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!host_pad_modes(&h, bad[i]));
		CHECK(h.mem_all == 157 && h.modes == 7);
	}
	CHECK(host_pad_modes(&h, "0 0") && !h.mem_all && !h.modes);
}

static void test_health(void)
{
	static const char *const bad[] = { "", "1", "1 2", "1 2 3 4", "a 2 3",
					   "1 256 3", "1 2 16777216", "1 2 -3" };
	struct host_pad h = HOST_PAD_NOTHING;

	CHECK(!h.up && h.disk == 255 && h.net == HOST_PAD_NO_NET);
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		host_pad_health(&h, "744 48 2");
		CHECK(h.up == 744 && h.disk == 48 && h.net == 2);
		host_pad_health(&h, bad[i]);
		CHECK(!h.up && h.disk == 255 && h.net == HOST_PAD_NO_NET);
	}
	host_pad_health(&h, "744 255 16777215");
	CHECK(h.up == 744 && h.disk == 255 && h.net == HOST_PAD_NO_NET);
}

static void test_weather(void)
{
	static const char *const bad[] = {
		" ", "27", "27 31", "27 31 19", "27 31 19 ", "27 31 19 0 X",
		"27 31 19 16 X", "- 31 19 2 X", "100 31 19 2 X",
		"27 31 19 2X", "--5 31 19 2 X", "x",
	};
	struct host_pad h = HOST_PAD_NOTHING;

	CHECK(!host_pad_weather(&h, "")); /* none, as before */
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!host_pad_weather(&h, bad[i]));
		CHECK(h.temp == HOST_PAD_NO_TEMP && !h.sky && !h.place[0]);
	}
	CHECK(host_pad_weather(&h, "-5 0 -12 14 Some Town"));
	CHECK(h.temp == -5 && h.high == 0 && h.low == -12 && h.sky == 14);
	CHECK(!strcmp(h.place, "Some Town"));
	CHECK(!host_pad_weather(&h, "-5 0 -12 14 Some Town"));
	CHECK(host_pad_weather(&h, "27 31 19 2") && !h.place[0]);
	CHECK(host_pad_weather(&h, "") && h.temp == HOST_PAD_NO_TEMP);

	CHECK(host_pad_alone("37", 100, 255) == 37);
	CHECK(host_pad_alone("101", 100, 255) == 255);
	CHECK(host_pad_alone("37 ", 100, 255) == 37);
	CHECK(host_pad_alone("37 1", 100, 255) == 255);
	CHECK(host_pad_alone("", 100, 255) == 255);
}

static void test_cover(void)
{
	/* A part more than a cover has: one past the end is offered too. */
	static uint8_t bc1[(HOST_COVER_PARTS + 1) * HOST_COVER_PART];
	struct host_pad h = { .link = true };
	struct host_cover c = { .got = { 0 } };
	char line[80], torn[80];

	for (size_t i = 0; i < sizeof(bc1); i++) {
		bc1[i] = (uint8_t)(i * 167 + i / 256);
	}
	part(line, bc1, 0);
	CHECK(strlen(line) == 68);
	CHECK(!host_pad_part(&h, &c, line) && !c.got[0]); /* no cover named */

	CHECK(!host_pad_cover(&h, &c, "") && !host_pad_cover(&h, &c, "12G4 0000 0000"));
	CHECK(!host_pad_cover(&h, &c, "1234 0000 000") && !h.cover);
	CHECK(host_pad_cover(&h, &c, "12AB A37F 69D6"));
	CHECK(h.cover == 0x12AB && h.accent == 0xA37F && h.hue == 0x69D6);
	CHECK(!host_pad_cover(&h, &c, "12AB A37F 69D6")); /* said again */

	/* Cut, stretched, or one character changed: not taken. */
	for (size_t i = 0; i < 68; i++) {
		strcpy(torn, line);
		torn[i] = torn[i] == 'Q' ? 'R' : 'Q';
		CHECK(!host_pad_part(&h, &c, torn) && !c.got[0]);
		strcpy(torn, line);
		torn[i] = 0;
		CHECK(!host_pad_part(&h, &c, torn) && !c.got[0]);
	}
	strcat(strcpy(torn, line), "0");
	CHECK(!host_pad_part(&h, &c, torn) && !c.got[0]);

	/* Any order, twice over; news when the last of the small one is in,
	 * and of the large. */
	CHECK(host_cover_here(&h, &c) == 0);
	for (int i = 0; i < 2 * HOST_COVER_SMALL_PARTS; i++) {
		part(line, bc1, i * 5 % HOST_COVER_SMALL_PARTS);
		CHECK(host_pad_part(&h, &c, line) == (i == HOST_COVER_SMALL_PARTS - 1));
	}
	CHECK(h.ready && !h.fine);
	CHECK(host_cover_here(&h, &c) == HOST_COVER_SMALL_PARTS * 6);
	part(line, bc1, HOST_COVER_SMALL_PARTS + 1); /* the one before it lacks */
	CHECK(!host_pad_part(&h, &c, line));
	CHECK(host_cover_here(&h, &c) == HOST_COVER_SMALL_PARTS * 6);
	part(line, bc1, HOST_COVER_SMALL_PARTS);
	CHECK(!host_pad_part(&h, &c, line));
	CHECK(host_cover_here(&h, &c) == (HOST_COVER_SMALL_PARTS + 2) * 6);
	for (int i = 0; i < 2 * HOST_COVER_PARTS; i++) {
		int n = HOST_COVER_PARTS - 1 - i * 5 % HOST_COVER_PARTS;
		bool had = h.fine;

		part(line, bc1, n);
		CHECK(host_pad_part(&h, &c, line) == (h.fine && !had));
	}
	CHECK(h.fine && host_cover_here(&h, &c) == HOST_COVER_BLOCKS);
	CHECK(!memcmp(c.bc1, bc1, sizeof(c.bc1)));
	for (int n = 0; n < HOST_COVER_BLOCKS; n++) {
		struct host_pad_msg m = host_cover_block(&c, (uint16_t)n);

		CHECK(m.position == (uint32_t)n % 256);
		for (int i = 0; i < 8; i++) {
			CHECK((uint8_t)((i < 4 ? m.param1 : m.param2) >> (i % 4 * 8)) ==
			      bc1[n * 8 + i]);
		}
	}

	/* Other colours keep it; another number does not. */
	CHECK(host_pad_cover(&h, &c, "12AB 0001 0002") && h.ready);
	CHECK(host_pad_cover(&h, &c, "12AC 0001 0002") && !h.ready && !h.fine);
	CHECK(!c.got[0] && !c.got[HOST_COVER_PARTS / 32]);
	part(line, bc1, HOST_COVER_PARTS);
	CHECK(!host_pad_part(&h, &c, line) && !c.got[HOST_COVER_PARTS / 32]);
	CHECK(host_pad_cover(&h, &c, "0000 0000 0000") && !h.cover);
}

int main(void)
{
	struct host_pad h = { .link = true, .page = 4 };
	char longest[80];

	host_pad_text(h.title, "So What");
	host_pad_text(h.artist, "Miles Davis");
	CHECK(round_trip(&h) == 12);
	h.pos = 84;
	h.len = 65535;
	h.clock = UINT32_MAX;
	h.volume = 255;
	h.cover = 0xFFFF;
	h.accent = 0xA37F;
	h.hue = 0x69D6;
	h.ready = true;
	h.cpu = 37;
	h.mem = 255;
	h.mem_free = 65535;
	h.day = 20709;
	h.out = 6;
	h.temp = -5;
	h.high = 99;
	h.low = -99;
	h.sky = 15;
	h.fine = true;
	h.up = 99999999;
	h.net = HOST_PAD_NO_NET;
	h.disk = 48;
	h.mem_all = 65535;
	h.modes = 31;
	host_pad_cut(h.name, sizeof(h.name), "DESKTOP-1234567890");
	host_pad_cut(h.place, sizeof(h.place), "Abcdefghijklmnopq");
	CHECK(strlen(h.place) == HOST_PAD_PLACE - 1);

	/* Every length, on and either side of a message's eight. */
	memset(longest, 0, sizeof(longest));
	for (size_t n = 0; n < sizeof(longest) - 1; n++) {
		host_pad_text(h.title, longest);
		host_pad_text(h.artist, longest);
		host_pad_text(h.album, longest);
		CHECK(strlen(h.title) == (n < 39 ? n : 39));
		h.paused = n & 1;
		round_trip(&h);
		longest[n] = (char)('a' + n % 26);
	}
	CHECK(round_trip(&h) == 25);

	/* The music's levels, low byte first; anything else is not them. */
	CHECK(host_pad_wave("0180FF") == 0xFF8001);
	CHECK(host_pad_wave("FFFFFF") == 0xFFFFFF && !host_pad_wave("000000"));
	CHECK(host_pad_wave("") < 0 && host_pad_wave("0180F") < 0 &&
	      host_pad_wave("0180FF0") < 0 && host_pad_wave("0180fG") < 0);

	/* The numbers alone. */
	uint8_t at = HOST_PAD_NUMBERS;
	struct host_pad_msg m;
	int n = 0;

	while (host_pad_next(&h, &at, &m)) {
		n++;
	}
	CHECK(n == 6 && m.position == HOST_PAD_DONE);

	/* Nothing the font cannot draw; the case kept. */
	host_pad_text(h.title, "Sigur R\xC3\xB3s \x01~");
	CHECK(!strcmp(h.title, "Sigur Rs ~"));

	/* Nothing at all still says so. */
	h = (struct host_pad){ .link = false };
	CHECK(round_trip(&h) == 11);

	test_play();
	test_weather();
	test_health();
	test_modes();
	test_cover();

	puts("host touchpad: all passed");
	return 0;
}
