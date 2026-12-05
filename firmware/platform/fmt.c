/*
 * fmt.c: small printf style formatter for the log (no floating point).
 *
 * Supported: %d %i %u %x %X %p %s %c %%, flags '-' (left align) and '0'
 * (zero pad, numbers only), a decimal width, length modifiers l and ll.
 * %p prints 0x and the pointer zero padded to its full width. A NULL %s
 * prints (null). Output that does not fit is cut; the buffer is always
 * NUL terminated. Pure code: compiled for the host by test/host_units.c.
 */
#include "platform.h"

struct out {
	char *buf;
	uint32_t size;
	uint32_t n;
};

static void put(struct out *o, char c)
{
	if (o->n + 1 < o->size)
		o->buf[o->n++] = c;
}

static void pad(struct out *o, char c, int count)
{
	while (count-- > 0)
		put(o, c);
}

/* Digits of v in base 10 or 16, least significant first. */
static int digits(char *d, unsigned long long v, unsigned base, int upper)
{
	const char *hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	int n = 0;

	do {
		d[n++] = hex[v % base];
		v /= base;
	} while (v);
	return n;
}

static void put_number(struct out *o, unsigned long long v, int neg,
		       unsigned base, int upper, int width, int left, int zero,
		       const char *prefix)
{
	char d[24];
	int n = digits(d, v, base, upper);
	int plen = 0, len;

	while (prefix && prefix[plen])
		plen++;
	len = n + plen + (neg ? 1 : 0);
	if (!left && !zero)
		pad(o, ' ', width - len);
	if (neg)
		put(o, '-');
	while (prefix && *prefix)
		put(o, *prefix++);
	if (!left && zero)
		pad(o, '0', width - len);
	while (n)
		put(o, d[--n]);
	if (left)
		pad(o, ' ', width - len);
}

int fmt_vsnprintf(char *buf, uint32_t size, const char *fmt, va_list ap)
{
	struct out o = { buf, size, 0 };
	const char *s;
	int width, left, zero, lng, len;
	unsigned long long u;
	long long sv;

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&o, *fmt);
			continue;
		}
		fmt++;
		left = zero = 0;
		for (;; fmt++) {
			if (*fmt == '-')
				left = 1;
			else if (*fmt == '0')
				zero = 1;
			else
				break;
		}
		width = 0;
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		lng = 0;
		while (*fmt == 'l') {
			lng++;
			fmt++;
		}
		switch (*fmt) {
		case 'd':
		case 'i':
			if (lng >= 2)
				sv = va_arg(ap, long long);
			else if (lng == 1)
				sv = va_arg(ap, long);
			else
				sv = va_arg(ap, int);
			u = sv < 0 ? 0ULL - (unsigned long long)sv : (unsigned long long)sv;
			put_number(&o, u, sv < 0, 10, 0, width, left, zero, 0);
			break;
		case 'u':
		case 'x':
		case 'X':
			if (lng >= 2)
				u = va_arg(ap, unsigned long long);
			else if (lng == 1)
				u = va_arg(ap, unsigned long);
			else
				u = va_arg(ap, unsigned int);
			put_number(&o, u, 0, *fmt == 'u' ? 10 : 16, *fmt == 'X',
				   width, left, zero, 0);
			break;
		case 'p':
			u = (unsigned long long)(__UINTPTR_TYPE__)va_arg(ap, void *);
			put_number(&o, u, 0, 16, 0, 2 + 2 * (int)sizeof(void *),
				   0, 1, "0x");
			break;
		case 'c':
			if (!left)
				pad(&o, ' ', width - 1);
			put(&o, (char)va_arg(ap, int));
			if (left)
				pad(&o, ' ', width - 1);
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			for (len = 0; s[len]; len++)
				;
			if (!left)
				pad(&o, ' ', width - len);
			while (*s)
				put(&o, *s++);
			if (left)
				pad(&o, ' ', width - len);
			break;
		case '%':
			put(&o, '%');
			break;
		case 0:
			fmt--;		/* lone % at the end */
			break;
		default:		/* unknown: print it as written */
			put(&o, '%');
			put(&o, *fmt);
			break;
		}
	}
	if (size)
		buf[o.n] = 0;
	return (int)o.n;
}

int fmt_snprintf(char *buf, uint32_t size, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = fmt_vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}
