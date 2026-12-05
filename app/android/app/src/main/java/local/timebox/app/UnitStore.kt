package local.timebox.app

import java.time.Duration
import java.time.LocalDate
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.Locale

// The connected unit's state as the screens show it, built only from the unit's replies.
// Pure Kotlin (no Android), so the reply handling is unit tested.

/** Dim at night (plan 16 D9): [from] and [to] are minutes of the day. */
data class DimState(val auto: Boolean, val night: Int, val from: Int, val to: Int)

data class UnitState(
    val build: String? = null,
    val slot: String? = null,
    val trial: String? = null,
    val batteryPct: Int? = null,
    val batteryMv: Int? = null,
    val charging: Boolean = false,
    val volume: Int? = null,
    /** The brightness slider: the day level, or the current period's level while Dim at night is on. */
    val brightness: Int? = null,
    val hour12: Boolean? = null,
    val mode: String? = null,
    /** The unit's clock minus the phone's, in seconds, when INFO arrived; null: not known (or the unit has no time). */
    val clockOffset: Long? = null,
    val unitTimeSet: Boolean? = null,
    /** Null: a unit without per hour and minute colours ([legacyColour] then holds its preset 0..6). */
    val hourColour: ClockColour? = null,
    val minuteColour: ClockColour? = null,
    val legacyColour: Int? = null,
    val font: FontState? = null,
    val dim: DimState? = null,
    val face: FaceState? = null,
    val vis: VisState? = null,
    val loudness: Boolean? = null,
    /** Auto connect (plan 23); null: firmware without it (the switch is hidden). */
    val autoConnect: Boolean? = null,
    /** The device's classic Bluetooth address (plan 25); null: older firmware. */
    val classicAddress: String? = null,
    val musicDisp: String? = null,
    val holiday: HolidayState? = null,
    val alarms: Map<Int, AlarmState> = emptyMap(),
    /** How many alarms the device has (from INFO; 2 until it arrives and for older firmware). */
    val alarmCount: Int = 2,
    /** Null: no list (yet, or an older unit): sounds 0..12 as numbers. */
    val sounds: SoundList? = null,
    val ring: RingState = RingState.IDLE,
    val next: NextAlarm? = null,
) {
    val infoSeen: Boolean get() = build != null

    /** True when the device lists snooze settings (plan 24 firmware): older firmware has no snooze and no Delete. */
    val hasSnooze: Boolean get() = alarms.values.any { it.snooze != null }

    /** The alarms in use (every listed one on older firmware), earliest time first. */
    fun alarmsInUse(): List<AlarmState> =
        alarms.values.filter { it.n <= alarmCount && it.inUse }.sortedWith(compareBy({ it.hour }, { it.minute }, { it.n }))

    /** The lowest alarm number that is free; null when all are in use. */
    fun freeAlarm(): Int? = (1..alarmCount).firstOrNull { alarms[it]?.inUse != true }

    /** An alarm by its time ("07:30"), or "Alarm 3" when it is not known. */
    fun alarmName(n: Int, h24: Boolean = true): String =
        alarms[n]?.let { Texts.time(it.hour, it.minute, h24) } ?: "Alarm $n"

    /** Alarm number to time text for the alarms in use. */
    fun alarmTimes(h24: Boolean): Map<Int, String> =
        alarmsInUse().associate { it.n to Texts.time(it.hour, it.minute, h24) }

    /** Whether the Snooze button is offered for the ringing alarm: its snooze is on and not used up (always on older firmware). */
    fun canSnooze(r: RingState): Boolean {
        val a = alarms[r.n]
        val len = a?.snooze ?: return true
        return len > 0 && (a.times == 0 || r.snoozed < a.times)
    }

    /** The snoozes left for the ringing alarm; null when there is no limit (or it is not known). */
    fun snoozesLeft(r: RingState): Int? {
        val a = alarms[r.n] ?: return null
        return if (a.snooze == null || a.snooze == 0 || a.times == 0) null else (a.times - r.snoozed).coerceAtLeast(0)
    }
    val soundCount: Int get() = sounds?.count ?: 12
    val soundDefault: Int get() = sounds?.default ?: Protocol.SOUND_DEFAULT

    /** Picker texts for sounds 0..[soundCount]. */
    fun soundLabels(): List<String> = sounds?.labels() ?: (0..12).map { if (it == 0) "0 (beep)" else "$it" }

    fun soundName(n: Int): String = soundLabels().getOrNull(n) ?: "$n"

    /** Font names 0..count-1: the unit's name for the current one, the known names for the others. */
    fun fontNames(): List<String> {
        val f = font ?: return emptyList()
        return (0 until f.count).map { k -> if (k == f.n) f.name else Protocol.FONT_NAMES.getOrNull(k) ?: "font $k" }
    }

    fun faceNames(): List<String> {
        val f = face ?: return emptyList()
        return (0 until f.count).map { k -> if (k == f.n) f.name else Protocol.FACE_NAMES.getOrNull(k) ?: "face $k" }
    }

    fun visNames(): List<String> {
        val v = vis ?: return emptyList()
        return (0 until v.count).map { k -> if (k == v.style) v.name else Protocol.VIS_NAMES.getOrNull(k) ?: "style $k" }
    }

    /** The music display choices this unit has: "vis" only with a visualiser. */
    fun musicChoices(): List<String> =
        if ((vis?.count ?: 0) > 0) Protocol.MUSIC_DISPLAYS else Protocol.MUSIC_DISPLAYS.filter { it != "vis" }
}

/** What the store asks the app to do after a reply. */
sealed interface StoreOut {
    data class Send(val line: String) : StoreOut
    data class Message(val text: String, val error: Boolean = false) : StoreOut
    data class UnitName(val name: String) : StoreOut
    data class BackupMade(val hex: String) : StoreOut
}

/**
 * Feeds replies into a [UnitState] and keeps the bookkeeping of the queries in flight: the feature queries an
 * older unit does not answer (their errors stay unseen and their controls hidden), and the confirmations
 * expected for the user's commands (shown as a message when the reply comes).
 */
class UnitStore {
    var state = UnitState()
        private set

    private val probes = HashSet<String>() // reply words of the feature queries not answered yet
    private var soundsPending = false
    private var fontPending = false
    private val soundBuilder = SoundListBuilder()
    private var backupPending = false
    private var restorePending = false
    private val acks = ArrayDeque<Ack>()

    /** A confirmation to show when a reply with [word] comes ([okOnly]: only `@@<word> ok ...`). */
    private data class Ack(val word: String, val okOnly: Boolean, val text: String)

    /** Forgets everything: another unit. */
    fun reset() {
        state = UnitState()
        clearPending()
    }

    /** The link dropped: the values stay (shown disabled), the queries in flight are gone. */
    fun disconnected() {
        state = state.copy(ring = RingState.IDLE)
        clearPending()
    }

    private fun clearPending() {
        probes.clear()
        soundsPending = false
        fontPending = false
        backupPending = false
        restorePending = false
        acks.clear()
    }

    /**
     * The queries sent when the link is up. The time is synced too, but by [TimeboxViewModel.syncTime] at the start
     * of a phone second: sent here with the fraction cut off, it set the unit up to 1 s behind at every connect.
     */
    fun connectQueries(): List<String> {
        soundsPending = true
        state = state.copy(sounds = null)
        return listOf(Protocol.INFO, Protocol.ALARM_SOUNDS, Protocol.ALARM_READ) + fontAndFeatures()
    }

    /** Everything again (pull to refresh, after a restore). */
    fun refreshQueries(): List<String> = listOf(Protocol.INFO, Protocol.ALARM_READ) + fontAndFeatures()

    private fun fontAndFeatures(): List<String> {
        fontPending = true
        probes.addAll(listOf("FACE", "VIS", "LOUDNESS", "HOLIDAY"))
        return listOf(Protocol.FONT_READ, Protocol.FACE_READ, Protocol.VIS_READ, Protocol.LOUDNESS_READ,
            Protocol.HOLIDAY_READ, Protocol.SETTINGS_READ) // SETTINGS for the music display
    }

    /** The feature queries' time is up: errors from now on are shown. */
    fun probesTimedOut() = probes.clear()

    /** Shows [text] when the reply to the command just sent arrives. */
    fun expect(word: String, okOnly: Boolean, text: String) { acks.addLast(Ack(word, okOnly, text)) }

    fun startBackup() { backupPending = true }
    fun startRestore() { restorePending = true }

    /** One reply; [phoneNow] is the phone's clock when it arrived. */
    fun onReply(r: Reply, phoneNow: LocalDateTime): List<StoreOut> {
        val out = ArrayList<StoreOut>()
        val err = Protocol.errorText(r)
        if (r.word == "SOUNDS" || r.word == "SOUND") {
            soundsPending = false
            soundBuilder.feed(r)?.let { state = state.copy(sounds = it) }
            return out
        }
        if (err != null) {
            if (r.word == "ALARM" && r.args == listOf("err", "nosnooze")) {
                dropAck("ALARM")
                out.add(StoreOut.Message("No snoozes left: stop the alarm.", error = true))
                return out
            }
            if (soundsPending) { soundsPending = false; return out } // older firmware: no ALARM SOUNDS
            if (fontPending && (r.word == "FONT" || r.word == "ERR")) { fontPending = false; return out }
            if (probes.remove(r.word) || (r.word == "ERR" && probes.isNotEmpty() && probes.remove(probes.first()))) return out
            if (backupPending || restorePending) {
                backupPending = false
                restorePending = false
                out.add(StoreOut.Message("Settings: $err", error = true))
                return out
            }
            dropAck(r.word)
            out.add(StoreOut.Message("Device error: $err", error = true))
            return out
        }
        ackFor(r)?.let { out.add(StoreOut.Message(it)) }
        apply(r, phoneNow, out)
        return out
    }

    /** The first expected confirmation this reply answers, removed from the queue. */
    private fun ackFor(r: Reply): String? {
        val a = acks.firstOrNull { it.word == r.word && (!it.okOnly || r.args.firstOrNull() == "ok") } ?: return null
        acks.remove(a)
        return a.text
    }

    /** An error answered the command: its confirmation goes (a holiday's errors come as `@@ALARM err`). */
    private fun dropAck(word: String) {
        val a = acks.firstOrNull { it.word == word }
            ?: if (word == "ERR" || word == "ALARM") acks.firstOrNull() else null
        a?.let { acks.remove(it) }
    }

    private fun apply(r: Reply, phoneNow: LocalDateTime, out: MutableList<StoreOut>) {
        Protocol.parseFace(r)?.let { probes.remove("FACE"); state = state.copy(face = it); return }
        Protocol.parseVis(r)?.let { probes.remove("VIS"); state = state.copy(vis = it); return }
        Protocol.parseLoudness(r)?.let { probes.remove("LOUDNESS"); state = state.copy(loudness = it); return }
        Protocol.parseAutoConnect(r)?.let { state = state.copy(autoConnect = it); return }
        Protocol.parseHoliday(r)?.let { probes.remove("HOLIDAY"); state = state.copy(holiday = it); return }
        if (r.word == "SETTINGS") {
            Protocol.parseSettingsDump(r)?.let { hex ->
                if (backupPending) { backupPending = false; out.add(StoreOut.BackupMade(hex)) }
                return
            }
            Protocol.parseSettingsLoaded(r)?.let { v ->
                if (restorePending) {
                    restorePending = false
                    out.add(StoreOut.Message("Settings restored (record version $v)."))
                    refreshQueries().forEach { out.add(StoreOut.Send(it)) }
                }
                return
            }
        }
        Protocol.parseMusicDisp(r)?.let { state = state.copy(musicDisp = it); return }
        Protocol.parseRingState(r)?.let { ring ->
            state = state.copy(ring = ring, next = Protocol.parseNextAlarm(r) ?: state.next)
            return
        }
        Protocol.parseAlarm(r)?.let { a -> if (a.n in 1..Protocol.ALARMS_MAX) state = state.copy(alarms = state.alarms + (a.n to a)); return }
        Protocol.parseColour(r)?.let { state = state.copy(hourColour = it.hour, minuteColour = it.minute); return }
        Protocol.parseFont(r)?.let { fontPending = false; state = state.copy(font = it); return }
        Protocol.parseBright(r)?.let { b ->
            state = state.copy(
                dim = DimState(b.auto, b.night, b.from, b.to),
                brightness = if (b.auto) b.now else b.day, // with it on, the slider is the current period's level
            )
            return
        }
        Protocol.parseOkNumber(r, "BRIGHT")?.let { state = state.copy(brightness = it); return }
        Protocol.parseOkNumber(r, "VOLUME")?.let { state = state.copy(volume = it); return }
        Protocol.parseOkNumber(r, "HOUR12")?.let { state = state.copy(hour12 = it == 1); return }
        Protocol.parseMode(r)?.let { state = state.copy(mode = it); return }
        Protocol.parseInfo(r)?.let { applyInfo(it, phoneNow, out) }
    }

    private fun applyInfo(i: Info, phoneNow: LocalDateTime, out: MutableList<StoreOut>) {
        val unitTime = Protocol.parseUnitTime(i.time)
        var s = state.copy(
            build = i.build,
            slot = i.slot,
            trial = i.trial,
            batteryPct = i.pct,
            batteryMv = i.mv,
            charging = i.charging,
            volume = i.volume ?: state.volume,
            brightness = i.brightness ?: state.brightness,
            hour12 = i.hour12 ?: state.hour12,
            mode = i.mode.takeIf { it != "?" } ?: state.mode,
            clockOffset = unitTime?.let { Texts.clockOffset(it, phoneNow) },
            unitTimeSet = unitTime != null,
            legacyColour = i.colour,
            autoConnect = i.autoConnect,
            classicAddress = i.bd,
            alarmCount = i.alarmCount,
        )
        val hc = i.hourColour
        val mc = i.minuteColour
        if (hc != null && mc != null) s = s.copy(hourColour = hc, minuteColour = mc)
        val f = s.font
        if (f != null && i.font != null && i.font in 0 until f.count && i.font != f.n) {
            s = s.copy(font = FontState(i.font, Protocol.FONT_NAMES.getOrNull(i.font) ?: "font ${i.font}", f.count))
        }
        val night = i.nightBright
        val from = i.nightFrom
        val to = i.nightTo
        if (i.brightAuto != null && night != null && from != null && to != null) {
            s = s.copy(dim = DimState(i.brightAuto, night, from, to))
            // the slider is the level of the current period: ask what the display heads for
            if (i.brightAuto) out.add(StoreOut.Send("BRIGHT AUTO"))
        }
        state = s
        i.name?.let { out.add(StoreOut.UnitName(it)) }
    }
}

/** Texts for the screens, kept apart from Android so they can be tested. */
object Texts {
    private val DAY_SHORT = listOf("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
    private val NEXT_FORMAT = DateTimeFormatter.ofPattern("EEE d MMM", Locale.ENGLISH)
    private val BUILD_ID = Regex("""^platform-v(\d+)-(\d+)-g([0-9a-f]+)((?:-[a-z]+)*)$""")

    /**
     * The firmware's build id as a version like the app's: `platform-v1-273-g37815cc` is
     * "1.273 (37815cc)", `-dirty` adds "modified" and other suffixes (`-nobt`, `-maint`) are named;
     * anything else is shown as it is.
     */
    fun version(build: String): String {
        val m = BUILD_ID.find(build) ?: return build
        val (major, count, hash, rest) = m.destructured
        val notes = rest.split('-').filter { it.isNotEmpty() }.map { if (it == "dirty") "modified" else it }
        return "$major.$count (" + (listOf(hash) + notes).joinToString(", ") + ")"
    }

    /** The days of an alarm: "Every day", "Weekdays", "Weekend", "Once" or "Mon, Wed, Fri". */
    fun days(mask: Int): String = when (mask) {
        Protocol.DAYS_EVERY -> "Every day"
        Protocol.DAYS_WEEKDAYS -> "Weekdays"
        Protocol.DAYS_WEEKEND -> "Weekend"
        Protocol.DAYS_ONCE -> "Once"
        else -> (0..6).filter { Protocol.dayOn(mask, it) }.joinToString(", ") { DAY_SHORT[it] }
    }

    /** The ringing card's line; null when nothing rings. [time] names the alarm by its time ("07:30 alarm ringing"). */
    fun ring(r: RingState, time: String? = null): String? {
        val untilText = if (r.until == null || r.until == "--:--") "" else " until ${r.until}"
        return when (r.kind) {
            RingState.Kind.IDLE -> null
            RingState.Kind.RINGING -> if (time != null) "$time alarm ringing" else "Alarm ${r.n} is ringing"
            RingState.Kind.PAUSED -> (if (time != null) "$time alarm" else "Alarm ${r.n}") + " snoozed" + untilText
        }
    }

    /** An alarm's snooze for its card: "Snooze off", "Snooze 9 min", "Snooze 9 min, 3 times"; null on older firmware. */
    fun snooze(a: AlarmState): String? {
        val len = a.snooze ?: return null
        if (len == 0) return "Snooze off"
        return "Snooze $len min" + when (a.times) { 0 -> ""; 1 -> ", once"; else -> ", ${a.times} times" }
    }

    /** When the next alarm rings: "Sat 21 Nov, 09:05", "Today, 07:00", "Tomorrow, 06:30"; null when none will. */
    fun nextAt(n: NextAlarm, today: LocalDate): String? {
        val at = n.at ?: return null
        val day = when (at.toLocalDate()) {
            today -> "Today"
            today.plusDays(1) -> "Tomorrow"
            else -> NEXT_FORMAT.format(at)
        }
        return "$day, %02d:%02d".format(at.hour, at.minute)
    }

    /** "Sat 21 Nov, 09:05 (alarm 2)" or "No alarm set". */
    fun next(n: NextAlarm, today: LocalDate): String = nextAt(n, today)?.let { "$it (alarm ${n.n})" } ?: "No alarm set"

    /**
     * The unit's clock minus the phone's, to the nearest second. The unit reports whole seconds (cut, not
     * rounded), so when [phoneNow] was read its clock was somewhere in the reported second: the middle of it is
     * the best guess. (Rounding the plain difference down showed a unit in step with the phone 1 s behind.)
     */
    fun clockOffset(unit: LocalDateTime, phoneNow: LocalDateTime): Long =
        Math.round((Duration.between(phoneNow, unit).toMillis() + 500) / 1000.0)

    /** How far the unit's clock is from the phone's: "In sync", "12 s ahead", "3 min 5 s behind". */
    fun offset(seconds: Long): String {
        val a = Math.abs(seconds)
        if (a <= 1) return "In sync" // one reply cannot tell the unit's clock closer than this
        val dir = if (seconds > 0) "ahead" else "behind"
        val text = when {
            a < 60 -> "$a s"
            a < 3600 -> "${a / 60} min" + if (a % 60 != 0L) " ${a % 60} s" else ""
            a < 86_400 -> "${a / 3600} h" + if (a % 3600 / 60 != 0L) " ${a % 3600 / 60} min" else ""
            else -> "${a / 86_400} days"
        }
        return "$text $dir"
    }

    /** "87 %", "87 %, charging", "?" */
    fun battery(pct: Int?, charging: Boolean): String =
        (pct?.let { "$it %" } ?: "?") + if (charging) ", charging" else ""

    /** An hour and minute as the phone shows times. */
    fun time(hour: Int, minute: Int, h24: Boolean): String {
        if (h24) return "%02d:%02d".format(hour, minute)
        val h = if (hour % 12 == 0) 12 else hour % 12
        return "%d:%02d %s".format(h, minute, if (hour < 12) "AM" else "PM")
    }
}
