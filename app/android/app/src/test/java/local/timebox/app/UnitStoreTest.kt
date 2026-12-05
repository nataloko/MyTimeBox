package local.timebox.app

import java.time.LocalDate
import java.time.LocalDateTime
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class UnitStoreTest {
    // a phone clock is never on a whole second: 300 ms in
    private val now = LocalDateTime.of(2026, 11, 15, 18, 0, 0, 300_000_000)

    private fun reply(line: String) = Protocol.parseReply(line)!!

    private fun UnitStore.feed(vararg lines: String): List<StoreOut> = lines.flatMap { onReply(reply(it), now) }

    private fun messages(out: List<StoreOut>) = out.filterIsInstance<StoreOut.Message>()

    @Test fun clockOffsetRounds() {
        val unit = LocalDateTime.of(2026, 11, 15, 18, 0, 5) // the unit reports whole seconds
        // a unit in step with the phone reads 18:00:05 for the whole second: 0 wherever the phone is in it
        for (ms in listOf(10, 300, 499, 501, 700, 990)) {
            assertEquals("phone at .$ms", 0L, Texts.clockOffset(unit, unit.plusNanos(ms * 1_000_000L)))
        }
        // a unit 0.8 s behind the phone: mostly 1 s behind, never 2
        assertEquals(-1L, Texts.clockOffset(unit, unit.plusNanos(100_000_000L).plusSeconds(1))) // true -0.8
        assertEquals(0L, Texts.clockOffset(unit, unit.plusNanos(900_000_000L))) // the phone at .9, the unit at .1
        assertEquals(3L, Texts.clockOffset(unit, unit.minusSeconds(3).plusNanos(400_000_000L)))
        assertEquals(-65L, Texts.clockOffset(unit, unit.plusSeconds(65).plusNanos(400_000_000L)))
    }

    @Test fun newReplyParsers() {
        assertEquals(NextAlarm(2, LocalDateTime.of(2026, 11, 21, 9, 5)),
            Protocol.parseNextAlarm(reply("@@ALARM state=idle next=2 2026-11-21 09:05")))
        assertEquals(NextAlarm(1, LocalDateTime.of(2026, 11, 16, 7, 0)),
            Protocol.parseNextAlarm(reply("@@ALARM state=paused 1 until 08:09 next=1 2026-11-16 07:00")))
        assertEquals(NextAlarm.NONE, Protocol.parseNextAlarm(reply("@@ALARM state=ringing 1 next=none")))
        assertNull(Protocol.parseNextAlarm(reply("@@ALARM state=idle"))) // no next field
        assertNull(Protocol.parseNextAlarm(reply("@@ALARM state=idle next=11 2026-11-21 09:05")))
        assertNull(Protocol.parseNextAlarm(reply("@@ALARM state=idle next=1 2026-02-30 09:05")))
        assertNull(Protocol.parseNextAlarm(reply("@@ALARM state=idle next=1 2026-11-21 25:05")))
        assertNull(Protocol.parseNextAlarm(reply("@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=15")))

        assertEquals(30, Protocol.parseOkNumber(reply("@@VOLUME ok 30 gain=12345"), "VOLUME"))
        assertEquals(9, Protocol.parseOkNumber(reply("@@BRIGHT ok 9"), "BRIGHT"))
        assertEquals(1, Protocol.parseOkNumber(reply("@@HOUR12 ok 1"), "HOUR12"))
        assertNull(Protocol.parseOkNumber(reply("@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700 now=1"), "BRIGHT"))
        assertNull(Protocol.parseOkNumber(reply("@@VOLUME err range"), "VOLUME"))
        assertNull(Protocol.parseOkNumber(reply("@@VOLUME ok 30"), "BRIGHT"))

        assertEquals("anim", Protocol.parseMode(reply("@@MODE ok anim")))
        assertNull(Protocol.parseMode(reply("@@MODE err unknown x")))

        assertEquals(LocalDateTime.of(2026, 11, 14, 18, 0, 5), Protocol.parseUnitTime("2026-11-14T18:00:05"))
        assertNull(Protocol.parseUnitTime("none"))
        assertNull(Protocol.parseUnitTime("2026-13-14T18:00:05"))
        assertNull(Protocol.parseUnitTime(null))
    }

    @Test fun visAndFaceRanges() {
        assertEquals("VIS 11", Protocol.vis(11)) // twelve styles since the firmware's plan 21 follow up
        assertThrows(IllegalArgumentException::class.java) { Protocol.vis(12) }
        assertEquals(12, Protocol.VIS_NAMES.size)
        assertEquals(6, Protocol.FACE_NAMES.size)
    }

    @Test fun connectQueriesWithoutTime() {
        // the time goes separately, at the start of a phone second (TimeboxViewModel.syncTime)
        val q = UnitStore().connectQueries()
        assertEquals(listOf("INFO", "ALARM SOUNDS", "ALARM", "FONT", "FACE", "VIS", "LOUDNESS", "ALARM HOLIDAY", "SETTINGS"), q)
    }

    @Test fun infoFillsTheState() {
        val s = UnitStore()
        s.connectQueries()
        val out = s.feed("@@INFO build=abc slot=B trial=none bat=4012 pct=87 charging=1 vol=30 bright=9 hour12=1 " +
            "colour=2 mode=anim time=2026-11-15T18:01:05 alarms=10 hourc=auto minc=00FF00 font=2 name=TimeBox-Dev-2110 " +
            "bauto=1 bnight=2 bfrom=2230 bto=0645")
        val u = s.state
        assertEquals("abc", u.build)
        assertEquals("B", u.slot)
        assertEquals(87, u.batteryPct)
        assertTrue(u.charging)
        assertEquals(30, u.volume)
        assertEquals(9, u.brightness)
        assertEquals(true, u.hour12)
        assertEquals("anim", u.mode)
        assertEquals(65L, u.clockOffset)
        assertEquals(ClockColour.AUTO, u.hourColour)
        assertEquals(ClockColour(0x00FF00), u.minuteColour)
        assertEquals(DimState(true, 2, 22 * 60 + 30, 6 * 60 + 45), u.dim)
        // with Dim at night on, the current level is asked; the unit's name is passed on
        assertTrue(StoreOut.Send("BRIGHT AUTO") in out)
        assertTrue(StoreOut.UnitName("TimeBox-Dev-2110") in out)
        // a unit without a time
        s.feed("@@INFO build=abc time=none")
        assertNull(s.state.clockOffset)
        assertEquals(false, s.state.unitTimeSet)
    }

    @Test fun autoConnectFromInfoAndReply() {
        val s = UnitStore()
        s.connectQueries()
        // older firmware: no autoconn= in INFO, the switch stays hidden
        s.feed("@@INFO build=x bauto=0 bnight=1 bfrom=2200 bto=0700")
        assertNull(s.state.autoConnect)
        s.feed("@@INFO build=x bauto=0 bnight=1 bfrom=2200 bto=0700 autoconn=1")
        assertEquals(true, s.state.autoConnect)
        // the reply to the switch
        assertTrue(s.feed("@@AUTOCONN off").none { it is StoreOut.Message })
        assertEquals(false, s.state.autoConnect)
        s.feed("@@INFO build=x autoconn=1")
        assertEquals(true, s.state.autoConnect)
        // another device forgets it
        s.reset()
        assertNull(s.state.autoConnect)
    }

    @Test fun featureErrorsStayQuietUntilTheTimeIsUp() {
        val s = UnitStore()
        s.connectQueries()
        // an older unit: no ALARM SOUNDS, no FONT, no FACE: all silent, the controls stay hidden
        assertTrue(s.feed("@@ALARM err args").isEmpty())
        assertTrue(s.feed("@@ERR unknown FONT").isEmpty())
        assertTrue(s.feed("@@FACE err unknown").isEmpty())
        assertTrue(s.feed("@@ERR unknown VIS").isEmpty())
        assertNull(s.state.face)
        assertNull(s.state.font)
        s.probesTimedOut()
        val m = messages(s.feed("@@LOUDNESS err bad"))
        assertEquals(listOf(StoreOut.Message("Device error: LOUDNESS: bad", error = true)), m)
    }

    @Test fun featureRepliesFillTheState() {
        val s = UnitStore()
        s.connectQueries()
        s.feed(
            "@@FONT font=1 name=bold count=5",
            "@@FACE face=3 name=analogue count=6 night=1",
            "@@VIS style=7 name=fire count=12 colour=clock",
            "@@LOUDNESS on",
            "@@HOLIDAY from=2026-12-24 to=2027-01-02 alarms=12",
            "@@SETTINGS bright=6 bt=1 musicdisp=vis version=10",
        )
        val u = s.state
        assertEquals(listOf("classic", "bold", "slim", "rounded", "segment"), u.fontNames())
        assertEquals(3, u.face!!.n)
        assertEquals(Protocol.FACE_NAMES, u.faceNames())
        assertEquals("fire", u.visNames()[7])
        assertEquals(12, u.visNames().size)
        assertEquals(true, u.loudness)
        assertEquals(LocalDate.of(2027, 1, 2), u.holiday!!.to)
        assertEquals("vis", u.musicDisp)
        assertEquals(Protocol.MUSIC_DISPLAYS, u.musicChoices())
        // INFO's font follows a change made on the unit
        s.feed("@@INFO build=x font=3")
        assertEquals(FontState(3, "rounded", 5), s.state.font)
    }

    @Test fun musicChoicesWithoutVisualiser() {
        val s = UnitStore()
        s.feed("@@MUSICDISP clock")
        assertEquals(listOf("clock", "anim"), s.state.musicChoices())
    }

    @Test fun settingRepliesUpdateTheControls() {
        val s = UnitStore()
        s.feed("@@VOLUME ok 44 gain=9000", "@@HOUR12 ok 0", "@@MODE ok text", "@@COLOUR ok hour=FF0000 minute=auto")
        assertEquals(44, s.state.volume)
        assertEquals(false, s.state.hour12)
        assertEquals("text", s.state.mode)
        assertEquals(ClockColour(0xFF0000), s.state.hourColour)
        s.feed("@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700 now=1")
        assertEquals(1, s.state.brightness) // the level of the current (night) period
        s.feed("@@BRIGHT auto=0 day=9 night=1 from=2200 to=0700 now=9")
        assertEquals(9, s.state.brightness)
        assertEquals(DimState(false, 1, 22 * 60, 7 * 60), s.state.dim)
        s.feed("@@BRIGHT ok 12")
        assertEquals(12, s.state.brightness)
    }

    @Test fun alarmsRingStateAndNext() {
        val s = UnitStore()
        s.feed(
            "@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=39",
            "@@ALARM n=2 on=0 time=09:30 days=96 sound=0 vol=20",
            "@@ALARM state=ringing 1 next=2 2026-11-21 09:30",
        )
        assertEquals(AlarmState(1, true, 7, 0, 31, 8, 39), s.state.alarms[1])
        assertEquals(96, s.state.alarms[2]!!.days)
        assertEquals(RingState(RingState.Kind.RINGING, 1), s.state.ring)
        assertEquals(NextAlarm(2, LocalDateTime.of(2026, 11, 21, 9, 30)), s.state.next)
        s.disconnected()
        assertEquals(RingState.IDLE, s.state.ring)
        assertEquals(2, s.state.alarms.size) // the values stay, shown disabled
    }

    @Test fun soundList() {
        val s = UnitStore()
        s.connectQueries()
        assertEquals(12, s.state.soundCount)
        s.feed("@@SOUNDS count=2 default=1 list=tbxs", "@@SOUND n=1 entry=4 bytes=100 name=Birds", "@@SOUND n=2 entry=5 bytes=200 name=Bell")
        assertEquals(2, s.state.soundCount)
        assertEquals("1 Birds", s.state.soundName(1))
        assertEquals("0 (beep)", s.state.soundName(0))
    }

    @Test fun confirmationsAndErrors() {
        val s = UnitStore()
        s.expect("ALARM", true, "Alarm 1 saved.")
        // the alarm lines of a read are not the confirmation
        assertTrue(messages(s.feed("@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=39")).isEmpty())
        assertEquals(listOf(StoreOut.Message("Alarm 1 saved.")), messages(s.feed("@@ALARM ok")))
        assertTrue(messages(s.feed("@@ALARM ok")).isEmpty()) // shown once
        // a holiday's error comes as @@ALARM err: its confirmation goes, the error shows
        s.expect("HOLIDAY", false, "Holiday set.")
        assertEquals(listOf(StoreOut.Message("Device error: ALARM: past", error = true)), messages(s.feed("@@ALARM err past")))
        assertTrue(messages(s.feed("@@HOLIDAY off")).isEmpty())
        s.expect("TIME", true, "Time synced.")
        assertEquals(listOf(StoreOut.Message("Time synced.")), messages(s.feed("@@TIME ok 2026-11-15 18:00:00")))
    }

    @Test fun backupAndRestore() {
        val s = UnitStore()
        s.startBackup()
        assertEquals(listOf(StoreOut.BackupMade("0a0b")), s.feed("@@SETTINGS dump=0a0b"))
        assertTrue(s.feed("@@SETTINGS dump=0a0b").isEmpty()) // not asked
        s.startRestore()
        val out = s.feed("@@SETTINGS ok loaded version 10")
        assertEquals(StoreOut.Message("Settings restored (record version 10)."), out.first())
        assertTrue(StoreOut.Send("INFO") in out) // everything read again
        s.startRestore()
        assertEquals(listOf(StoreOut.Message("Settings: SETTINGS: record", error = true)), s.feed("@@SETTINGS err record"))
    }

    @Test fun texts() {
        assertEquals("Every day", Texts.days(127))
        assertEquals("Weekdays", Texts.days(31))
        assertEquals("Weekend", Texts.days(96))
        assertEquals("Once", Texts.days(0))
        assertEquals("Mon, Wed, Fri", Texts.days(0b10101))
        assertNull(Texts.ring(RingState.IDLE))
        assertEquals("Alarm 2 is ringing", Texts.ring(RingState(RingState.Kind.RINGING, 2)))
        assertEquals("Alarm 1 snoozed until 07:09", Texts.ring(RingState(RingState.Kind.PAUSED, 1, "07:09")))
        assertEquals("Alarm 1 snoozed", Texts.ring(RingState(RingState.Kind.PAUSED, 1, "--:--")))
        val today = LocalDate.of(2026, 11, 15)
        assertEquals("Today, 07:00 (alarm 1)", Texts.next(NextAlarm(1, LocalDateTime.of(2026, 11, 15, 7, 0)), today))
        assertEquals("Tomorrow, 06:30", Texts.nextAt(NextAlarm(2, LocalDateTime.of(2026, 11, 16, 6, 30)), today))
        assertEquals("Sat 21 Nov, 09:05", Texts.nextAt(NextAlarm(2, LocalDateTime.of(2026, 11, 21, 9, 5)), today))
        assertEquals("No alarm set", Texts.next(NextAlarm.NONE, today))
        assertEquals("In sync", Texts.offset(-1))
        assertEquals("In sync", Texts.offset(1))
        assertEquals("2 s behind", Texts.offset(-2))
        assertEquals("12 s ahead", Texts.offset(12))
        assertEquals("3 min 5 s behind", Texts.offset(-185))
        assertEquals("2 h behind", Texts.offset(-7200))
        assertEquals("1 h 1 min ahead", Texts.offset(3665))
        assertEquals("07:05", Texts.time(7, 5, true))
        assertEquals("7:05 AM", Texts.time(7, 5, false))
        assertEquals("12:30 PM", Texts.time(12, 30, false))
        assertEquals("12:00 AM", Texts.time(0, 0, false))
        assertEquals("87 %, charging", Texts.battery(87, true))
        assertFalse(Texts.battery(null, false).contains("charging"))
    }

    @Test
    fun firmwareVersion() {
        assertEquals("1.273 (37815cc)", Texts.version("platform-v1-273-g37815cc"))
        assertEquals("1.273 (37815cc, modified)", Texts.version("platform-v1-273-g37815cc-dirty"))
        assertEquals("1.270 (8d9a2ac, modified, nobt)", Texts.version("platform-v1-270-g8d9a2ac-dirty-nobt"))
        assertEquals("2.0 (abc1234)", Texts.version("platform-v2-0-gabc1234"))
        assertEquals("8d9a2ac", Texts.version("8d9a2ac"))
        assertEquals("nogit", Texts.version("nogit"))
    }

    private fun newList(vararg inUse: Int, count: Int = 10): List<String> =
        (1..count).map { n ->
            val set = if (n in inUse) 1 else 0
            "@@ALARM n=$n on=$set time=%02d:00 days=31 sound=8 vol=39 snooze=9 times=0 set=$set".format(20 - n)
        }

    @Test fun tenAlarmsSortedByTimeAndFreeNumber() {
        val s = UnitStore()
        s.feed("@@INFO build=x alarms=1000000000")
        s.feed(*newList(1, 2, 5, 10).toTypedArray())
        assertEquals(10, s.state.alarmCount)
        assertEquals(10, s.state.alarms.size)
        assertEquals(listOf(10, 5, 2, 1), s.state.alarmsInUse().map { it.n }) // 10:00, 15:00, 18:00, 19:00
        assertEquals(3, s.state.freeAlarm())
        assertTrue(s.state.hasSnooze)
        assertEquals("10:00", s.state.alarmName(10))
        assertEquals(mapOf(10 to "10:00", 5 to "15:00", 2 to "18:00", 1 to "19:00"), s.state.alarmTimes(true))
        s.feed(*newList(1, 2, 3, 4, 5, 6, 7, 8, 9, 10).toTypedArray())
        assertNull(s.state.freeAlarm())
        assertEquals(10, s.state.alarmsInUse().size)
    }

    @Test fun olderFirmwareKeepsTwoAlarmsAndNoSnooze() {
        val s = UnitStore()
        s.feed(
            "@@INFO build=x alarms=10",
            "@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=39",
            "@@ALARM n=2 on=0 time=06:00 days=96 sound=0 vol=20",
            "@@ALARM state=idle next=1 2026-11-16 07:00",
        )
        assertEquals(2, s.state.alarmCount)
        assertFalse(s.state.hasSnooze)
        assertEquals(listOf(2, 1), s.state.alarmsInUse().map { it.n })
        assertNull(s.state.freeAlarm()) // "All 2 alarms are in use"
        val ring = RingState(RingState.Kind.RINGING, 1)
        assertTrue(s.state.canSnooze(ring))
        assertNull(s.state.snoozesLeft(ring))
        assertNull(Texts.snooze(s.state.alarms[1]!!))
        // an alarm number beyond the count never shows
        s.feed("@@ALARM n=3 on=0 time=07:00 days=31 sound=8 vol=39")
        assertEquals(2, s.state.alarmsInUse().size)
    }

    @Test fun snoozeOfferFollowsLengthAndTimes() {
        val s = UnitStore()
        s.feed("@@INFO build=x alarms=1000000000")
        s.feed(
            "@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=39 snooze=3 times=2 set=1",
            "@@ALARM n=2 on=1 time=08:00 days=31 sound=8 vol=39 snooze=0 times=0 set=1",
            "@@ALARM n=3 on=1 time=09:00 days=31 sound=8 vol=39 snooze=9 times=0 set=1",
        )
        val r1 = RingState(RingState.Kind.RINGING, 1, snoozed = 0)
        assertTrue(s.state.canSnooze(r1))
        assertEquals(2, s.state.snoozesLeft(r1))
        assertEquals(1, s.state.snoozesLeft(r1.copy(snoozed = 1)))
        assertTrue(s.state.canSnooze(r1.copy(snoozed = 1)))
        assertFalse(s.state.canSnooze(r1.copy(snoozed = 2))) // used up: Stop only
        assertFalse(s.state.canSnooze(RingState(RingState.Kind.RINGING, 2))) // snooze off
        val r3 = RingState(RingState.Kind.RINGING, 3, snoozed = 40)
        assertTrue(s.state.canSnooze(r3)) // no limit
        assertNull(s.state.snoozesLeft(r3))
        assertEquals("Snooze 3 min, 2 times", Texts.snooze(s.state.alarms[1]!!))
        assertEquals("Snooze off", Texts.snooze(s.state.alarms[2]!!))
        assertEquals("Snooze 9 min", Texts.snooze(s.state.alarms[3]!!))
    }

    @Test fun alarmTenRingingAndNext() {
        val s = UnitStore()
        s.feed(
            "@@ALARM n=10 on=1 time=06:30 days=31 sound=8 vol=39 snooze=9 times=0 set=1",
            "@@ALARM state=ringing 10 next=10 2026-11-17 06:30 snoozed=1",
        )
        assertEquals(RingState(RingState.Kind.RINGING, 10, snoozed = 1), s.state.ring)
        assertEquals(NextAlarm(10, LocalDateTime.of(2026, 11, 17, 6, 30)), s.state.next)
        assertEquals("06:30 alarm ringing", Texts.ring(s.state.ring, "06:30"))
        assertEquals("Alarm 10 is ringing", Texts.ring(s.state.ring))
        assertEquals("07:00 alarm snoozed until 07:09", Texts.ring(RingState(RingState.Kind.PAUSED, 7, "07:09"), "07:00"))
        assertEquals("07:00 alarm snoozed", Texts.ring(RingState(RingState.Kind.PAUSED, 7, "--:--"), "07:00"))
    }

    @Test fun noSnoozeErrorGivesAMessage() {
        val s = UnitStore()
        s.expect("ALARM", true, "Snoozed.")
        val m = messages(s.feed("@@ALARM err nosnooze"))
        assertEquals(1, m.size)
        assertTrue(m[0].error)
        assertEquals("No snoozes left: stop the alarm.", m[0].text)
        assertTrue(messages(s.feed("@@ALARM ok")).isEmpty()) // the "Snoozed." confirmation went with the error
    }

    @Test fun clearConfirmationShows() {
        val s = UnitStore()
        s.expect("ALARM", true, "Alarm 07:00 deleted.")
        assertEquals("Alarm 07:00 deleted.", messages(s.feed("@@ALARM ok")).single().text)
    }
}
