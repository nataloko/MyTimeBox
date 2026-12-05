package local.timebox.app

import java.time.LocalDate
import java.time.LocalDateTime
import java.time.ZoneId
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.Assert.assertThrows

class ProtocolTest {
    @Test fun parsesInfo() {
        val r = Protocol.parseReply(
            "@@INFO build=abc123 slot=A trial=none bat=4012 pct=87 chg=1 charging=1 vol=30 bright=9 " +
                "hour12=0 colour=3 mode=clock time=2026-11-14T18:00:05 alarms=10 extra=zz",
        )!!
        assertEquals("INFO", r.word)
        val i = Protocol.parseInfo(r)!!
        assertEquals("abc123", i.build)
        assertEquals("A", i.slot)
        assertEquals(4012, i.mv)
        assertEquals(87, i.pct)
        assertTrue(i.charging)
        assertEquals(30, i.volume)
        assertEquals(9, i.brightness)
        assertEquals(false, i.hour12)
        assertEquals(3, i.colour)
        assertEquals("clock", i.mode)
        assertEquals("2026-11-14T18:00:05", i.time)
        assertEquals("10", i.alarms)
    }

    @Test fun parsesRingState() {
        fun st(line: String) = Protocol.parseRingState(Protocol.parseReply(line)!!)
        assertEquals(RingState.IDLE, st("@@ALARM state=idle next=2 2026-11-21 09:05"))
        assertEquals(RingState.IDLE, st("@@ALARM state=idle next=none"))
        assertEquals(RingState(RingState.Kind.RINGING, 1), st("@@ALARM state=ringing 1 next=2 2026-11-21 09:05"))
        assertEquals(RingState(RingState.Kind.RINGING, 2), st("@@ALARM state=ringing 2 next=none"))
        assertEquals(RingState(RingState.Kind.PAUSED, 1, "08:09"), st("@@ALARM state=paused 1 until 08:09 next=none"))
        assertEquals(RingState(RingState.Kind.PAUSED, 2, "--:--"), st("@@ALARM state=paused 2 until --:-- next=none"))
        assertEquals(RingState(RingState.Kind.PAUSED, 2, "23:59"), st("  @@ALARM state=paused 2 until 23:59 next=1 2026-11-22 07:00\r"))
        // the other ALARM lines and broken ones are not a state
        assertNull(st("@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=15"))
        assertNull(st("@@ALARM ok"))
        assertNull(st("@@ALARM err notringing"))
        assertNull(st("@@ALARM state=ringing next=none"))
        assertNull(st("@@ALARM state=ringing 11 next=none"))
        assertNull(st("@@ALARM state=paused 1 next=none"))
        assertNull(st("@@ALARM state=paused 1 until 8:09 next=none"))
        assertNull(st("@@ALARM state=sleeping next=none"))
        assertNull(st("@@INFO state=idle"))
        // the state line is not an alarm record either
        assertNull(Protocol.parseAlarm(Protocol.parseReply("@@ALARM state=ringing 1 next=none")!!))
    }

    @Test fun snoozeCommandAndItsError() {
        assertEquals("ALARM SNOOZE", Protocol.ALARM_SNOOZE)
        assertEquals("ALARM: notringing", Protocol.errorText(Protocol.parseReply("@@ALARM err notringing")!!))
        assertNull(Protocol.errorText(Protocol.parseReply("@@ALARM ok")!!))
    }

    @Test fun infoToleratesMissingFields() {
        val i = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x time=none")!!)!!
        assertNull(i.pct)
        assertFalse(i.charging)
        assertEquals("none", i.time)
        assertNull(i.hour12)
    }

    @Test fun parsesAlarm() {
        val a = Protocol.parseAlarm(
            Protocol.parseReply("@@ALARM n=2 on=1 time=07:05 days=31 sound=8 vol=15")!!,
        )!!
        assertEquals(AlarmState(2, true, 7, 5, 31, 8, 15), a)
        assertNull(Protocol.parseAlarm(Protocol.parseReply("@@ALARM state=idle")!!))
        assertNull(Protocol.parseAlarm(Protocol.parseReply("@@ALARM ok")!!))
    }

    @Test fun errors() {
        assertEquals("not over BLE", Protocol.errorText(Protocol.parseReply("@@ERR not over BLE")!!))
        assertEquals("TIME: bad date", Protocol.errorText(Protocol.parseReply("@@TIME err bad date")!!))
        assertNull(Protocol.errorText(Protocol.parseReply("@@TIME ok 2026")!!))
        assertNull(Protocol.errorText(Protocol.parseReply("@@PONG 5")!!))
    }

    @Test fun rejectsOtherLines() {
        assertNull(Protocol.parseReply("hello"))
        assertNull(Protocol.parseReply("@@"))
        assertNotNull(Protocol.parseReply("  @@PONG 662895 \r"))
        assertEquals(listOf("662895"), Protocol.parseReply("@@PONG 662895")!!.args)
    }

    @Test fun lineBufferJoinsChunks() {
        val b = LineBuffer()
        assertEquals(emptyList<String>(), b.feed("@@ALARM n=1 on=1 ti"))
        assertEquals(listOf("@@ALARM n=1 on=1 time=07:00"), b.feed("me=07:00\n@@ALA"))
        assertEquals(listOf("@@ALARM state=idle", "@@PONG 1"), b.feed("RM state=idle\r\n@@PONG 1\n"))
    }

    @Test fun builders() {
        assertEquals("TIME 2026-11-14 08:05:09", Protocol.time(LocalDateTime.of(2026, 11, 14, 8, 5, 9)))
        assertEquals("ALARM SET 1 07:00 31 8 15", Protocol.alarmSet(1, 7, 0, 31, 8, 15))
        assertEquals("ALARM OFF 2", Protocol.alarmOff(2))
        assertEquals("ALARM RING 1", Protocol.alarmRing(1))
        assertEquals("VOLUME 100", Protocol.volume(100))
        assertEquals("BRIGHT 15", Protocol.brightness(15))
        assertEquals("HOUR12 1", Protocol.hour12(true))
        assertEquals("COLOUR 6", Protocol.colour(6))
        assertEquals("MODE anim", Protocol.mode("anim"))
    }

    @Test(expected = IllegalArgumentException::class) fun rejectsBadAlarm() {
        Protocol.alarmSet(11, 7, 0, 0, 8, 15)
    }

    @Test(expected = IllegalArgumentException::class) fun rejectsBadBrightness() {
        Protocol.brightness(0)
    }

    @Test fun dayMask() {
        assertTrue(Protocol.dayOn(Protocol.DAYS_WEEKDAYS, 0))
        assertTrue(Protocol.dayOn(Protocol.DAYS_WEEKDAYS, 4))
        assertFalse(Protocol.dayOn(Protocol.DAYS_WEEKDAYS, 5))
        assertEquals(Protocol.DAYS_WEEKEND, Protocol.withDay(Protocol.withDay(0, 5, true), 6, true))
        assertEquals(30, Protocol.withDay(31, 0, false))
    }

    private fun feedAll(vararg lines: String): SoundList? {
        val b = SoundListBuilder()
        var out: SoundList? = null
        for (l in lines) b.feed(Protocol.parseReply(l)!!)?.let { out = it }
        return out
    }

    @Test fun parsesSoundList() {
        val l = feedAll(
            "@@SOUNDS count=3 default=2 list=tbxs",
            "@@SOUND n=1 entry=5 bytes=1000 name=Ticking",
            "@@SOUND n=2 entry=6 bytes=2000 name=Soft bell x",
            "@@SOUND n=3 entry=7 bytes=3000 name=Kalimba",
        )!!
        assertEquals(3, l.count)
        assertEquals(2, l.default)
        assertEquals("tbxs", l.source)
        assertEquals("Soft bell x", l.sounds[1].name)
        assertEquals(6, l.sounds[1].entry)
        assertEquals(listOf("0 (beep)", "1 Ticking", "2 Soft bell x", "3 Kalimba"), l.labels())
    }

    @Test fun parsesStockListInPieces() {
        val b = SoundListBuilder()
        val lb = LineBuffer()
        val text = "@@SOUNDS count=2 default=1 list=stock\r\n@@SOUND n=1 entry=1 bytes=9 name=A b\r\n@@SOUND n=2 entry=2 bytes=9 name=C\r\n"
        var out: SoundList? = null
        text.chunked(7).forEach { c ->
            lb.feed(c).forEach { line -> b.feed(Protocol.parseReply(line)!!)?.let { out = it } }
        }
        assertEquals("stock", out!!.source)
        assertEquals("A b", out!!.sounds[0].name)
    }

    @Test fun soundListIncompleteOrBad() {
        assertNull(feedAll("@@SOUNDS count=3 default=1 list=tbxs", "@@SOUND n=1 entry=1 bytes=1 name=A"))
        assertNull(feedAll("@@SOUNDS count=2 default=1 list=tbxs", "@@SOUND n=1 entry=1 bytes=1 name=A", "@@SOUND n=3 entry=1 bytes=1 name=C"))
        assertNull(feedAll("@@SOUNDS count=0 default=0 list=tbxs"))
        assertNull(feedAll("@@SOUNDS count=33 default=1 list=tbxs", "@@SOUND n=1 entry=1 bytes=1 name=A"))
        assertNull(feedAll("@@ALARM err args"))
        assertNull(feedAll("@@SOUND n=1 entry=1 bytes=1 name=A"))
    }

    @Test fun alarmSetSoundBounds() {
        assertEquals("ALARM SET 1 07:00 31 32 15", Protocol.alarmSet(1, 7, 0, 31, 32, 15))
        assertEquals("ALARM SET 1 07:00 31 5 15", Protocol.alarmSet(1, 7, 0, 31, 5, 15, soundCount = 5))
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmSet(1, 7, 0, 31, 6, 15, soundCount = 5) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmSet(1, 7, 0, 31, 33, 15) }
    }

    @Test fun parsesNewInfoFields() {
        val i = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x colour=1 hourc=auto minc=FFFFFF font=3 name=TimeBox-Dev-2110")!!)!!
        assertEquals("TimeBox-Dev-2110", i.name)
        assertEquals(ClockColour.AUTO, i.hourColour)
        assertEquals(ClockColour(0xFFFFFF), i.minuteColour)
        assertEquals(3, i.font)
        val old = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x colour=1")!!)!!
        assertNull(old.hourColour)
        assertNull(old.minuteColour)
        assertNull(old.font)
        assertNull(old.name)
        assertNull(Protocol.parseInfo(Protocol.parseReply("@@INFO hourc=zzzzzz")!!)!!.hourColour)
    }

    @Test fun parsesColourReply() {
        val c = Protocol.parseColour(Protocol.parseReply("@@COLOUR ok hour=auto minute=0060ff")!!)!!
        assertEquals(ClockColour.AUTO, c.hour)
        assertEquals(ClockColour(0x0060FF), c.minute)
        assertNull(Protocol.parseColour(Protocol.parseReply("@@COLOUR ok 3")!!))
        assertNull(Protocol.parseColour(Protocol.parseReply("@@COLOUR err bad colour")!!))
        assertNull(Protocol.parseColour(Protocol.parseReply("@@COLOUR ok hour=12345 minute=auto")!!))
    }

    @Test fun parsesFontReply() {
        assertEquals(FontState(3, "rounded", 5), Protocol.parseFont(Protocol.parseReply("@@FONT font=3 name=rounded count=5")!!))
        assertNull(Protocol.parseFont(Protocol.parseReply("@@FONT font=5 name=x count=5")!!))
        assertNull(Protocol.parseFont(Protocol.parseReply("@@FONT err unknown")!!))
        assertEquals("FONT 4", Protocol.font(4))
        assertThrows(IllegalArgumentException::class.java) { Protocol.font(-1) }
    }

    @Test fun colourCommands() {
        assertEquals("COLOUR HOUR AUTO", Protocol.colourHour(ClockColour.AUTO))
        assertEquals("COLOUR MINUTE 00FF7F", Protocol.colourMinute(ClockColour(0x00FF7F)))
        assertEquals("COLOUR HOUR 0000FF", Protocol.colourHour(ClockColour(0xFF)))
    }

    @Test fun hexConversion() {
        assertEquals("0060FF", Colours.toHex(0x0060FF))
        assertEquals("000000", Colours.toHex(0))
        assertEquals(0xFFC800, Colours.parseHex("ffc800"))
        assertNull(Colours.parseHex("#FFC800"))
        assertNull(Colours.parseHex("FFC80"))
        assertNull(Colours.parseHex("GGGGGG"))
    }

    @Test fun hsvConversion() {
        assertEquals(0xFF0000, Colours.hsvToRgb(0, 100, 100))
        assertEquals(0x00FF00, Colours.hsvToRgb(120, 100, 100))
        assertEquals(0x0000FF, Colours.hsvToRgb(240, 100, 100))
        assertEquals(0xFFFFFF, Colours.hsvToRgb(0, 0, 100))
        assertEquals(0x000000, Colours.hsvToRgb(200, 50, 0))
        assertEquals(0xFF0000, Colours.hsvToRgb(360, 100, 100))
        assertEquals(Triple(0, 100, 100), Colours.rgbToHsv(0xFF0000))
        assertEquals(Triple(180, 100, 100), Colours.rgbToHsv(0x00FFFF))
        assertEquals(Triple(0, 0, 100), Colours.rgbToHsv(0xFFFFFF))
        assertEquals(Triple(0, 0, 0), Colours.rgbToHsv(0))
        for ((_, rgb) in Colours.PRESETS) {
            val (h, s, v) = Colours.rgbToHsv(rgb)
            val back = Colours.hsvToRgb(h, s, v)
            // sliders are whole numbers: within a few steps per channel
            for (sh in intArrayOf(16, 8, 0)) assertTrue(Math.abs((back shr sh and 0xFF) - (rgb shr sh and 0xFF)) <= 4)
        }
    }

    @Test fun infoAutomaticBrightness() {
        val i = Protocol.parseInfo(Protocol.parseReply(
            "@@INFO build=x colour=1 hourc=auto minc=FFFFFF font=3 bauto=1 bnight=2 bfrom=2230 bto=0645 name=TimeBox-Dev-2110")!!)!!
        assertEquals(true, i.brightAuto)
        assertEquals(2, i.nightBright)
        assertEquals(22 * 60 + 30, i.nightFrom)
        assertEquals(6 * 60 + 45, i.nightTo)
        assertEquals("TimeBox-Dev-2110", i.name)
        val off = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x bauto=0 bnight=1 bfrom=2200 bto=0700")!!)!!
        assertEquals(false, off.brightAuto)
        assertEquals(22 * 60, off.nightFrom)
        // older firmware: none of the four fields
        val old = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x font=3 name=TimeBox-Dev-2110")!!)!!
        assertNull(old.brightAuto)
        assertNull(old.nightBright)
        assertNull(old.nightFrom)
        assertNull(old.nightTo)
        // a bad time is not taken
        val bad = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x bauto=1 bnight=1 bfrom=2460 bto=7")!!)!!
        assertNull(bad.nightFrom)
        assertNull(bad.nightTo)
    }

    @Test fun brightReply() {
        val b = Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700 now=1")!!)!!
        assertEquals(BrightState(true, 9, 1, 22 * 60, 7 * 60, 1), b)
        val d = Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=0 day=15 night=3 from=0000 to=2359 now=15")!!)!!
        assertEquals(BrightState(false, 15, 3, 0, 23 * 60 + 59, 15), d)
        // the plain reply, errors and bad fields are not a state
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT ok 9")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@ERR args BRIGHT")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@FONT auto=1 day=9 night=1 from=2200 to=0700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=2 day=9 night=1 from=2200 to=0700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=0 night=1 from=2200 to=0700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=16 from=2200 to=0700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=1 from=2400 to=0700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=1 from=2200 to=700 now=1")!!))
        assertNull(Protocol.parseBright(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700")!!))
        assertNull(Protocol.errorText(Protocol.parseReply("@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700 now=1")!!))
    }

    @Test fun brightCommands() {
        assertEquals("BRIGHT AUTO ON", Protocol.brightAuto(true))
        assertEquals("BRIGHT AUTO OFF", Protocol.brightAuto(false))
        assertEquals("BRIGHT NIGHT 1", Protocol.brightNight(1))
        assertEquals("BRIGHT NIGHT 15", Protocol.brightNight(15))
        assertEquals("BRIGHT TIMES 2200 0700", Protocol.brightTimes(22 * 60, 7 * 60))
        assertEquals("BRIGHT TIMES 0000 2359", Protocol.brightTimes(0, 23 * 60 + 59))
        assertEquals("BRIGHT TIMES 0905 0000", Protocol.brightTimes(9 * 60 + 5, 0))
        assertEquals(22 * 60, Protocol.parseHhmm("2200"))
        assertNull(Protocol.parseHhmm("2400"))
        assertNull(Protocol.parseHhmm("2260"))
        assertNull(Protocol.parseHhmm("700"))
        assertNull(Protocol.parseHhmm("07:00"))
        assertNull(Protocol.parseHhmm(null))
        assertEquals("06:05", Protocol.clockText(6 * 60 + 5))
        assertEquals("0605", Protocol.hhmm(6 * 60 + 5))
        assertTrue(runCatching { Protocol.brightNight(0) }.isFailure)
        assertTrue(runCatching { Protocol.brightNight(16) }.isFailure)
        assertTrue(runCatching { Protocol.brightTimes(1440, 0) }.isFailure)
    }

    @Test fun unitListPersistence() {
        var u = emptyList<KnownUnit>()
        u = UnitList.add(u, KnownUnit("TimeBox-Dev-2110", "aa:bb:cc:dd:ee:01"))
        u = UnitList.add(u, KnownUnit("TimeBox-Dev-2111", "AA:BB:CC:DD:EE:02"))
        u = UnitList.add(u, KnownUnit("(no name)", "AA:BB:CC:DD:EE:01"))
        assertEquals(2, u.size)
        assertEquals("TimeBox-Dev-2110", u[0].name)
        assertEquals("AA:BB:CC:DD:EE:01", u[0].address)
        u = UnitList.add(u, KnownUnit("Renamed", "AA:BB:CC:DD:EE:02"))
        assertEquals("Renamed", UnitList.nameOf(u, "aa:bb:cc:dd:ee:02"))
        assertEquals(u, UnitList.decode(UnitList.encode(u)))
        assertEquals(listOf(u[0]), UnitList.remove(u, "aa:bb:cc:dd:ee:02"))
        assertNull(UnitList.nameOf(u, "11:22:33:44:55:66"))
        assertEquals(emptyList<KnownUnit>(), UnitList.decode(null))
        assertEquals(emptyList<KnownUnit>(), UnitList.decode("garbage\n\n"))
    }

    private fun reply(line: String) = Protocol.parseReply(line)!!

    @Test fun holidayReplies() {
        val h = Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2027-01-02 alarms=12"))!!
        assertEquals(LocalDate.of(2026, 12, 24), h.from)
        assertEquals(LocalDate.of(2027, 1, 2), h.to)
        assertEquals(3, h.alarms)
        assertEquals(1, Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2026-12-24 alarms=1"))!!.alarms)
        assertEquals(2, Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2026-12-25 alarms=2"))!!.alarms)
        assertTrue(Protocol.parseHoliday(reply("@@HOLIDAY off"))!!.off)
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY err bad date")))
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY from=2026-02-30 to=2026-03-01 alarms=1")))
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2026-12-01 alarms=1")))
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2026-12-26 alarms=11")))
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 alarms=1")))
        assertNull(Protocol.parseHoliday(reply("@@HOLIDAY from=24.12.2026 to=2027-01-02 alarms=1")))
        assertNull(Protocol.parseHoliday(reply("@@ALARM from=2026-12-24 to=2027-01-02 alarms=1")))
        assertEquals("HOLIDAY: bad date", Protocol.errorText(reply("@@HOLIDAY err bad date")))
    }

    @Test fun holidayTextAndPause() {
        val h = Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2027-01-02 alarms=12"))!!
        val today = LocalDate.of(2026, 12, 20)
        assertEquals("Alarms paused from 24 Dec to 2 Jan (alarms 1 and 2)", Protocol.holidayText(h, today))
        assertEquals("No holiday", Protocol.holidayText(h, LocalDate.of(2027, 1, 3)))
        assertEquals("No holiday", Protocol.holidayText(HolidayState(null, null, 3), today))
        val one = h.copy(alarms = 2)
        assertEquals("Alarms paused from 24 Dec to 2 Jan (alarm 2)", Protocol.holidayText(one, today))
        assertTrue(h.pausesAlarm(1, today) && h.pausesAlarm(2, today))
        assertFalse(one.pausesAlarm(1, today))
        assertTrue(one.pausesAlarm(2, LocalDate.of(2027, 1, 2)))
        assertFalse(one.pausesAlarm(2, LocalDate.of(2027, 1, 3)))
        assertFalse(HolidayState(null, null, 3).pausesAlarm(1, today))
        assertEquals("24 Dec 2026", Protocol.dateLong(LocalDate.of(2026, 12, 24)))
    }

    @Test fun holidayCommands() {
        val a = LocalDate.of(2026, 12, 24)
        val b = LocalDate.of(2027, 1, 2)
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 12", Protocol.holidaySet(a, b, 3, legacy = true))
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 1", Protocol.holidaySet(a, b, 1, legacy = true))
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 2", Protocol.holidaySet(a, b, 2, legacy = true))
        assertEquals("ALARM HOLIDAY 2026-01-05 2026-01-05 12", Protocol.holidaySet(LocalDate.of(2026, 1, 5), LocalDate.of(2026, 1, 5), 3, legacy = true))
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 1,2", Protocol.holidaySet(a, b, 3))
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 3,10", Protocol.holidaySet(a, b, (1 shl 2) or (1 shl 9)))
        assertEquals("ALARM HOLIDAY 2026-12-24 2027-01-02 1,2,3,4,5,6,7,8,9,10", Protocol.holidaySet(a, b, Protocol.ALARMS_ALL))
        assertThrows(IllegalArgumentException::class.java) { Protocol.holidaySet(a, b, 4, legacy = true) }
        assertEquals("ALARM HOLIDAY OFF", Protocol.HOLIDAY_OFF)
        assertEquals("ALARM HOLIDAY", Protocol.HOLIDAY_READ)
        assertThrows(IllegalArgumentException::class.java) { Protocol.holidaySet(b, a, 3) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.holidaySet(a, b, 0) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.holidaySet(a, b, 1024) }
    }

    @Test fun faceAndVisReplies() {
        val f = Protocol.parseFace(reply("@@FACE face=3 name=analogue count=6 night=1"))!!
        assertEquals(FaceState(3, "analogue", 6, true), f)
        assertFalse(Protocol.parseFace(reply("@@FACE face=0 name=digits count=6 night=0"))!!.night)
        assertNull(Protocol.parseFace(reply("@@FACE face=6 name=x count=6 night=0")))
        assertNull(Protocol.parseFace(reply("@@FACE face=1 name=x count=6 night=2")))
        assertNull(Protocol.parseFace(reply("@@FACE face=1 name=x count=6")))
        assertNull(Protocol.parseFace(reply("@@FACE err unknown")))
        val v = Protocol.parseVis(reply("@@VIS style=2 name=meter count=6 colour=rainbow"))!!
        assertEquals(VisState(2, "meter", 6, true), v)
        assertFalse(Protocol.parseVis(reply("@@VIS style=5 name=wave count=6 colour=clock"))!!.rainbow)
        assertNull(Protocol.parseVis(reply("@@VIS style=6 name=x count=6 colour=clock")))
        assertNull(Protocol.parseVis(reply("@@VIS style=1 name=x count=6 colour=blue")))
        assertNull(Protocol.parseVis(reply("@@VIS err unknown command")))
        assertEquals("unknown command", Protocol.errorText(reply("@@ERR unknown command")))
    }

    @Test fun loudnessReplies() {
        assertEquals(true, Protocol.parseLoudness(reply("@@LOUDNESS on")))
        assertEquals(false, Protocol.parseLoudness(reply("@@LOUDNESS off")))
        assertNull(Protocol.parseLoudness(reply("@@LOUDNESS maybe")))
        assertNull(Protocol.parseLoudness(reply("@@LOUDNESS err bad")))
        assertNull(Protocol.parseLoudness(reply("@@LOUDNESS")))
    }

    @Test fun autoConnect() {
        // plan 23: the INFO field, the reply, the command
        val on = Protocol.parseInfo(Protocol.parseReply("@@INFO build=x bauto=0 bnight=1 bfrom=2200 bto=0700 autoconn=1 name=TimeBox-Dev-2110")!!)!!
        assertEquals(true, on.autoConnect)
        assertEquals("TimeBox-Dev-2110", on.name)
        assertEquals(false, Protocol.parseInfo(Protocol.parseReply("@@INFO build=x autoconn=0")!!)!!.autoConnect)
        assertNull(Protocol.parseInfo(Protocol.parseReply("@@INFO build=x bauto=0 name=TimeBox-Dev-2110")!!)!!.autoConnect) // older firmware
        assertNull(Protocol.parseInfo(Protocol.parseReply("@@INFO build=x autoconn=2")!!)!!.autoConnect)
        assertEquals(true, Protocol.parseAutoConnect(reply("@@AUTOCONN on")))
        assertEquals(false, Protocol.parseAutoConnect(reply("@@AUTOCONN off")))
        assertNull(Protocol.parseAutoConnect(reply("@@AUTOCONN maybe")))
        assertNull(Protocol.parseAutoConnect(reply("@@AUTOCONN")))
        assertNull(Protocol.parseAutoConnect(reply("@@LOUDNESS on")))
        assertEquals("AUTOCONN ON", Protocol.autoConnect(true))
        assertEquals("AUTOCONN OFF", Protocol.autoConnect(false))
    }

    @Test fun power() {
        assertEquals("POWER RESTART", Protocol.POWER_RESTART)
        assertEquals("POWER OFF", Protocol.POWER_OFF)
        assertNull(Protocol.errorText(reply("@@POWER restart")))
        assertNull(Protocol.errorText(reply("@@POWER off")))
        assertEquals("busy POWER", Protocol.errorText(reply("@@ERR busy POWER")))
        assertEquals("unknown POWER", Protocol.errorText(reply("@@ERR unknown POWER"))) // older firmware
    }

    @Test fun settingsReplies() {
        assertEquals("0a1B2c", Protocol.parseSettingsDump(reply("@@SETTINGS dump=0a1B2c")))
        assertNull(Protocol.parseSettingsDump(reply("@@SETTINGS dump=0a1")))
        assertNull(Protocol.parseSettingsDump(reply("@@SETTINGS dump=zz")))
        assertNull(Protocol.parseSettingsDump(reply("@@SETTINGS dump=")))
        assertNull(Protocol.parseSettingsDump(reply("@@SETTINGS bright=6 mode=clock musicdisp=clock version=10")))
        assertEquals(10, Protocol.parseSettingsLoaded(reply("@@SETTINGS ok loaded version 10")))
        assertNull(Protocol.parseSettingsLoaded(reply("@@SETTINGS ok loaded version x")))
        assertNull(Protocol.parseSettingsLoaded(reply("@@SETTINGS err bad record")))
        assertEquals("SETTINGS: bad record", Protocol.errorText(reply("@@SETTINGS err bad record")))
        assertEquals("vis", Protocol.parseMusicDisp(reply("@@SETTINGS bright=6 bt=1 musicdisp=vis version=10")))
        assertEquals("anim", Protocol.parseMusicDisp(reply("@@MUSICDISP anim")))
        assertEquals("clock", Protocol.parseMusicDisp(reply("@@MUSICDISP musicdisp=clock")))
        assertNull(Protocol.parseMusicDisp(reply("@@SETTINGS bright=6")))
        assertNull(Protocol.parseMusicDisp(reply("@@MUSICDISP err bad")))
        assertNull(Protocol.parseMusicDisp(reply("@@INFO musicdisp=clock")))
    }

    @Test fun newCommands() {
        assertEquals("FACE 0", Protocol.face(0))
        assertEquals("FACE 5", Protocol.face(5))
        assertThrows(IllegalArgumentException::class.java) { Protocol.face(6) }
        assertEquals("FACE NIGHT ON", Protocol.faceNight(true))
        assertEquals("FACE NIGHT OFF", Protocol.faceNight(false))
        assertEquals("VIS 3", Protocol.vis(3))
        assertThrows(IllegalArgumentException::class.java) { Protocol.vis(-1) }
        assertEquals("VIS RAINBOW", Protocol.visRainbow(true))
        assertEquals("VIS CLOCK", Protocol.visRainbow(false))
        assertEquals("LOUDNESS ON", Protocol.loudness(true))
        assertEquals("LOUDNESS OFF", Protocol.loudness(false))
        assertEquals("MUSICDISP VIS", Protocol.musicDisplay("vis"))
        assertEquals("MUSICDISP CLOCK", Protocol.musicDisplay("clock"))
        assertThrows(IllegalArgumentException::class.java) { Protocol.musicDisplay("loud") }
        assertEquals("SETTINGS LOAD 0a0b", Protocol.settingsLoad("0a0b"))
        assertThrows(IllegalArgumentException::class.java) { Protocol.settingsLoad("xyz") }
        assertEquals("SETTINGS DUMP", Protocol.SETTINGS_DUMP)
    }

    @Test fun backupList() {
        val utc = ZoneId.of("UTC")
        val a = Backup("TimeBox-Dev-2110", 1_794_750_000, "0a0b0c") // 2026-11-15 13:40 UTC
        val b = Backup("TimeBox-Dev-6A29", 1_794_753_600, "ff00")
        assertEquals("TimeBox-Dev-2110, 15 Nov 13:40", a.label(utc))
        var l = BackupList.add(BackupList.add(emptyList(), a), b)
        assertEquals(listOf(b, a), l) // newest first
        assertEquals(l, BackupList.add(l, a)) // the same backup is not stored twice
        assertEquals(l, BackupList.decode(BackupList.encode(l)))
        assertEquals(listOf(a), BackupList.remove(l, b))
        // damaged lines are left out; a tab in a name cannot break the record
        val text = "x\tname\t0a\n123\tname\tzz\n5\tonly two\n\n" + BackupList.encode(listOf(Backup("a\tb", 7, "01")))
        assertEquals(listOf(Backup("a b", 7, "01")), BackupList.decode(text))
        assertEquals(emptyList<Backup>(), BackupList.decode(null))
        // at most MAX, the oldest dropped
        l = emptyList()
        for (k in 1..BackupList.MAX + 5) l = BackupList.add(l, Backup("u", k.toLong(), "00"))
        assertEquals(BackupList.MAX, l.size)
        assertEquals((BackupList.MAX + 5).toLong(), l.first().at)
        assertEquals(6L, l.last().at)
    }

    @Test fun parsesNewAlarmLine() {
        val a = Protocol.parseAlarm(reply("@@ALARM n=10 on=1 time=06:30 days=31 sound=8 vol=39 snooze=9 times=0 set=1 holiday=2026-12-24"))!!
        assertEquals(AlarmState(10, true, 6, 30, 31, 8, 39, inUse = true, snooze = 9, times = 0), a)
        val free = Protocol.parseAlarm(reply("@@ALARM n=3 on=0 time=07:00 days=31 sound=8 vol=39 snooze=3 times=15 set=0"))!!
        assertFalse(free.inUse)
        assertEquals(3, free.snooze)
        assertEquals(15, free.times)
        // older firmware: no snooze, no set=: in use, no snooze controls
        val old = Protocol.parseAlarm(reply("@@ALARM n=2 on=1 time=07:05 days=31 sound=8 vol=15"))!!
        assertTrue(old.inUse)
        assertNull(old.snooze)
    }

    @Test fun infoAlarmCount() {
        fun count(line: String) = Protocol.parseInfo(reply(line))!!.alarmCount
        assertEquals(10, count("@@INFO build=x alarms=1000000000"))
        assertEquals(2, count("@@INFO build=x alarms=10"))
        assertEquals(2, count("@@INFO build=x")) // older firmware without the field
    }

    @Test fun ringStateWithTenAlarmsAndSnoozed() {
        fun st(line: String) = Protocol.parseRingState(reply(line))
        assertEquals(RingState(RingState.Kind.RINGING, 10), st("@@ALARM state=ringing 10 next=none"))
        assertEquals(RingState(RingState.Kind.RINGING, 7, snoozed = 2), st("@@ALARM state=ringing 7 next=none snoozed=2"))
        assertEquals(RingState(RingState.Kind.PAUSED, 10, "08:09", 1), st("@@ALARM state=paused 10 until 08:09 next=3 2026-11-22 07:00 snoozed=1"))
        assertNull(st("@@ALARM state=ringing 11 next=none"))
        assertNull(st("@@ALARM state=ringing 0 next=none"))
        assertEquals(NextAlarm(10, LocalDateTime.of(2026, 11, 21, 9, 5)),
            Protocol.parseNextAlarm(reply("@@ALARM state=idle next=10 2026-11-21 09:05")))
        assertEquals(NextAlarm(10, LocalDateTime.of(2026, 11, 21, 9, 5)),
            Protocol.parseNextAlarm(reply("@@ALARM state=ringing 1 next=10 2026-11-21 09:05 snoozed=0")))
    }

    @Test fun alarmSetWithSnoozePairAndClear() {
        assertEquals("ALARM SET 7 07:00 31 8 15 3 2", Protocol.alarmSet(7, 7, 0, 31, 8, 15, snooze = 3, times = 2))
        assertEquals("ALARM SET 10 07:00 31 8 15 0 0", Protocol.alarmSet(10, 7, 0, 31, 8, 15, snooze = 0))
        assertEquals("ALARM SET 7 07:00 31 8 15", Protocol.alarmSet(7, 7, 0, 31, 8, 15)) // without the pair
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmSet(1, 7, 0, 31, 8, 15, snooze = 61) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmSet(1, 7, 0, 31, 8, 15, snooze = 9, times = 16) }
        assertEquals("ALARM CLEAR 10", Protocol.alarmClear(10))
        assertEquals("ALARM OFF 9", Protocol.alarmOff(9))
        assertEquals("ALARM RING 10", Protocol.alarmRing(10))
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmClear(0) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.alarmClear(11) }
        assertNull(Protocol.errorText(reply("@@ALARM ok")))
        assertEquals("ALARM: nosnooze", Protocol.errorText(reply("@@ALARM err nosnooze")))
    }

    @Test fun holidayListSyntaxAndOldWords() {
        fun mask(text: String?) = Protocol.parseAlarmMask(text)
        assertEquals(1, mask("1"))
        assertEquals(2, mask("2"))
        assertEquals(3, mask("12")) // the old word: alarms 1 and 2
        assertEquals(3, mask("1,2"))
        assertEquals((1 shl 2) or (1 shl 9), mask("3,10"))
        assertEquals(Protocol.ALARMS_ALL, mask("1,2,3,4,5,6,7,8,9,10"))
        assertEquals(1 shl 9, mask("10"))
        assertNull(mask("11"))
        assertNull(mask("0"))
        assertNull(mask("3,1")) // not ascending
        assertNull(mask("1,,2"))
        assertNull(mask("1,"))
        assertNull(mask(""))
        assertNull(mask(null))
        val h = Protocol.parseHoliday(reply("@@HOLIDAY from=2026-12-24 to=2027-01-02 alarms=3,10"))!!
        assertEquals((1 shl 2) or (1 shl 9), h.alarms)
        assertEquals(listOf(3, 10), Protocol.maskAlarms(h.alarms))
        val today = LocalDate.of(2026, 12, 25)
        assertTrue(h.pausesAlarm(10, today) && h.pausesAlarm(3, today))
        assertFalse(h.pausesAlarm(1, today))
        assertEquals("Alarms paused from 24 Dec to 2 Jan (alarms 3 and 10)", Protocol.holidayText(h, today))
        assertEquals("Alarms paused from 24 Dec to 2 Jan (06:30 and 07:00)",
            Protocol.holidayText(h, today, mapOf(3 to "06:30", 10 to "07:00", 4 to "09:00")))
        // named in the map's order (the alarms sorted by time), not by number (seen on device 1, 2026-11-16)
        assertEquals("Alarms paused from 24 Dec to 2 Jan (06:06 and 22:07)",
            Protocol.holidayText(h, today, linkedMapOf(10 to "06:06", 4 to "09:00", 3 to "22:07")))
        assertEquals(Protocol.ALARMS_ALL, Protocol.parseHoliday(reply("@@HOLIDAY off"))!!.alarms)
    }
}
