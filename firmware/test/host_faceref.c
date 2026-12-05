/*
 * host_faceref.c: reference frames of app/clockface.c face_draw for the Android app's port
 * (app/android/.../FaceRender.kt). One line per case: the inputs, then the palette (n entries
 * of 6 hex digits) and the 256 palette indices (one hex digit each, y * 16 + x). The output is
 * committed as app/android/app/src/test/resources/faces-ref.txt; check.sh compares it, so a
 * change of a face needs that file regenerated (and the app's port updated).
 * Usage: host_faceref > faces-ref.txt
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app.h"

struct when {
	uint16_t year;
	uint8_t month, day, hour, min, sec;
};

static const struct when times[] = {
	{ 2026, 1, 1, 0, 0, 0 },
	{ 2026, 2, 3, 1, 7, 8 },
	{ 2026, 3, 15, 9, 5, 22 },
	{ 2026, 10, 4, 12, 30, 37 },
	{ 2026, 11, 20, 13, 59, 52 },
	{ 2027, 12, 6, 17, 42, 59 },
	{ 2028, 2, 29, 23, 15, 45 },
};
#define NTIMES (sizeof times / sizeof times[0])

static void emit(uint32_t face, uint32_t font, uint32_t h12, int32_t hc, int32_t mc,
		 const struct caltime *t, uint32_t sec)
{
	uint8_t pix[256], pal[FACE_MAXCOL][3], h[3], m[3];
	uint32_t n, i;

	memset(pal, 0, sizeof pal);
	h[0] = (uint8_t)(hc >> 16), h[1] = (uint8_t)(hc >> 8), h[2] = (uint8_t)hc;
	m[0] = (uint8_t)(mc >> 16), m[1] = (uint8_t)(mc >> 8), m[2] = (uint8_t)mc;
	n = face_draw(pix, pal, face, t, sec, h12, hc < 0 ? 0 : h, mc < 0 ? 0 : m, font);
	printf("face=%u font=%u h12=%u hc=", face, font, h12);
	if (hc < 0)
		printf("auto");
	else
		printf("%06X", hc);
	printf(" mc=");
	if (mc < 0)
		printf("auto");
	else
		printf("%06X", mc);
	if (t)
		printf(" t=%04u-%02u-%02u/%u/%02u:%02u:%02u", t->year, t->month, t->day, t->wday,
		       t->hour, t->min, t->sec);
	else
		printf(" t=none");
	printf(" sec=%u n=%u pal=", sec, n);
	for (i = 0; i < n; i++)
		printf("%s%02X%02X%02X", i ? "," : "", pal[i][0], pal[i][1], pal[i][2]);
	printf(" pix=");
	for (i = 0; i < 256; i++)
		printf("%X", pix[i]);
	printf("\n");
}

int main(void)
{
	static const int32_t hcs[3] = { -1, 0x3366FF, 0x10E040 };
	static const int32_t mcs[3] = { -1, -1, 0xFF8000 };
	struct caltime t;
	uint32_t face, font, h12, c, k;

	for (k = 0; k < NTIMES; k++) {
		t.year = times[k].year;
		t.month = times[k].month;
		t.day = times[k].day;
		t.hour = times[k].hour;
		t.min = times[k].min;
		t.sec = times[k].sec;
		t.wday = (uint8_t)cal_weekday(&t);
		for (face = 0; face <= 6; face++)
			for (h12 = 0; h12 < 2; h12++)
				for (c = 0; c < 3; c++)
					emit(face, 0, h12, hcs[c], mcs[c], &t, t.sec);
		for (face = 0; face < 2; face++)
			for (font = 1; font < FACE_FONTS; font++)
				emit(face, font, 0, -1, -1, &t, t.sec);
	}
	for (face = 0; face <= 6; face++)
		emit(face, 0, 0, -1, -1, 0, 17);
	return 0;
}
