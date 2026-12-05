package local.timebox.app

import java.time.LocalDate
import java.time.LocalDateTime
import kotlin.math.pow

/** A time as the firmware's struct caltime: [wday] 0 = Sunday. */
data class CalTime(val year: Int, val month: Int, val day: Int, val wday: Int, val hour: Int, val min: Int, val sec: Int) {
    companion object {
        fun of(t: LocalDateTime) =
            CalTime(t.year, t.monthValue, t.dayOfMonth, t.dayOfWeek.value % 7, t.hour, t.minute, t.second)
    }
}

/** One picture: [pix] holds 256 palette indices (y * 16 + x), [pal] the colours 0xRRGGBB (n entries). */
class FaceFrame(val pix: ByteArray, val pal: IntArray)

/**
 * A line by line port of the firmware's face_draw (firmware/app/clockface.c), integer arithmetic included.
 * firmware/test/host_faceref.c writes the reference frames the unit test compares against.
 */
object FaceRender {
    const val FACES = 6
    const val FACE_FONTS = 5
    const val FACE_COLOURS = 4
    const val ALARM_PIXEL = 7 * 16
    const val BT_PIXEL = 7 * 16 + 15

    private const val F_BLACK = 0
    private const val F_A = 1
    private const val F_B = 2
    private const val F_C = 3

    private const val HOUR_Y = 0
    private const val MIN_Y = 8
    private const val DIGIT_X1 = 9 // the right digit; the left at DIGIT_X1 - 2 - width
    private const val BAR_Y = 15
    private const val DASH = 10

    /** Per font the width, then 11 glyphs (0..9 and 10 = '-') of 7 rows, top first, bit (width - 1) = left column. */
    private class Font(val width: Int, val glyph: Array<IntArray>)

    private val fonts = arrayOf(
        Font(5, arrayOf(
            intArrayOf(0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
            intArrayOf(0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),
            intArrayOf(0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F),
            intArrayOf(0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E),
            intArrayOf(0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02),
            intArrayOf(0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
            intArrayOf(0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E),
            intArrayOf(0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),
            intArrayOf(0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E),
            intArrayOf(0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C),
            intArrayOf(0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00))),
        Font(6, arrayOf(
            intArrayOf(0x1E, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E),
            intArrayOf(0x0C, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F),
            intArrayOf(0x1E, 0x33, 0x03, 0x06, 0x0C, 0x18, 0x3F),
            intArrayOf(0x1E, 0x33, 0x03, 0x0E, 0x03, 0x33, 0x1E),
            intArrayOf(0x06, 0x0E, 0x1E, 0x36, 0x3F, 0x06, 0x06),
            intArrayOf(0x3F, 0x30, 0x3E, 0x03, 0x03, 0x33, 0x1E),
            intArrayOf(0x0E, 0x18, 0x30, 0x3E, 0x33, 0x33, 0x1E),
            intArrayOf(0x3F, 0x03, 0x06, 0x0C, 0x0C, 0x0C, 0x0C),
            intArrayOf(0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E),
            intArrayOf(0x1E, 0x33, 0x33, 0x1F, 0x03, 0x06, 0x1C),
            intArrayOf(0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00))),
        Font(4, arrayOf(
            intArrayOf(0x6, 0x9, 0x9, 0x9, 0x9, 0x9, 0x6),
            intArrayOf(0x2, 0x6, 0x2, 0x2, 0x2, 0x2, 0x7),
            intArrayOf(0x6, 0x9, 0x1, 0x2, 0x4, 0x8, 0xF),
            intArrayOf(0xE, 0x1, 0x1, 0x6, 0x1, 0x1, 0xE),
            intArrayOf(0x1, 0x3, 0x5, 0x9, 0xF, 0x1, 0x1),
            intArrayOf(0xF, 0x8, 0xE, 0x1, 0x1, 0x9, 0x6),
            intArrayOf(0x6, 0x8, 0xE, 0x9, 0x9, 0x9, 0x6),
            intArrayOf(0xF, 0x1, 0x2, 0x2, 0x4, 0x4, 0x4),
            intArrayOf(0x6, 0x9, 0x9, 0x6, 0x9, 0x9, 0x6),
            intArrayOf(0x6, 0x9, 0x9, 0x7, 0x1, 0x1, 0x6),
            intArrayOf(0x0, 0x0, 0x0, 0xF, 0x0, 0x0, 0x0))),
        Font(5, arrayOf(
            intArrayOf(0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
            intArrayOf(0x04, 0x0C, 0x14, 0x04, 0x04, 0x04, 0x0E),
            intArrayOf(0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F),
            intArrayOf(0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E),
            intArrayOf(0x06, 0x0A, 0x12, 0x12, 0x1F, 0x02, 0x02),
            intArrayOf(0x1E, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
            intArrayOf(0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E),
            intArrayOf(0x1E, 0x01, 0x02, 0x02, 0x04, 0x04, 0x04),
            intArrayOf(0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E),
            intArrayOf(0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E),
            intArrayOf(0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00))),
        Font(5, arrayOf(
            intArrayOf(0x0E, 0x11, 0x11, 0x00, 0x11, 0x11, 0x0E),
            intArrayOf(0x00, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00),
            intArrayOf(0x0E, 0x01, 0x01, 0x0E, 0x10, 0x10, 0x0E),
            intArrayOf(0x0E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x0E),
            intArrayOf(0x00, 0x11, 0x11, 0x0E, 0x01, 0x01, 0x00),
            intArrayOf(0x0E, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x0E),
            intArrayOf(0x0E, 0x10, 0x10, 0x0E, 0x11, 0x11, 0x0E),
            intArrayOf(0x0E, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00),
            intArrayOf(0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E),
            intArrayOf(0x0E, 0x11, 0x11, 0x0E, 0x01, 0x01, 0x0E),
            intArrayOf(0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00))),
    )

    /** 3x5, bit 2 = left column (the C also has 10 = '-' and 11 = '%'). */
    private val font3x5 = arrayOf(
        intArrayOf(7, 5, 5, 5, 7), intArrayOf(2, 6, 2, 2, 7), intArrayOf(7, 1, 7, 4, 7),
        intArrayOf(7, 1, 7, 1, 7), intArrayOf(5, 5, 7, 1, 1), intArrayOf(7, 4, 7, 1, 7),
        intArrayOf(7, 4, 7, 5, 7), intArrayOf(7, 1, 1, 1, 1), intArrayOf(7, 5, 7, 5, 7),
        intArrayOf(7, 5, 7, 1, 7), intArrayOf(0, 0, 7, 0, 0), intArrayOf(5, 1, 2, 4, 5),
    )

    private val hourRgb = intArrayOf(
        0xFF4000, 0xFF8000, 0xFFC800, 0xA0FF00, 0x00FF40, 0x00FFC8,
        0x00A0FF, 0x4040FF, 0xA000FF, 0xFF00C8, 0xFF0060, 0xFF2020,
    )

    private const val BLACK = 0x000000
    private const val WHITE = 0xFFFFFF
    private const val RED = 0xFF0000
    private const val BLUE = 0x0040FF
    private const val GREY = 0x282828

    /** sin of 0..90 degrees x 255 */
    private val sinTab = intArrayOf(
        0, 4, 9, 13, 18, 22, 27, 31, 35, 40, 44, 49, 53,
        57, 62, 66, 70, 75, 79, 83, 87, 91, 96, 100, 104, 108,
        112, 116, 120, 124, 127, 131, 135, 139, 143, 146, 150, 153, 157,
        160, 164, 167, 171, 174, 177, 180, 183, 186, 190, 192, 195, 198,
        201, 204, 206, 209, 211, 214, 216, 219, 221, 223, 225, 227, 229,
        231, 233, 235, 236, 238, 240, 241, 243, 244, 245, 246, 247, 248,
        249, 250, 251, 252, 253, 253, 254, 254, 254, 255, 255, 255, 255,
    )

    /** The picture of face [face] (the firmware's face_draw); [t] null: no valid time. */
    fun draw(
        face: Int, t: CalTime?, sec: Int, hour12: Boolean = false, hrgb: Int? = null, mrgb: Int? = null, font: Int = 0,
    ): FaceFrame {
        val pix = ByteArray(256)
        val pal = IntArray(16)
        var time: CalTime = t ?: return frame(pix, pal, clockOpts(pix, pal, null, sec, hour12, hrgb, mrgb, font))
        if (face == 0 || face >= FACES || face < 0) return frame(pix, pal, clockOpts(pix, pal, t, sec, hour12, hrgb, mrgb, font))
        if (hour12) time = time.copy(hour = if (t.hour % 12 != 0) t.hour % 12 else 12)
        val n = when (face) {
            1 -> drawClock(pix, pal, time, sec, hrgb, mrgb, font, false).also { pix[borderPixel(sec)] = F_C.toByte() }
            2 -> drawDate(pix, pal, time, hrgb, mrgb)
            3 -> drawAnalog(pix, pal, time, sec, hrgb, mrgb)
            4 -> drawBinary(pix, pal, time, sec, hrgb, mrgb)
            else -> drawNight(pix, pal, time)
        }
        return frame(pix, pal, n)
    }

    /** The two status dots clock.c lays over a face (palette index 3): alarm armed at (0,7), Bluetooth link at (15,7). */
    fun withDots(f: FaceFrame, alarm: Boolean, bluetooth: Boolean): FaceFrame {
        val pix = f.pix.copyOf()
        if (bluetooth) pix[BT_PIXEL] = (FACE_COLOURS - 1).toByte()
        if (alarm) pix[ALARM_PIXEL] = (FACE_COLOURS - 1).toByte()
        return FaceFrame(pix, f.pal)
    }

    /** The firmware's alarm_armed(): any alarm on that the holiday (from, today and to inclusive) does not cover. */
    fun alarmArmed(alarms: Collection<AlarmState>, holiday: HolidayState?, today: LocalDate): Boolean =
        alarms.any { a ->
            a.on && !(holiday != null && !holiday.off && holiday.from!! <= today && today <= holiday.to!! &&
                a.n in 1..Protocol.ALARMS_MAX && (holiday.alarms shr (a.n - 1)) and 1 == 1)
        }

    private fun frame(pix: ByteArray, pal: IntArray, n: Int) = FaceFrame(pix, pal.copyOf(n))

    private fun rgb(c: Int, shift: Int) = c shr shift and 0xFF

    private fun putPair(pix: ByteArray, y0: Int, f: Font, g0: Int, g1: Int, c: Int) {
        val x = intArrayOf(DIGIT_X1 - 2 - f.width, DIGIT_X1)
        val g = intArrayOf(g0, g1)
        for (p in 0 until 2) for (r in 0 until 7) for (k in 0 until f.width)
            if (f.glyph[g[p]][r] shr (f.width - 1 - k) and 1 != 0) pix[(y0 + r) * 16 + x[p] + k] = c.toByte()
    }

    private fun put3x5(pix: ByteArray, x0: Int, y0: Int, g: Int, c: Int) {
        for (r in 0 until 5) for (k in 0 until 3)
            if (font3x5[g][r] shr (2 - k) and 1 != 0) pix[(y0 + r) * 16 + x0 + k] = c.toByte()
    }

    private fun drawClock(
        pix: ByteArray, pal: IntArray, t: CalTime?, sec: Int, hrgb: Int?, mrgb: Int?, font: Int, bar: Boolean,
    ): Int {
        val f = fonts[if (font in 0 until FACE_FONTS) font else 0]
        pix.fill(F_BLACK.toByte())
        pal[F_BLACK] = BLACK
        pal[F_A] = if (t == null) RED else hrgb ?: hourRgb[t.hour % 12]
        pal[F_B] = if (t == null) RED else mrgb ?: pal[F_A]
        pal[F_C] = BLUE
        putPair(pix, HOUR_Y, f, if (t != null) t.hour / 10 else DASH, if (t != null) t.hour % 10 else DASH, F_A)
        putPair(pix, MIN_Y, f, if (t != null) t.min / 10 else DASH, if (t != null) t.min % 10 else DASH, F_B)
        val n = if (bar) (sec % 60 + 1) * 16 / 60 else 0
        for (i in 0 until n) pix[BAR_Y * 16 + i] = F_C.toByte()
        return FACE_COLOURS
    }

    private fun clockOpts(
        pix: ByteArray, pal: IntArray, t: CalTime?, sec: Int, hour12: Boolean, hrgb: Int?, mrgb: Int?, font: Int,
    ): Int {
        var time = t
        if (t != null && hour12) time = t.copy(hour = if (t.hour % 12 != 0) t.hour % 12 else 12)
        return drawClock(pix, pal, time, sec, hrgb, mrgb, font, true)
    }

    /** The pixel index of the border (60 of them) for a second, clockwise from the top middle (8, 0). */
    private fun borderPixel(second: Int): Int {
        val s = second % 60
        return when {
            s < 8 -> s + 8 // y 0, x 8..15
            s < 23 -> (s - 7) * 16 + 15 // x 15, y 1..15
            s < 38 -> 15 * 16 + 14 - (s - 23) // y 15, x 14..0
            s < 53 -> (14 - (s - 38)) * 16 // x 0, y 14..0
            else -> s - 52 // y 0, x 1..7
        }
    }

    private fun dimRgb(src: Int, k: Int): Int =
        (rgb(src, 16) * k / 256 shl 16) or (rgb(src, 8) * k / 256 shl 8) or (rgb(src, 0) * k / 256)

    private fun faceColours(pal: IntArray, t: CalTime, hrgb: Int?, mrgb: Int?) {
        pal[F_BLACK] = BLACK
        pal[F_A] = hrgb ?: hourRgb[t.hour % 12]
        pal[F_B] = mrgb ?: pal[F_A]
        pal[F_C] = BLUE
    }

    private fun putTwo(pix: ByteArray, x0: Int, y0: Int, v: Int, c: Int) {
        put3x5(pix, x0, y0, v / 10, c)
        put3x5(pix, x0 + 4, y0, v % 10, c)
    }

    /** Face 2: x 0..6 and 8..14 (the colon or dot at 7). */
    private fun drawDate(pix: ByteArray, pal: IntArray, t: CalTime, hrgb: Int?, mrgb: Int?): Int {
        pix.fill(F_BLACK.toByte())
        faceColours(pal, t, hrgb, mrgb)
        pal[4] = dimRgb(pal[F_B], 160) // the date
        pal[5] = dimRgb(pal[F_B], 24) // the weekdays that are not today
        putTwo(pix, 0, 2, t.hour, F_A)
        putTwo(pix, 8, 2, t.min, F_B)
        pix[3 * 16 + 7] = F_B.toByte()
        pix[5 * 16 + 7] = F_B.toByte()
        putTwo(pix, 0, 8, t.day, 4)
        putTwo(pix, 8, 8, t.month, 4)
        pix[12 * 16 + 7] = 4
        for (i in 0 until 7) pix[14 * 16 + 1 + 2 * i] = (if (i == (t.wday + 6) % 7) F_B else 5).toByte()
        return 6
    }

    /** The sine of a whole number of degrees x 255. */
    private fun sinDeg(deg: Int): Int {
        val d = deg % 360
        if (d <= 90) return sinTab[d]
        if (d <= 180) return sinTab[180 - d]
        return if (d <= 270) -sinTab[d - 180] else -sinTab[360 - d]
    }

    /** A dial 15 pixels wide, middle on (7, 7): the pixel q quarter pixels from the middle, deg degrees clockwise from 12. */
    private fun dialPixel(deg: Int, q: Int): Int {
        val x = 7 * 256 + q * 64 * sinDeg(deg) / 255
        val y = 7 * 256 - q * 64 * sinDeg(deg + 90) / 255
        return ((y + 128) shr 8) * 16 + ((x + 128) shr 8)
    }

    private fun drawHand(pix: ByteArray, deg: Int, len: Int, c: Int) {
        for (q in 2..len) pix[dialPixel(deg, q)] = c.toByte()
    }

    /** Face 3: marks, minute hand (6 pixels), hour hand on top (4 pixels), the middle, the seconds on the rim. */
    private fun drawAnalog(pix: ByteArray, pal: IntArray, t: CalTime, sec: Int, hrgb: Int?, mrgb: Int?): Int {
        pix.fill(F_BLACK.toByte())
        faceColours(pal, t, hrgb, mrgb)
        pal[4] = GREY
        pal[5] = 0x6E6E6E
        for (i in 0 until 12) pix[dialPixel(i * 30, 28)] = (if (i % 3 != 0) 4 else 5).toByte()
        drawHand(pix, t.min * 6 + sec / 10, 24, F_B)
        drawHand(pix, t.hour % 12 * 30 + t.min / 2, 16, F_A)
        pix[7 * 16 + 7] = F_A.toByte()
        pix[dialPixel(sec % 60 * 6, 28)] = F_C.toByte()
        return 6
    }

    /** Face 4: one BCD digit v of bits bits at column x. */
    private fun putBcd(pix: ByteArray, x: Int, v: Int, bits: Int, on: Int, off: Int) {
        for (b in 0 until bits) for (y in 0 until 2)
            pix[(2 + 3 * (3 - b) + y) * 16 + x] = (if (v shr b and 1 != 0) on else off).toByte()
    }

    private fun drawBinary(pix: ByteArray, pal: IntArray, t: CalTime, sec: Int, hrgb: Int?, mrgb: Int?): Int {
        pix.fill(F_BLACK.toByte())
        faceColours(pal, t, hrgb, mrgb)
        pal[4] = dimRgb(pal[F_A], 26)
        pal[5] = dimRgb(pal[F_B], 26)
        pal[6] = dimRgb(pal[F_C], 26)
        putBcd(pix, 1, t.hour / 10, 2, F_A, 4)
        putBcd(pix, 3, t.hour % 10, 4, F_A, 4)
        putBcd(pix, 6, t.min / 10, 3, F_B, 5)
        putBcd(pix, 8, t.min % 10, 4, F_B, 5)
        putBcd(pix, 11, sec / 10 % 6, 3, F_C, 6)
        putBcd(pix, 13, sec % 10, 4, F_C, 6)
        return 7
    }

    private fun drawNight(pix: ByteArray, pal: IntArray, t: CalTime): Int {
        pix.fill(F_BLACK.toByte())
        pal[F_BLACK] = BLACK
        for (i in 1 until FACE_COLOURS) pal[i] = 0x300000
        putPair(pix, HOUR_Y, fonts[0], t.hour / 10, t.hour % 10, F_A)
        putPair(pix, MIN_Y, fonts[0], t.min / 10, t.min % 10, F_B)
        return FACE_COLOURS
    }

    // ---- LED colour to phone colour

    /** The matrix board's 15 brightness curves (8 bit in, 16 bit drive out), one row per level 1..15. */
    private val curves: Array<IntArray> by lazy {
        val lines = FaceRender::class.java.getResourceAsStream("led_curves.csv")!!.bufferedReader().readLines()
            .drop(1).filter { it.isNotBlank() }
        Array(15) { c -> IntArray(256) { v -> lines[v].split(',')[c + 1].trim().toInt() } }
    }

    private val ledLut = arrayOfNulls<IntArray>(15)

    /** The phone's sRGB value (0..255) that looks like channel value [v] on the LEDs at brightness [level] (1..15). */
    fun ledChannel(v: Int, level: Int): Int {
        val l = level.coerceIn(1, 15) - 1
        val lut = ledLut[l] ?: IntArray(256).also { out ->
            val c = curves[l]
            for (i in 0..255) {
                val lin = if (c[255] == 0) 0.0 else c[i].toDouble() / c[255]
                val enc = if (lin < 0.0031308) 12.92 * lin else 1.055 * lin.pow(1 / 2.4) - 0.055
                out[i] = Math.round(enc * 255).toInt().coerceIn(0, 255)
            }
            ledLut[l] = out
        }
        return lut[v.coerceIn(0, 255)]
    }

    /** [ledChannel] on each channel of 0xRRGGBB. */
    fun ledRgb(c: Int, level: Int?): Int {
        val l = level ?: 15
        return (ledChannel(rgb(c, 16), l) shl 16) or (ledChannel(rgb(c, 8), l) shl 8) or ledChannel(rgb(c, 0), l)
    }
}
