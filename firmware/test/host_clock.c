/*
 * host_clock.c: unit tests on the build host of
 *   - platform/caltime.c against the C library (timegm / gmtime): every
 *     day from 2000-01-01 to 2127-12-31, month ends, leap years (2000 is
 *     one, 2100 is not), weekdays, validity and the text form
 *   - platform/cmdline.c: line collection (CR, junk, long lines, other
 *     lines) and the command parser
 *   - app/clockface.c: rendered pictures against pixel maps drawn by hand
 *     below, and their palettes
 * Exit code 0 when everything passes.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* ---- caltime --------------------------------------------------------------------- */

static time_t epoch2000(void)
{
	struct tm tm = { .tm_year = 100, .tm_mon = 0, .tm_mday = 1 };

	return timegm(&tm);
}

static void test_caltime(void)
{
	time_t e = epoch2000(), x;
	struct caltime t, u;
	struct tm tm;
	uint32_t d, s, bad = 0;
	char b[32];

	CHECK(e == 946684800, "2000-01-01 is unix %ld", (long)e);
	/* every day to the end of 2127, at 00:00:00 and 23:59:59 */
	for (d = 0;; d++) {
		s = d * 86400U;
		x = e + s;
		gmtime_r(&x, &tm);
		if (tm.tm_year + 1900 > 2127)
			break;
		cal_from_seconds(s, &t);
		if (t.year != tm.tm_year + 1900 || t.month != tm.tm_mon + 1 ||
		    t.day != tm.tm_mday || t.hour || t.min || t.sec || t.wday != tm.tm_wday ||
		    cal_to_seconds(&t) != s || !cal_valid(&t) || cal_weekday(&t) != t.wday)
			bad++;
		cal_from_seconds(s + 86399, &u);
		if (u.day != t.day || u.hour != 23 || u.min != 59 || u.sec != 59 ||
		    cal_to_seconds(&u) != s + 86399)
			bad++;
	}
	CHECK(bad == 0, "%u day conversions differ from the C library", bad);
	CHECK(d == 46751, "days 2000..2127: %u", d);
	/* random seconds */
	srand(2000);
	for (d = 0, bad = 0; d < 100000; d++) {
		s = (uint32_t)rand() % (46751U * 86400U);
		x = e + s;
		gmtime_r(&x, &tm);
		cal_from_seconds(s, &t);
		if (t.year != tm.tm_year + 1900 || t.month != tm.tm_mon + 1 ||
		    t.day != tm.tm_mday || t.hour != tm.tm_hour || t.min != tm.tm_min ||
		    t.sec != tm.tm_sec || t.wday != tm.tm_wday || cal_to_seconds(&t) != s)
			bad++;
	}
	CHECK(bad == 0, "%u random conversions differ", bad);
	/* month ends and leap years */
	CHECK(cal_days_in_month(2000, 2) == 29 && cal_days_in_month(2100, 2) == 28 &&
	      cal_days_in_month(2024, 2) == 29 && cal_days_in_month(2026, 2) == 28 &&
	      cal_days_in_month(2026, 4) == 30 && cal_days_in_month(2026, 12) == 31 &&
	      cal_days_in_month(2026, 0) == 0 && cal_days_in_month(2026, 13) == 0,
	      "days in month");
	t = (struct caltime){ 2100, 2, 29, 0, 0, 0, 0 };
	CHECK(!cal_valid(&t), "2100-02-29 invalid");
	t = (struct caltime){ 2000, 2, 29, 0, 0, 0, 0 };
	CHECK(cal_valid(&t), "2000-02-29 valid");
	t = (struct caltime){ 2026, 4, 31, 0, 0, 0, 0 };
	CHECK(!cal_valid(&t), "2026-04-31 invalid");
	t = (struct caltime){ 1999, 12, 31, 23, 59, 59, 0 };
	CHECK(!cal_valid(&t), "1999 invalid");
	t = (struct caltime){ 2128, 1, 1, 0, 0, 0, 0 };
	CHECK(!cal_valid(&t), "2128 invalid (RTC year field)");
	t = (struct caltime){ 2026, 1, 1, 24, 0, 0, 0 };
	CHECK(!cal_valid(&t), "hour 24 invalid");
	t = (struct caltime){ 2026, 1, 1, 0, 60, 0, 0 };
	CHECK(!cal_valid(&t), "minute 60 invalid");
	cal_from_seconds(0, &t);
	CHECK(t.wday == 6, "2000-01-01 is a Saturday (6)");
	/* text */
	CHECK(cal_parse("2026-11-10 12:34:56", &t) == 0 && t.year == 2026 && t.month == 11 &&
	      t.day == 10 && t.hour == 12 && t.min == 34 && t.sec == 56 && t.wday == 2,
	      "parse 2026-11-10 12:34:56 (a Tuesday)");
	cal_format(b, sizeof(b), &t);
	CHECK(!strcmp(b, "2026-11-10 12:34:56"), "format: %s", b);
	CHECK(cal_parse("2024-02-29 00:00:00", &t) == 0, "leap day parses");
	CHECK(cal_parse("2023-02-29 00:00:00", &t) < 0, "2023-02-29 refused");
	CHECK(cal_parse("2026-11-10T12:34:56", &t) < 0, "T refused");
	CHECK(cal_parse("2026-11-10 12:34:56 ", &t) < 0, "trailing space refused");
	CHECK(cal_parse("2026-11-10 12:34:5", &t) < 0, "short field refused");
	CHECK(cal_parse("2026-1-10 12:34:56", &t) < 0, "one digit month refused");
	CHECK(cal_parse("2026-11-10 12:34", &t) < 0, "no seconds refused");
	CHECK(cal_parse("1999-12-31 23:59:59", &t) < 0, "1999 refused");
	CHECK(cal_parse("2127-12-31 23:59:59", &t) == 0, "2127-12-31 23:59:59 parses");
	CHECK(cal_parse("", &t) < 0, "empty refused");
}

/* ---- command lines ------------------------------------------------------------------ */

static int feed_str(struct cmd_line *l, const char *s, char lines[][CMD_LINE_MAX], int max)
{
	int n = 0;

	for (; *s; s++)
		if (cmd_line_feed(l, (uint8_t)*s) && n < max)
			strcpy(lines[n++], l->buf);
	return n;
}

static void test_cmdline(void)
{
	struct cmd_line l;
	struct cmd c;
	char got[8][CMD_LINE_MAX], longl[CMD_LINE_MAX + 2];
	int n;

	memset(&l, 0, sizeof(l));
	n = feed_str(&l, "hello world\n@@TBX STATUS\r\njunk@@TBX GETTIME\n@@TBX \n"
		     "@@TBX TIME 2026-11-10 12:34:56\n@@tbx STATUS\n", got, 8);
	CHECK(n == 2 && !strcmp(got[0], "@@TBX STATUS") &&
	      !strcmp(got[1], "@@TBX TIME 2026-11-10 12:34:56"),
	      "lines: %d, first \"%s\"", n, n ? got[0] : "");
	CHECK(l.lines == 2 && l.dropped == 4, "lines %u dropped %u", l.lines, l.dropped);
	memset(longl, 'A', sizeof(longl));
	memcpy(longl, "@@TBX ", 6);
	longl[CMD_LINE_MAX] = '\n';
	longl[CMD_LINE_MAX + 1] = 0;
	n = feed_str(&l, longl, got, 8);
	CHECK(n == 0, "line of %d bytes (longer than %d with the NUL) dropped", CMD_LINE_MAX, CMD_LINE_MAX);
	longl[CMD_LINE_MAX - 1] = '\n';	/* the longest line that fits: CMD_LINE_MAX - 1 bytes */
	longl[CMD_LINE_MAX] = 0;
	n = feed_str(&l, longl, got, 8);
	CHECK(n == 1 && strlen(got[0]) == CMD_LINE_MAX - 1, "a line of %d bytes is kept", CMD_LINE_MAX - 1);
	n = feed_str(&l, "@@TBX KEYLOG 30\n", got, 8);
	CHECK(n == 1 && !strcmp(got[0], "@@TBX KEYLOG 30"), "line after a long one");

	/* plan 16 D3, D8: COLOUR and FONT */
	cmd_parse("@@TBX COLOUR", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_SHOW, "COLOUR alone");
	cmd_parse("@@TBX COLOUR 4", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_PRESET && c.value == 4, "COLOUR 4");
	cmd_parse("@@TBX COLOUR 0", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_PRESET && c.value == 0, "COLOUR 0");
	cmd_parse("@@TBX COLOUR 7", &c);
	CHECK(c.type == CMD_BADARGS && !strcmp(c.name, "COLOUR"), "COLOUR 7");
	cmd_parse("@@TBX COLOUR HOUR AUTO", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_HOUR && c.value3 == 1, "COLOUR HOUR AUTO");
	cmd_parse("@@TBX COLOUR MINUTE AUTO", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_MINUTE && c.value3 == 1, "COLOUR MINUTE AUTO");
	cmd_parse("@@TBX COLOUR HOUR 12ab9F", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_HOUR && !c.value3 && c.value == 0x12AB9F,
	      "COLOUR HOUR 12ab9F (either case)");
	cmd_parse("@@TBX COLOUR MINUTE 000000", &c);
	CHECK(c.type == CMD_COLOUR && c.value2 == CMD_COLOUR_MINUTE && !c.value3 && c.value == 0,
	      "COLOUR MINUTE 000000");
	{
		static const char *const bad[] = {
			"COLOUR HOUR", "COLOUR HOUR 12345", "COLOUR HOUR 1234567", "COLOUR HOUR 12345G",
			"COLOUR HOUR auto", "COLOUR HOUR AUTO X", "COLOUR HOUR 12", "COLOUR SECOND 000000",
			"COLOUR AUTO", "COLOUR 123456", "COLOUR 1 2", "COLOUR HOUR #112233",
			"FONT 5", "FONT -1", "FONT x", "FONT 1 2", "FONT 00000a",
		};
		char line[64];
		uint32_t i;

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			snprintf(line, sizeof(line), "@@TBX %s", bad[i]);
			cmd_parse(line, &c);
			CHECK(c.type == CMD_BADARGS && !strncmp(c.name, bad[i], strlen(c.name)),
			      "bad arguments: %s", bad[i]);
		}
	}
	/* plan 16 D9: BRIGHT AUTO [ON|OFF], NIGHT n, TIMES HHMM HHMM */
	cmd_parse("@@TBX BRIGHT 9", &c);
	CHECK(c.type == CMD_BRIGHT && c.value == 9, "BRIGHT 9");
	cmd_parse("@@TBX BRIGHT AUTO", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_SHOW, "BRIGHT AUTO");
	cmd_parse("@@TBX BRIGHT AUTO ON", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_AUTO && c.value == 1, "BRIGHT AUTO ON");
	cmd_parse("@@TBX BRIGHT AUTO OFF", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_AUTO && c.value == 0, "BRIGHT AUTO OFF");
	cmd_parse("@@TBX BRIGHT NIGHT 1", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_NIGHT && c.value == 1, "BRIGHT NIGHT 1");
	cmd_parse("@@TBX BRIGHT NIGHT 15", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_NIGHT && c.value == 15, "BRIGHT NIGHT 15");
	cmd_parse("@@TBX BRIGHT TIMES 2200 0700", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value2 == CMD_BRIGHTX_TIMES && c.value == 1320 && c.value3 == 420,
	      "BRIGHT TIMES 2200 0700: minutes of the day");
	cmd_parse("@@TBX BRIGHT TIMES 0000 2359", &c);
	CHECK(c.type == CMD_BRIGHTX && c.value == 0 && c.value3 == 1439, "BRIGHT TIMES 0000 2359");
	{
		static const char *const bad[] = {
			"BRIGHT", "BRIGHT 0", "BRIGHT 16", "BRIGHT AUTO ON X", "BRIGHT AUTO on", "BRIGHT AUTO 1",
			"BRIGHT AUTOX", "BRIGHT NIGHT", "BRIGHT NIGHT 0", "BRIGHT NIGHT 16", "BRIGHT NIGHT 1 2",
			"BRIGHT TIMES", "BRIGHT TIMES 2200", "BRIGHT TIMES 2200 0700 1", "BRIGHT TIMES 2400 0700",
			"BRIGHT TIMES 2200 0760", "BRIGHT TIMES 220 0700", "BRIGHT TIMES 22000 0700",
			"BRIGHT TIMES 22:00 07:00", "BRIGHT TIMES 2200 07a0", "BRIGHT DAY 3",
		};
		char line[64];
		uint32_t i;

		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			snprintf(line, sizeof(line), "@@TBX %s", bad[i]);
			cmd_parse(line, &c);
			CHECK(c.type == CMD_BADARGS && !strcmp(c.name, "BRIGHT"), "bad arguments: %s", bad[i]);
		}
	}
	cmd_parse("@@TBX FONT", &c);
	CHECK(c.type == CMD_FONT && c.value2 == 0, "FONT alone");
	cmd_parse("@@TBX FONT 0", &c);
	CHECK(c.type == CMD_FONT && c.value2 == 1 && c.value == 0, "FONT 0");
	cmd_parse("@@TBX FONT 4", &c);
	CHECK(c.type == CMD_FONT && c.value2 == 1 && c.value == 4, "FONT 4");

	cmd_parse("@@TBX TIME 2026-11-10 12:34:56", &c);
	CHECK(c.type == CMD_TIME && c.time.year == 2026 && c.time.sec == 56 &&
	      c.time.wday == 2 && !strcmp(c.name, "TIME"), "TIME");
	cmd_parse("@@TBX TIME 2026-02-30 12:34:56", &c);
	CHECK(c.type == CMD_BADARGS, "TIME with a bad date");
	cmd_parse("@@TBX TIME", &c);
	CHECK(c.type == CMD_BADARGS, "TIME without a time");
	cmd_parse("@@TBX TIMEX 2026-11-10 12:34:56", &c);
	CHECK(c.type == CMD_UNKNOWN && !strcmp(c.name, "TIMEX"), "TIMEX unknown");
	cmd_parse("@@TBX GETTIME", &c);
	CHECK(c.type == CMD_GETTIME, "GETTIME");
	cmd_parse("@@TBX GETTIME now", &c);
	CHECK(c.type == CMD_BADARGS, "GETTIME with an argument");
	cmd_parse("@@TBX STATUS", &c);
	CHECK(c.type == CMD_STATUS, "STATUS");
	cmd_parse("@@TBX KEYLOG 30", &c);
	CHECK(c.type == CMD_KEYLOG && c.value == 30, "KEYLOG 30");
	cmd_parse("@@TBX KEYLOG 0", &c);
	CHECK(c.type == CMD_KEYLOG && c.value == 0, "KEYLOG 0");
	cmd_parse("@@TBX KEYLOG 3600", &c);
	CHECK(c.type == CMD_KEYLOG && c.value == 3600, "KEYLOG 3600");
	cmd_parse("@@TBX KEYLOG 3601", &c);
	CHECK(c.type == CMD_BADARGS, "KEYLOG 3601");
	cmd_parse("@@TBX KEYLOG", &c);
	CHECK(c.type == CMD_BADARGS, "KEYLOG without seconds");
	cmd_parse("@@TBX KEYLOG 12x", &c);
	CHECK(c.type == CMD_BADARGS, "KEYLOG 12x");
	cmd_parse("@@TBX KEYLOG 123456", &c);
	CHECK(c.type == CMD_BADARGS, "KEYLOG 6 digits");
	cmd_parse("@@TBX UPDATE", &c);
	CHECK(c.type == CMD_UPDATE, "UPDATE");
	cmd_parse("@@TBX FILES", &c);
	CHECK(c.type == CMD_FILES, "FILES");
	cmd_parse("@@TBX FILES x", &c);
	CHECK(c.type == CMD_BADARGS, "FILES with an argument");
	cmd_parse("@@TBX PLAY MOVIE 12", &c);
	CHECK(c.type == CMD_PLAY && !strcmp(c.arg, "MOVIE") && c.value == 12, "PLAY MOVIE 12");
	cmd_parse("@@TBX PLAY GIF 0", &c);
	CHECK(c.type == CMD_PLAY && !strcmp(c.arg, "GIF") && c.value == 0, "PLAY GIF 0");
	cmd_parse("@@TBX PLAY MOVIE", &c);
	CHECK(c.type == CMD_BADARGS, "PLAY without a number");
	cmd_parse("@@TBX PLAY MOVIE 1 2", &c);
	CHECK(c.type == CMD_BADARGS, "PLAY with two numbers");
	cmd_parse("@@TBX PLAY MOVIE 123456", &c);
	CHECK(c.type == CMD_BADARGS, "PLAY with 6 digits");
	cmd_parse("@@TBX PLAY ABCDEFGHIJKLMNOPQ 1", &c);
	CHECK(c.type == CMD_BADARGS, "PLAY with a 17 character file name");
	cmd_parse("@@TBX PLAY", &c);
	CHECK(c.type == CMD_BADARGS, "PLAY alone");
	cmd_parse("@@TBX MODE anim", &c);
	CHECK(c.type == CMD_MODE && !strcmp(c.arg, "anim"), "MODE anim");
	cmd_parse("@@TBX MODE", &c);
	CHECK(c.type == CMD_BADARGS, "MODE alone");
	cmd_parse("@@TBX MODE anim text", &c);
	CHECK(c.type == CMD_BADARGS, "MODE with two names");
	cmd_parse("@@TBX SETTINGS", &c);
	CHECK(c.type == CMD_SETTINGS, "SETTINGS");
	cmd_parse("@@TBX SETTINGS RESET", &c);
	CHECK(c.type == CMD_SETTINGS_RESET, "SETTINGS RESET");
	cmd_parse("@@TBX SETTINGS RESET now", &c);
	CHECK(c.type == CMD_BADARGS, "SETTINGS RESET now");
	cmd_parse("@@TBX SETTINGS reset", &c);
	CHECK(c.type == CMD_BADARGS, "SETTINGS reset (lower case)");
	/* audio (block 6) */
	cmd_parse("@@TBX TONE 1000 500", &c);
	CHECK(c.type == CMD_TONE && c.value == 1000 && c.value2 == 500 && !c.value3,
	      "TONE 1000 500");
	cmd_parse("@@TBX TONE 440 60000 48000", &c);
	CHECK(c.type == CMD_TONE && c.value == 440 && c.value2 == 60000 && c.value3 == 48000,
	      "TONE 440 60000 48000");
	cmd_parse("@@TBX TONE 20 1 4000", &c);
	CHECK(c.type == CMD_TONE && c.value == 20 && c.value2 == 1 && c.value3 == 4000,
	      "TONE 20 1 4000 (lower limits)");
	cmd_parse("@@TBX TONE 19 100", &c);
	CHECK(c.type == CMD_BADARGS, "TONE 19 Hz");
	cmd_parse("@@TBX TONE 20001 100", &c);
	CHECK(c.type == CMD_BADARGS, "TONE 20001 Hz");
	cmd_parse("@@TBX TONE 1000 0", &c);
	CHECK(c.type == CMD_BADARGS, "TONE 0 ms");
	cmd_parse("@@TBX TONE 1000 60001", &c);
	CHECK(c.type == CMD_BADARGS, "TONE 60001 ms");
	cmd_parse("@@TBX TONE 1000 100 3999", &c);
	CHECK(c.type == CMD_BADARGS, "TONE rate 3999");
	cmd_parse("@@TBX TONE 1000 100 48001", &c);
	CHECK(c.type == CMD_BADARGS, "TONE rate 48001");
	cmd_parse("@@TBX TONE 1000", &c);
	CHECK(c.type == CMD_BADARGS, "TONE without ms");
	cmd_parse("@@TBX TONE 1000 100 22050 1", &c);
	CHECK(c.type == CMD_BADARGS, "TONE with 4 numbers");
	cmd_parse("@@TBX TONE x 100", &c);
	CHECK(c.type == CMD_BADARGS, "TONE x");
	cmd_parse("@@TBX BEEP 3", &c);
	CHECK(c.type == CMD_BEEP && c.value == 3, "BEEP 3");
	cmd_parse("@@TBX BEEP 99", &c);
	CHECK(c.type == CMD_BEEP && c.value == 99, "BEEP 99 parses (the handler checks n)");
	cmd_parse("@@TBX BEEP", &c);
	CHECK(c.type == CMD_BADARGS, "BEEP alone");
	cmd_parse("@@TBX VOLUME 0", &c);
	CHECK(c.type == CMD_VOLUME && c.value == 0, "VOLUME 0");
	cmd_parse("@@TBX VOLUME 100", &c);
	CHECK(c.type == CMD_VOLUME && c.value == 100, "VOLUME 100");
	cmd_parse("@@TBX VOLUME 101", &c);
	CHECK(c.type == CMD_BADARGS, "VOLUME 101");
	cmd_parse("@@TBX AUDIO", &c);
	CHECK(c.type == CMD_AUDIO, "AUDIO");
	cmd_parse("@@TBX AUDIO STOP", &c);
	CHECK(c.type == CMD_AUDIO_STOP, "AUDIO STOP");
	cmd_parse("@@TBX AUDIO DUMP", &c);
	CHECK(c.type == CMD_AUDIO_DUMP, "AUDIO DUMP");
	cmd_parse("@@TBX AUDIO PA 24", &c);
	CHECK(c.type == CMD_AUDIO_PA && c.value == 24, "AUDIO PA 24");
	cmd_parse("@@TBX AUDIO PA 18", &c);
	CHECK(c.type == CMD_BADARGS, "AUDIO PA 18");
	cmd_parse("@@TBX AUDIO STOP now", &c);
	CHECK(c.type == CMD_BADARGS, "AUDIO STOP now");
	cmd_parse("@@TBX AUDIO stop", &c);
	CHECK(c.type == CMD_BADARGS, "AUDIO stop (lower case)");
	cmd_parse("@@TBX KEYCLICK 1", &c);
	CHECK(c.type == CMD_KEYCLICK && c.value == 1, "KEYCLICK 1");
	cmd_parse("@@TBX KEYCLICK 2", &c);
	CHECK(c.type == CMD_BADARGS, "KEYCLICK 2");
	cmd_parse("@@TBX PLAY VOICE 3", &c);
	CHECK(c.type == CMD_PLAY && !strcmp(c.arg, "VOICE") && c.value == 3, "PLAY VOICE 3");
	cmd_parse("@@TBX MP3BENCH 3", &c);
	CHECK(c.type == CMD_MP3BENCH && c.value == 3 && c.value2 == CMD_MP3BENCH_FRAMES &&
	      !c.arg[0], "MP3BENCH 3 (default frames)");
	cmd_parse("@@TBX MP3BENCH 49 3000", &c);
	CHECK(c.type == CMD_MP3BENCH && c.value == 49 && c.value2 == 3000, "MP3BENCH 49 3000");
	cmd_parse("@@TBX MP3BENCH 49 3001", &c);
	CHECK(c.type == CMD_BADARGS, "MP3BENCH 49 3001");
	cmd_parse("@@TBX MP3BENCH 49 0", &c);
	CHECK(c.type == CMD_BADARGS, "MP3BENCH 49 0");
	cmd_parse("@@TBX MP3BENCH", &c);
	CHECK(c.type == CMD_BADARGS, "MP3BENCH without a prompt");
	cmd_parse("@@TBX MP3BENCH x", &c);
	CHECK(c.type == CMD_BADARGS, "MP3BENCH x");
	cmd_parse("@@TBX MP3BENCH 1 2 3", &c);
	CHECK(c.type == CMD_BADARGS, "MP3BENCH 1 2 3");
	/* the clock step (Bluetooth stage 4a) */
	cmd_parse("@@TBX CLOCK", &c);
	CHECK(c.type == CMD_CLOCK, "CLOCK");
	cmd_parse("@@TBX CLOCK 240", &c);
	CHECK(c.type == CMD_CLOCK_SET && c.value == 240, "CLOCK 240");
	cmd_parse("@@TBX CLOCK 120", &c);
	CHECK(c.type == CMD_CLOCK_SET && c.value == 120, "CLOCK 120");
	cmd_parse("@@TBX CLOCK 200", &c);
	CHECK(c.type == CMD_BADARGS, "CLOCK 200");
	cmd_parse("@@TBX CLOCK 240 1", &c);
	CHECK(c.type == CMD_BADARGS, "CLOCK 240 1");
	cmd_parse("@@TBX CLOCK BOOT 240", &c);
	CHECK(c.type == CMD_CLOCK_BOOT && c.value == 240, "CLOCK BOOT 240");
	cmd_parse("@@TBX CLOCK BOOT 120", &c);
	CHECK(c.type == CMD_CLOCK_BOOT && c.value == 120, "CLOCK BOOT 120");
	cmd_parse("@@TBX CLOCK BOOT", &c);
	CHECK(c.type == CMD_BADARGS, "CLOCK BOOT alone");
	cmd_parse("@@TBX CLOCK BOOT 100", &c);
	CHECK(c.type == CMD_BADARGS, "CLOCK BOOT 100");
	cmd_parse("@@TBX CLOCK boot 240", &c);
	CHECK(c.type == CMD_BADARGS, "CLOCK boot (lower case)");
	cmd_parse("@@TBX BTDUMP", &c);
	CHECK(c.type == CMD_BTDUMP, "BTDUMP");
	cmd_parse("@@TBX BTDUMP 1", &c);
	CHECK(c.type == CMD_BADARGS, "BTDUMP 1");
	/* Bluetooth stage 3 */
	cmd_parse("@@TBX SBCBENCH", &c);
	CHECK(c.type == CMD_SBCBENCH && c.value == CMD_SBCBENCH_FRAMES, "SBCBENCH (default)");
	cmd_parse("@@TBX SBCBENCH 10000", &c);
	CHECK(c.type == CMD_SBCBENCH && c.value == 10000, "SBCBENCH 10000");
	cmd_parse("@@TBX SBCBENCH 10001", &c);
	CHECK(c.type == CMD_BADARGS, "SBCBENCH 10001");
	cmd_parse("@@TBX SBCBENCH 0", &c);
	CHECK(c.type == CMD_BADARGS, "SBCBENCH 0");
	cmd_parse("@@TBX SBCBENCH 5 5", &c);
	CHECK(c.type == CMD_BADARGS, "SBCBENCH 5 5");
	cmd_parse("@@TBX SBCPLAY", &c);
	CHECK(c.type == CMD_SBCPLAY && c.value == CMD_SBCPLAY_S && !c.ivalue &&
	      c.value2 == CMD_SBCPLAY_JITTER && !c.value3 && !c.arg[0], "SBCPLAY (defaults)");
	cmd_parse("@@TBX SBCPLAY 600 100", &c);
	CHECK(c.type == CMD_SBCPLAY && c.value == 600 && c.ivalue == 100 &&
	      c.value2 == CMD_SBCPLAY_JITTER, "SBCPLAY 600 100");
	cmd_parse("@@TBX SBCPLAY 600 -100 40 1", &c);
	CHECK(c.type == CMD_SBCPLAY && c.value == 600 && c.ivalue == -100 && c.value2 == 40 &&
	      c.value3 == 1, "SBCPLAY 600 -100 40 1");
	cmd_parse("@@TBX SBCPLAY 60 +1000 200", &c);
	CHECK(c.type == CMD_SBCPLAY && c.ivalue == 1000 && c.value2 == 200, "SBCPLAY 60 +1000 200");
	cmd_parse("@@TBX SBCPLAY 60 -1001", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 60 -1001");
	cmd_parse("@@TBX SBCPLAY 60 0 201", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 60 0 201");
	cmd_parse("@@TBX SBCPLAY 0", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 0");
	cmd_parse("@@TBX SBCPLAY 3601", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 3601");
	cmd_parse("@@TBX SBCPLAY 60 -", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 60 -");
	cmd_parse("@@TBX SBCPLAY 60 0 0 1 2", &c);
	CHECK(c.type == CMD_BADARGS, "SBCPLAY 60 0 0 1 2");
	cmd_parse("@@TBX SCREENSLICE 0", &c);
	CHECK(c.type == CMD_SCREENSLICE && c.value == 0, "SCREENSLICE 0");
	cmd_parse("@@TBX SCREENSLICE 2", &c);
	CHECK(c.type == CMD_BADARGS, "SCREENSLICE 2");
	cmd_parse("@@TBX LOOPGAP", &c);
	CHECK(c.type == CMD_LOOPGAP, "LOOPGAP");
	cmd_parse("@@TBX LOOPGAP RESET", &c);
	CHECK(c.type == CMD_LOOPGAP_RESET, "LOOPGAP RESET");
	cmd_parse("@@TBX LOOPGAP 1", &c);
	CHECK(c.type == CMD_BADARGS, "LOOPGAP 1");
	cmd_parse("@@TBX FOO bar", &c);
	CHECK(c.type == CMD_UNKNOWN && !strcmp(c.name, "FOO"), "FOO");
	cmd_parse("@@TBX AVERYLONGCOMMANDNAMEINDEED", &c);
	CHECK(c.type == CMD_UNKNOWN && strlen(c.name) == sizeof(c.name) - 1, "long name cut");
}

/* ---- clock face ------------------------------------------------------------------------- */

/* '.' = 0, then the palette index by letter: clock H 1 (hour), M 2
 * (minutes), S 3 (seconds bar); status A 1 (white), B 2 (fill) */
static void check_map(const char *what, const uint8_t *pix, const char *const rows[16])
{
	uint32_t y, x, v, bad = 0;

	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++) {
			switch (rows[y][x]) {
			case 'H': case 'A': v = 1; break;
			case 'M': case 'B': v = 2; break;
			case 'S': v = 3; break;
			default: v = 0;
			}
			if (pix[y * 16 + x] != v)
				bad++;
		}
	if (bad) {
		printf("%s: got\n", what);
		for (y = 0; y < 16; y++) {
			for (x = 0; x < 16; x++)
				putchar(".123"[pix[y * 16 + x] & 3]);
			putchar('\n');
		}
	}
	CHECK(bad == 0, "%s: %u pixels differ", what, bad);
}

static int rgb(const uint8_t *p, int r, int g, int b)
{
	return p[0] == r && p[1] == g && p[2] == b;
}

static void test_face(void)
{
	static const char *const c1234[16] = {
		"....H.....HHH...",
		"...HH....H...H..",
		"....H........H..",
		"....H.......H...",
		"....H......H....",
		"....H.....H.....",
		"...HHH...HHHHH..",
		"................",
		"..MMMMM.....M...",
		".....M.....MM...",
		"....M.....M.M...",
		".....M...M..M...",
		"......M..MMMMM..",
		"..M...M.....M...",
		"...MMM......M...",
		"SSSSSSSS........",
	};
	static const char *const c0000[16] = {
		"...HHH....HHH...",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"...HHH....HHH...",
		"................",
		"...MMM....MMM...",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"...MMM....MMM...",
		"................",
	};
	static const char *const cnone[16] = {
		"................",
		"................",
		"................",
		"..HHHHH..HHHHH..",
		"................",
		"................",
		"................",
		"................",
		"................",
		"................",
		"................",
		"..MMMMM..MMMMM..",
		"................",
		"................",
		"................",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const s87[16] = {
		"................",
		"..AAA.AAA.A.A...",
		"..A.A...A...A...",
		"..AAA...A..A....",
		"..A.A...A.A.....",
		"..AAA...A.A.A...",
		"................",
		"................",
		"AAAAAAAAAAAAAA..",
		"ABBBBBBBBBB..A..",
		"ABBBBBBBBBB..AAA",
		"ABBBBBBBBBB..AAA",
		"ABBBBBBBBBB..AAA",
		"ABBBBBBBBBB..A..",
		"AAAAAAAAAAAAAA..",
		"................",
	};
	static const char *const s100[16] = {
		"................",
		".A..AAA.AAA.A.A.",
		"AA..A.A.A.A...A.",
		".A..A.A.A.A..A..",
		".A..A.A.A.A.A...",
		"AAA.AAA.AAA.A.A.",
		"................",
		"................",
		"AAAAAAAAAAAAAA..",
		"ABBBBBBBBBBBBA..",
		"ABBBBBBBBBBBBABB",
		"ABBBBBBBBBBBBABB",
		"ABBBBBBBBBBBBABB",
		"ABBBBBBBBBBBBA..",
		"AAAAAAAAAAAAAA..",
		"................",
	};
	static const char *const s5[16] = {
		"................",
		"....AAA.A.A.....",
		"....A.....A.....",
		"....AAA..A......",
		"......A.A.......",
		"....AAA.A.A.....",
		"................",
		"................",
		"AAAAAAAAAAAAAA..",
		"AB...........A..",
		"AB...........AAA",
		"AB...........AAA",
		"AB...........AAA",
		"AB...........A..",
		"AAAAAAAAAAAAAA..",
		"................",
	};
	static const char *const sunk[16] = {
		"................",
		"..........A.A...",
		"............A...",
		"..AAA.AAA..A....",
		"..........A.....",
		"..........A.A...",
		"................",
		"................",
		"AAAAAAAAAAAAAA..",
		"A............A..",
		"A............AAA",
		"A............AAA",
		"A............AAA",
		"A............A..",
		"AAAAAAAAAAAAAA..",
		"................",
	};
	uint8_t pix[256], pal[FACE_COLOURS][3];
	struct caltime t = { 2026, 11, 10, 12, 34, 29, 2 };
	uint32_t s, n;

	CHECK(face_clock(pix, pal, &t, 29) == 4, "4 colours");
	check_map("clock 12:34:29", pix, c1234);
	CHECK(rgb(pal[0], 0, 0, 0) && rgb(pal[1], 255, 64, 0) && rgb(pal[2], 255, 255, 255) &&
	      rgb(pal[3], 0, 64, 255), "clock palette at 12 h");
	t.hour = 0;
	t.min = 0;
	face_clock(pix, pal, &t, 0);
	check_map("clock 00:00:00", pix, c0000);
	t.hour = 13;
	face_clock(pix, pal, &t, 0);
	CHECK(rgb(pal[1], 255, 128, 0), "hour colour repeats every 12 h (13 h = 1 h)");
	face_clock(pix, pal, 0, 59);
	check_map("clock without time", pix, cnone);
	CHECK(rgb(pal[1], 255, 0, 0) && rgb(pal[2], 255, 0, 0), "no time: red");
	for (s = 0; s < 60; s++) {
		face_clock(pix, pal, 0, s);
		for (n = 0; n < 16 && pix[15 * 16 + n] == 3; n++)
			;
		CHECK(n == (s + 1) * 16 / 60, "bar at %u s: %u pixels", s, n);
	}

	/* clock options: 12 h */
	{
		uint8_t pix2[256], pal2[FACE_COLOURS][3];
		struct caltime u = { 2026, 11, 10, 0, 34, 29, 2 }, v = u;

		v.hour = 12;
		face_clock_opts(pix, pal, &u, 29, 1, 0, settings_preset_rgb(1), 0);
		face_clock(pix2, pal2, &v, 29);
		CHECK(!memcmp(pix, pix2, 256), "12 h: 00:34 shows as 12:34");
		u.hour = 13;
		v.hour = 1;
		face_clock_opts(pix, pal, &u, 29, 1, 0, settings_preset_rgb(1), 0);
		face_clock(pix2, pal2, &v, 29);
		CHECK(!memcmp(pix, pix2, 256), "12 h: 13:34 shows as 01:34");
		face_clock_opts(pix, pal, &u, 29, 0, 0, settings_preset_rgb(1), 0);
		face_clock(pix2, pal2, &u, 29);
		CHECK(!memcmp(pix, pix2, 256) && !memcmp(pal, pal2, sizeof(pal)),
		      "24 h, defaults: the plain clock");
		face_clock_opts(pix, pal, 0, 59, 1, 0, settings_preset_rgb(1), 0);
		check_map("clock without time, with options", pix, cnone);
		CHECK(rgb(pal[1], 255, 0, 0), "no time: red whatever the options");
	}

	CHECK(face_status(pix, pal, 87, 0, 0) == 4, "4 colours");
	check_map("status 87 %", pix, s87);
	CHECK(rgb(pal[1], 255, 255, 255) && rgb(pal[2], 0, 255, 0), "status palette green");
	face_status(pix, pal, 100, 1, 1);
	check_map("status 100 % charging", pix, s100);
	CHECK(rgb(pal[2], 255, 200, 0), "charger plugged: yellow");
	face_status(pix, pal, 5, 0, 0);
	check_map("status 5 %", pix, s5);
	CHECK(rgb(pal[2], 255, 0, 0), "below 20 %%: red");
	face_status(pix, pal, 101, 0, 0);
	check_map("status unknown", pix, sunk);
}

/* plan 16 D8: every digit of the five fonts, as pictures of 01:23, 45:67 and 89:90 (the
 * drawing does not validate the time), against hand checked pixel maps: two glyphs per band,
 * the pair centred (the right digit at x = 9, the left at x = 7 - width), seconds bar empty */
static void test_fonts(void)
{
	static const char *const cla_0123[16] = {
		"...HHH.....H....",
		"..H...H...HH....",
		"..H...H....H....",
		"..H...H....H....",
		"..H...H....H....",
		"..H...H....H....",
		"...HHH....HHH...",
		"................",
		"...MMM...MMMMM..",
		"..M...M.....M...",
		"......M....M....",
		".....M......M...",
		"....M........M..",
		"...M.....M...M..",
		"..MMMMM...MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const cla_4567[16] = {
		".....H...HHHHH..",
		"....HH...H......",
		"...H.H...HHHH...",
		"..H..H.......H..",
		"..HHHHH......H..",
		".....H...H...H..",
		".....H....HHH...",
		"................",
		"....MM...MMMMM..",
		"...M.........M..",
		"..M.........M...",
		"..MMMM.....M....",
		"..M...M...M.....",
		"..M...M...M.....",
		"...MMM....M.....",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const cla_8990[16] = {
		"...HHH....HHH...",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"...HHH....HHHH..",
		"..H...H......H..",
		"..H...H.....H...",
		"...HHH....HH....",
		"................",
		"...MMM....MMM...",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"...MMMM..M...M..",
		"......M..M...M..",
		".....M...M...M..",
		"...MM.....MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const bol_0123[16] = {
		"..HHHH.....HH...",
		".HH..HH...HHH...",
		".HH..HH....HH...",
		".HH..HH....HH...",
		".HH..HH....HH...",
		".HH..HH....HH...",
		"..HHHH...HHHHHH.",
		"................",
		"..MMMM....MMMM..",
		".MM..MM..MM..MM.",
		".....MM......MM.",
		"....MM.....MMM..",
		"...MM........MM.",
		"..MM.....MM..MM.",
		".MMMMMM...MMMM..",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const bol_4567[16] = {
		"....HH...HHHHHH.",
		"...HHH...HH.....",
		"..HHHH...HHHHH..",
		".HH.HH.......HH.",
		".HHHHHH......HH.",
		"....HH...HH..HH.",
		"....HH....HHHH..",
		"................",
		"...MMM...MMMMMM.",
		"..MM.........MM.",
		".MM.........MM..",
		".MMMMM.....MM...",
		".MM..MM....MM...",
		".MM..MM....MM...",
		"..MMMM.....MM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const bol_8990[16] = {
		"..HHHH....HHHH..",
		".HH..HH..HH..HH.",
		".HH..HH..HH..HH.",
		"..HHHH....HHHHH.",
		".HH..HH......HH.",
		".HH..HH.....HH..",
		"..HHHH....HHH...",
		"................",
		"..MMMM....MMMM..",
		".MM..MM..MM..MM.",
		".MM..MM..MM..MM.",
		"..MMMMM..MM..MM.",
		".....MM..MM..MM.",
		"....MM...MM..MM.",
		"..MMM.....MMMM..",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const sli_0123[16] = {
		"....HH.....H....",
		"...H..H...HH....",
		"...H..H....H....",
		"...H..H....H....",
		"...H..H....H....",
		"...H..H....H....",
		"....HH....HHH...",
		"................",
		"....MM...MMM....",
		"...M..M.....M...",
		"......M.....M...",
		".....M....MM....",
		"....M.......M...",
		"...M........M...",
		"...MMMM..MMM....",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const sli_4567[16] = {
		"......H..HHHH...",
		".....HH..H......",
		"....H.H..HHH....",
		"...H..H.....H...",
		"...HHHH.....H...",
		"......H..H..H...",
		"......H...HH....",
		"................",
		"....MM...MMMM...",
		"...M........M...",
		"...MMM.....M....",
		"...M..M....M....",
		"...M..M...M.....",
		"...M..M...M.....",
		"....MM....M.....",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const sli_8990[16] = {
		"....HH....HH....",
		"...H..H..H..H...",
		"...H..H..H..H...",
		"....HH....HHH...",
		"...H..H.....H...",
		"...H..H.....H...",
		"....HH....HH....",
		"................",
		"....MM....MM....",
		"...M..M..M..M...",
		"...M..M..M..M...",
		"....MMM..M..M...",
		"......M..M..M...",
		"......M..M..M...",
		"....MM....MM....",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const rou_0123[16] = {
		"...HHH.....H....",
		"..H...H...HH....",
		"..H...H..H.H....",
		"..H...H....H....",
		"..H...H....H....",
		"..H...H....H....",
		"...HHH....HHH...",
		"................",
		"...MMM....MMM...",
		"..M...M..M...M..",
		"......M......M..",
		"....MM.....MM...",
		"...M.........M..",
		"..M......M...M..",
		"..MMMMM...MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const rou_4567[16] = {
		"....HH...HHHH...",
		"...H.H...H......",
		"..H..H...HHHH...",
		"..H..H.......H..",
		"..HHHHH......H..",
		".....H...H...H..",
		".....H....HHH...",
		"................",
		"...MMM...MMMM...",
		"..M..........M..",
		"..M.........M...",
		"..MMMM......M...",
		"..M...M....M....",
		"..M...M....M....",
		"...MMM.....M....",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const rou_8990[16] = {
		"...HHH....HHH...",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"...HHH....HHHH..",
		"..H...H......H..",
		"..H...H......H..",
		"...HHH....HHH...",
		"................",
		"...MMM....MMM...",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"...MMMM..M...M..",
		"......M..M...M..",
		"......M..M...M..",
		"...MMM....MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const seg_0123[16] = {
		"...HHH..........",
		"..H...H......H..",
		"..H...H......H..",
		"................",
		"..H...H......H..",
		"..H...H......H..",
		"...HHH..........",
		"................",
		"...MMM....MMM...",
		"......M......M..",
		"......M......M..",
		"...MMM....MMM...",
		"..M..........M..",
		"..M..........M..",
		"...MMM....MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const seg_4567[16] = {
		"..........HHH...",
		"..H...H..H......",
		"..H...H..H......",
		"...HHH....HHH...",
		"......H......H..",
		"......H......H..",
		"..........HHH...",
		"................",
		"...MMM....MMM...",
		"..M..........M..",
		"..M..........M..",
		"...MMM..........",
		"..M...M......M..",
		"..M...M......M..",
		"...MMM..........",
		"SSSSSSSSSSSSSSSS",
	};
	static const char *const seg_8990[16] = {
		"...HHH....HHH...",
		"..H...H..H...H..",
		"..H...H..H...H..",
		"...HHH....HHH...",
		"..H...H......H..",
		"..H...H......H..",
		"...HHH....HHH...",
		"................",
		"...MMM....MMM...",
		"..M...M..M...M..",
		"..M...M..M...M..",
		"...MMM..........",
		"......M..M...M..",
		"......M..M...M..",
		"...MMM....MMM...",
		"SSSSSSSSSSSSSSSS",
	};
	static const struct { const char *name; const char *const *maps[3]; } fonts[5] = {
		{ "classic", { cla_0123, cla_4567, cla_8990 } },
		{ "bold", { bol_0123, bol_4567, bol_8990 } },
		{ "slim", { sli_0123, sli_4567, sli_8990 } },
		{ "rounded", { rou_0123, rou_4567, rou_8990 } },
		{ "segment", { seg_0123, seg_4567, seg_8990 } },
	};
	static const uint8_t hm[3][2] = { { 1, 23 }, { 45, 67 }, { 89, 90 } };
	uint8_t pix[256], pal[FACE_COLOURS][3];
	uint32_t f, i, y, x, bad;
	struct caltime t = { 2026, 11, 10, 0, 0, 0, 2 };
	char what[48];

	CHECK(FACE_FONTS == 5, "five fonts");
	for (f = 0; f < FACE_FONTS; f++) {
		CHECK(!strcmp(face_font_name(f), fonts[f].name), "font %u is named %s", f, fonts[f].name);
		for (i = 0; i < 3; i++) {
			t.hour = hm[i][0];
			t.min = hm[i][1];
			CHECK(face_clock_opts(pix, pal, &t, 59, 0, 0, 0, f) == 4, "4 colours");
			snprintf(what, sizeof(what), "font %u (%s) %02u:%02u", f, fonts[f].name,
				 hm[i][0], hm[i][1]);
			/* the bar (y 15) is full at 59 s: check the bands only */
			check_map(what, pix, (const char *const *)fonts[f].maps[i]);
			for (x = 0, bad = 0; x < 16; x++)
				bad += pix[15 * 16 + x] != 3;
			CHECK(bad == 0, "%s: seconds bar full at 59 s", what);
		}
	}
	CHECK(!strcmp(face_font_name(FACE_FONTS), "classic"), "font out of range: classic");
	/* font 0 is the plain clock; a font out of range draws font 0 */
	t.hour = 12;
	t.min = 34;
	face_clock_opts(pix, pal, &t, 7, 0, 0, 0, 0);
	{
		uint8_t pix2[256], pal2[FACE_COLOURS][3];

		face_clock(pix2, pal2, &t, 7);
		CHECK(!memcmp(pix, pix2, 256), "font 0: the plain clock");
		face_clock_opts(pix, pal, &t, 7, 0, 0, 0, FACE_FONTS);
		CHECK(!memcmp(pix, pix2, 256), "font out of range: font 0");
	}
	/* no time: the dashes of every font, a row 3 and a row 11 line, centred as the digits
	 * (leftmost + rightmost pixel = 15), red */
	for (f = 0; f < FACE_FONTS; f++) {
		static const uint8_t dash_w[FACE_FONTS] = { 5, 6, 4, 3, 3 };
		uint32_t n = 0, lo = 99, hi = 0;

		face_clock_opts(pix, pal, 0, 0, 0, 0, 0, f);
		for (y = 0; y < 15; y++)
			for (x = 0; x < 16; x++)
				if (pix[y * 16 + x] == 1 || pix[y * 16 + x] == 2) {
					n++;
					bad = y != 3 && y != 11;
					CHECK(!bad, "font %u: dash pixel in row %u", f, y);
					lo = x < lo ? x : lo;
					hi = x > hi ? x : hi;
				}
		CHECK(n == 4U * dash_w[f] && lo + hi == 15, "font %u: dashes %u pixels, x %u..%u", f, n, lo, hi);
		CHECK(rgb(pal[1], 255, 0, 0) && rgb(pal[2], 255, 0, 0), "font %u: no time is red", f);
	}
}

/* plan 16 D2: the hour and minute colours */
static void test_colours(void)
{
	static const uint8_t cyan[3] = { 0, 255, 255 }, pink[3] = { 255, 0, 200 };
	uint8_t pix[256], pal[FACE_COLOURS][3];
	struct caltime t = { 2026, 11, 10, 14, 34, 29, 2 };
	uint8_t p2[256], pl2[FACE_COLOURS][3];

	/* defaults of the settings: hour auto (NULL), minute white */
	CHECK(face_clock_opts(pix, pal, &t, 29, 0, 0, settings_preset_rgb(1), 0) == 4, "4 colours");
	CHECK(rgb(pal[1], 255, 200, 0) && rgb(pal[2], 255, 255, 255) && rgb(pal[3], 0, 64, 255),
	      "hour auto (14 h = 2: amber), minute white, bar blue");
	/* minute auto: the colour of the hour */
	face_clock_opts(pix, pal, &t, 29, 0, 0, 0, 0);
	CHECK(rgb(pal[1], 255, 200, 0) && rgb(pal[2], 255, 200, 0), "hour auto, minute auto: both by the hour");
	/* a fixed hour colour, the minute white / fixed / auto */
	face_clock_opts(pix, pal, &t, 29, 0, cyan, settings_preset_rgb(1), 0);
	CHECK(rgb(pal[1], 0, 255, 255) && rgb(pal[2], 255, 255, 255), "hour cyan, minute white");
	face_clock_opts(pix, pal, &t, 29, 0, cyan, pink, 0);
	CHECK(rgb(pal[1], 0, 255, 255) && rgb(pal[2], 255, 0, 200) && rgb(pal[3], 0, 64, 255),
	      "hour cyan, minute pink, bar still blue");
	face_clock_opts(pix, pal, &t, 29, 0, cyan, 0, 0);
	CHECK(rgb(pal[1], 0, 255, 255) && rgb(pal[2], 0, 255, 255), "hour cyan, minute auto: cyan");
	/* the picture itself does not depend on the colours */
	face_clock_opts(p2, pl2, &t, 29, 0, 0, settings_preset_rgb(1), 0);
	CHECK(!memcmp(pix, p2, 256), "the colours change the palette only");
	/* the hour colour follows the hour modulo 12 */
	t.hour = 2;
	face_clock_opts(pix, pal, &t, 29, 0, 0, 0, 0);
	CHECK(rgb(pal[1], 255, 200, 0), "2 h: the same as 14 h");
	/* 12 h mode: 00:34 shows 12, its colour is that of hour 0 (12 modulo 12) */
	t.hour = 0;
	face_clock_opts(pix, pal, &t, 29, 1, 0, 0, 0);
	CHECK(rgb(pal[1], 255, 64, 0), "00 h shown as 12: the colour of hour 0");
	/* no time: red whatever the colours */
	face_clock_opts(pix, pal, 0, 59, 0, cyan, pink, 3);
	CHECK(rgb(pal[1], 255, 0, 0) && rgb(pal[2], 255, 0, 0), "no time: red whatever the colours");
	/* the volume overlay: the bar in the hour colour */
	t.hour = 14;
	face_volume(pix, pal, 50, &t, 0);
	CHECK(rgb(pal[2], 255, 200, 0), "volume bar: hour colour by the hour");
	face_volume(pix, pal, 50, &t, cyan);
	CHECK(rgb(pal[2], 0, 255, 255), "volume bar: a fixed hour colour");
	face_volume(pix, pal, 50, 0, 0);
	CHECK(rgb(pal[2], 255, 255, 255), "volume bar without time: white");
}

int main(void)
{
	test_caltime();
	test_cmdline();
	test_face();
	test_fonts();
	test_colours();
	printf("clock tests: %d checks, %d failed (caltime, command lines, clock face)\n",
	       checks, failures);
	return failures ? 1 : 0;
}
