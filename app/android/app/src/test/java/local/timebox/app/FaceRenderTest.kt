package local.timebox.app

import java.time.LocalDate
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class FaceRenderTest {
    private fun hex(s: String): Int? = if (s == "auto") null else s.toInt(16)

    @Test
    fun matchesFirmwareReferenceFrames() {
        val lines = FaceRenderTest::class.java.getResourceAsStream("/faces-ref.txt")!!.bufferedReader().readLines()
            .filter { it.isNotBlank() }
        assertTrue("reference cases: ${lines.size}", lines.size > 300)
        for (line in lines) {
            val f = line.split(' ').associate { it.substringBefore('=') to it.substringAfter('=') }
            val t = f.getValue("t").let { s ->
                if (s == "none") null else {
                    val (date, wday, clock) = s.split('/')
                    val (y, mo, d) = date.split('-').map { it.toInt() }
                    val (h, mi, se) = clock.split(':').map { it.toInt() }
                    CalTime(y, mo, d, wday.toInt(), h, mi, se)
                }
            }
            val got = FaceRender.draw(
                f.getValue("face").toInt(), t, f.getValue("sec").toInt(), f.getValue("h12") == "1",
                hex(f.getValue("hc")), hex(f.getValue("mc")), f.getValue("font").toInt(),
            )
            val pal = f.getValue("pal").split(',').map { it.toInt(16) }
            assertEquals("palette: $line", pal, got.pal.toList())
            val pix = f.getValue("pix")
            assertEquals(256, pix.length)
            for (i in 0 until 256) {
                assertEquals("pixel x=${i % 16} y=${i / 16}: $line", pix[i].digitToInt(16), got.pix[i].toInt())
            }
        }
    }

    @Test
    fun ledMapKeepsBlackAndWhite() {
        for (level in 1..15) {
            assertEquals(0, FaceRender.ledChannel(0, level))
            assertEquals(255, FaceRender.ledChannel(255, level))
        }
        assertEquals(0xFFFFFF, FaceRender.ledRgb(0xFFFFFF, null))
    }

    @Test
    fun ledMapRisesWithTheValue() {
        for (level in 1..15) {
            var last = 0
            for (v in 0..255) {
                val c = FaceRender.ledChannel(v, level)
                assertTrue("level $level v $v", c >= last)
                last = c
            }
        }
    }

    @Test
    fun dimColoursAreRelativeToTheLevelsOwnPeak() {
        assertTrue(FaceRender.ledChannel(48, 15) > 0)
        assertTrue(FaceRender.ledChannel(48, 1) > FaceRender.ledChannel(48, 15))
    }

    @Test
    fun dotsLandOnTheMiddleRows() {
        val t = CalTime(2026, 11, 16, 1, 10, 20, 30)
        val base = FaceRender.draw(0, t, 30)
        assertEquals(0, base.pix[7 * 16].toInt())
        assertEquals(0, base.pix[7 * 16 + 15].toInt())
        val both = FaceRender.withDots(base, alarm = true, bluetooth = true)
        assertEquals(3, both.pix[7 * 16].toInt())
        assertEquals(3, both.pix[7 * 16 + 15].toInt())
        val none = FaceRender.withDots(base, alarm = false, bluetooth = false)
        assertEquals(base.pix.toList(), none.pix.toList())
        assertEquals(0, base.pix[7 * 16].toInt()) // the input is not changed
    }

    @Test
    fun alarmArmedFollowsTheHoliday() {
        val on1 = AlarmState(1, true, 7, 0, 0, 0, 10)
        val on2 = AlarmState(2, true, 8, 0, 0, 0, 10)
        val off2 = AlarmState(2, false, 8, 0, 0, 0, 10)
        val today = LocalDate.of(2026, 12, 25)
        val hol = HolidayState(LocalDate.of(2026, 12, 24), LocalDate.of(2027, 1, 2), 1)
        assertTrue(FaceRender.alarmArmed(listOf(on1), null, today))
        assertTrue(!FaceRender.alarmArmed(listOf(on1, off2), hol, today))
        assertTrue(FaceRender.alarmArmed(listOf(on1, on2), hol, today))
        assertTrue(FaceRender.alarmArmed(listOf(on1), hol, LocalDate.of(2026, 12, 23)))
        assertTrue(!FaceRender.alarmArmed(listOf(on1), hol, LocalDate.of(2027, 1, 2)))
        assertTrue(!FaceRender.alarmArmed(listOf(off2), null, today))
    }

    @Test
    fun alarmArmedForAnyAlarmNumber() {
        val on7 = AlarmState(7, true, 7, 0, 0, 0, 10)
        val on10 = AlarmState(10, true, 7, 0, 0, 0, 10)
        val off7 = AlarmState(7, false, 7, 0, 0, 0, 10)
        val today = LocalDate.of(2026, 12, 25)
        val period = { mask: Int -> HolidayState(LocalDate.of(2026, 12, 24), LocalDate.of(2027, 1, 2), mask) }
        assertTrue(FaceRender.alarmArmed(listOf(on7), null, today))
        assertTrue(!FaceRender.alarmArmed(listOf(off7), null, today))
        assertTrue(!FaceRender.alarmArmed(listOf(on7), period(1 shl 6), today)) // holiday covers alarm 7
        assertTrue(FaceRender.alarmArmed(listOf(on7), period(0b11), today)) // alarms 1 and 2 only
        assertTrue(!FaceRender.alarmArmed(listOf(on10), period(1 shl 9), today))
        assertTrue(FaceRender.alarmArmed(listOf(on7, on10), period(1 shl 9), today))
    }
}
