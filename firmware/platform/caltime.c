/*
 * caltime.c: calendar time <-> seconds, pure code (no hardware), unit
 * tested on the host against the C library (test/host_clock.c).
 *
 * Time base of the firmware: seconds since 2000-01-01 00:00:00 local time
 * (no time zone, no daylight saving: the RTC holds what the host sent,
 * tools/tbx.py sends the host's local time). A uint32_t reaches 2136,
 * beyond the RTC's year field (7 bits from 2000: 2000..2127, rtc.c).
 * Gregorian leap years (divisible by 4, not by 100 unless by 400).
 * Weekday 0 = Sunday .. 6 = Saturday, as the vendor weekday routine
 * 0x22CD0E (2000-01-01 gives 6, a Saturday).
 */
#include "platform.h"

static const uint8_t mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

static uint32_t is_leap(uint32_t y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

uint32_t cal_days_in_month(uint32_t year, uint32_t month)
{
	if (month < 1 || month > 12)
		return 0;
	return mdays[month - 1] + (month == 2 && is_leap(year));
}

int cal_valid(const struct caltime *t)
{
	return t->year >= CAL_EPOCH_YEAR && t->year <= CAL_MAX_YEAR &&
	       t->month >= 1 && t->month <= 12 && t->day >= 1 &&
	       t->day <= cal_days_in_month(t->year, t->month) &&
	       t->hour < 24 && t->min < 60 && t->sec < 60;
}

uint32_t cal_to_seconds(const struct caltime *t)
{
	uint32_t days = 0, y, m;

	for (y = CAL_EPOCH_YEAR; y < t->year; y++)
		days += 365 + is_leap(y);
	for (m = 1; m < t->month; m++)
		days += cal_days_in_month(t->year, m);
	days += t->day - 1U;
	return days * 86400U + t->hour * 3600U + t->min * 60U + t->sec;
}

void cal_from_seconds(uint32_t s, struct caltime *t)
{
	uint32_t days = s / 86400U, rem = s % 86400U, y = CAL_EPOCH_YEAR, m = 1, n;

	t->hour = (uint8_t)(rem / 3600U);
	t->min = (uint8_t)(rem / 60U % 60U);
	t->sec = (uint8_t)(rem % 60U);
	t->wday = (uint8_t)((days + 6U) % 7U);	/* 2000-01-01 was a Saturday */
	for (;;) {
		n = 365 + is_leap(y);
		if (days < n)
			break;
		days -= n;
		y++;
	}
	for (;;) {
		n = cal_days_in_month(y, m);
		if (days < n)
			break;
		days -= n;
		m++;
	}
	t->year = (uint16_t)y;
	t->month = (uint8_t)m;
	t->day = (uint8_t)(days + 1);
}

uint32_t cal_weekday(const struct caltime *t)
{
	return (cal_to_seconds(t) / 86400U + 6U) % 7U;
}

/* exactly n decimal digits */
static const char *digits(const char *s, uint32_t n, uint32_t *v)
{
	uint32_t i;

	*v = 0;
	for (i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return 0;
		*v = *v * 10 + (uint32_t)(s[i] - '0');
	}
	return s + n;
}

int cal_parse(const char *s, struct caltime *t)
{
	static const char sep[6] = { '-', '-', ' ', ':', ':', 0 };
	static const uint8_t width[6] = { 4, 2, 2, 2, 2, 2 };
	uint32_t v[6], i;

	for (i = 0; i < 6; i++) {
		s = digits(s, width[i], &v[i]);
		if (!s || *s != sep[i])
			return -1;
		if (sep[i])
			s++;
	}
	t->year = (uint16_t)v[0];
	t->month = (uint8_t)v[1];
	t->day = (uint8_t)v[2];
	t->hour = (uint8_t)v[3];
	t->min = (uint8_t)v[4];
	t->sec = (uint8_t)v[5];
	if (!cal_valid(t))
		return -1;
	t->wday = (uint8_t)cal_weekday(t);
	return 0;
}

int cal_format(char *buf, uint32_t size, const struct caltime *t)
{
	return fmt_snprintf(buf, size, "%04u-%02u-%02u %02u:%02u:%02u",
			    (unsigned)t->year, (unsigned)t->month, (unsigned)t->day,
			    (unsigned)t->hour, (unsigned)t->min, (unsigned)t->sec);
}
