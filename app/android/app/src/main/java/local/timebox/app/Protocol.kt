package local.timebox.app

import java.time.Instant
import java.time.LocalDate
import java.time.LocalDateTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.DateTimeParseException
import java.util.Locale

// The speaker's text protocol (plan 13 sections 3.2 and 4). Pure Kotlin, unit tested.

/** One reply line: `@@WORD arg key=value ...`. */
data class Reply(
    val word: String,
    val fields: Map<String, String>,
    val args: List<String>,
    val raw: String,
) {
    fun int(key: String): Int? = fields[key]?.toIntOrNull()
}

data class Info(
    val build: String,
    val slot: String,
    val trial: String,
    val mv: Int?,
    val pct: Int?,
    val charging: Boolean,
    val volume: Int?,
    val brightness: Int?,
    val hour12: Boolean?,
    val colour: Int?,
    val mode: String,
    val time: String,
    val alarms: String,
    val hourColour: ClockColour? = null, // null: older firmware (no `hourc=`)
    val minuteColour: ClockColour? = null,
    val font: Int? = null,
    val name: String? = null,
    // automatic brightness (plan 16 D9); null: older firmware (no `bauto=`). Times are minutes of the day.
    val brightAuto: Boolean? = null,
    val nightBright: Int? = null,
    val nightFrom: Int? = null,
    val nightTo: Int? = null,
    // auto connect (plan 23); null: older firmware (no `autoconn=`)
    val autoConnect: Boolean? = null,
    // the classic Bluetooth address (plan 25 `bd=02:00:00:01:21:10`); null: older firmware
    val bd: String? = null,
) {
    /** How many alarms the device has: one digit per alarm in `alarms=`; 2 for older firmware (no field). */
    val alarmCount: Int get() = if (alarms.isEmpty()) 2 else alarms.length.coerceIn(1, Protocol.ALARMS_MAX)
}

/** A clock colour: automatic (by the hour) when [rgb] is null, else 0xRRGGBB. */
data class ClockColour(val rgb: Int?) {
    val isAuto: Boolean get() = rgb == null

    /** The text the unit uses: `auto` or six upper case hex digits. */
    fun text(): String = rgb?.let { Colours.toHex(it) } ?: "auto"

    companion object {
        val AUTO = ClockColour(null)

        /** Parses `auto` or `RRGGBB`; null for anything else. */
        fun parse(text: String?): ClockColour? {
            if (text == null) return null
            if (text.equals("auto", ignoreCase = true)) return AUTO
            return Colours.parseHex(text)?.let { ClockColour(it) }
        }
    }
}

/** `@@COLOUR ok hour=<auto|RRGGBB> minute=<auto|RRGGBB>`. */
data class ColourState(val hour: ClockColour, val minute: ClockColour)

/** `@@FONT font=<n> name=<name> count=<n>`. */
data class FontState(val n: Int, val name: String, val count: Int)

/**
 * `@@BRIGHT auto=<0|1> day=<n> night=<n> from=<HHMM> to=<HHMM> now=<n>`: the automatic brightness
 * (plan 16 D9). [from] and [to] are minutes of the day; [now] is the level the display heads for.
 */
data class BrightState(val auto: Boolean, val day: Int, val night: Int, val from: Int, val to: Int, val now: Int)

/** `@@FACE face=<n> name=<name> count=<n> night=<0|1>` (plan 21). */
data class FaceState(val n: Int, val name: String, val count: Int, val night: Boolean)

/** `@@VIS style=<n> name=<name> count=<n> colour=<rainbow|clock>` (plan 21). */
data class VisState(val style: Int, val name: String, val count: Int, val rainbow: Boolean)

/**
 * `@@HOLIDAY from=<date> to=<date> alarms=<n>[,<n>...]` or `@@HOLIDAY off` (plan 21, 24): [from] and [to] are null
 * for "off". [alarms] is a mask: bit 0 alarm 1, bit 1 alarm 2, up to bit 9 alarm 10.
 */
data class HolidayState(val from: LocalDate?, val to: LocalDate?, val alarms: Int) {
    val off: Boolean get() = from == null || to == null

    /** True when the period is not over yet on [today] and covers alarm [n]. */
    fun pausesAlarm(n: Int, today: LocalDate): Boolean =
        !off && to!! >= today && n in 1..Protocol.ALARMS_MAX && (alarms shr (n - 1)) and 1 == 1
}

/** One stored settings backup: the unit's name, when it was made (epoch seconds) and the record as hex. */
data class Backup(val unit: String, val at: Long, val hex: String) {
    /** For the restore list: `TimeBox-Dev-2110, 15 Nov 13:40`. */
    fun label(zone: ZoneId = ZoneId.systemDefault()): String =
        unit + ", " + DateTimeFormatter.ofPattern("d MMM HH:mm", Locale.ENGLISH).format(Instant.ofEpochSecond(at).atZone(zone))
}

/** The stored backups (any unit's), kept apart from Android so they can be tested. */
object BackupList {
    const val MAX = 30 // the oldest go first

    /** One backup per line: epoch seconds, a tab, the unit's name, a tab, the hex. */
    fun encode(list: List<Backup>): String =
        list.joinToString("\n") { it.at.toString() + "\t" + it.unit.replace(Regex("[\\t\\n\\r]"), " ") + "\t" + it.hex }

    /** Newest first; lines that are not a backup are left out. */
    fun decode(text: String?): List<Backup> {
        if (text.isNullOrEmpty()) return emptyList()
        val out = ArrayList<Backup>()
        for (line in text.split("\n")) {
            val parts = line.split("\t")
            if (parts.size != 3) continue
            val at = parts[0].toLongOrNull() ?: continue
            if (!Protocol.isHex(parts[2])) continue
            val b = Backup(parts[1].ifBlank { "Timebox" }, at, parts[2])
            if (b !in out) out.add(b)
        }
        return out.sortedByDescending { it.at }
    }

    /** Adds a backup (newest first), keeping at most [MAX]. */
    fun add(list: List<Backup>, b: Backup): List<Backup> =
        (list.filter { it != b } + b).sortedByDescending { it.at }.take(MAX)

    fun remove(list: List<Backup>, b: Backup): List<Backup> = list.filter { it != b }
}

/** A unit the app knows: its name (like `TimeBox-Dev-2110`) and Bluetooth address. */
data class KnownUnit(val name: String, val address: String)

/** The list of known units, kept apart from Android so it can be tested. Units are told apart by address. */
object UnitList {
    /** One unit per line: address, a tab, the name. */
    fun encode(units: List<KnownUnit>): String =
        units.joinToString("\n") { it.address + "\t" + it.name.replace(Regex("[\\t\\n\\r]"), " ") }

    fun decode(text: String?): List<KnownUnit> {
        if (text.isNullOrEmpty()) return emptyList()
        val out = ArrayList<KnownUnit>()
        for (line in text.split("\n")) {
            val tab = line.indexOf('\t')
            if (tab <= 0) continue
            val addr = line.substring(0, tab).uppercase()
            if (out.none { it.address == addr }) out.add(KnownUnit(line.substring(tab + 1).ifBlank { "Timebox" }, addr))
        }
        return out
    }

    /** Adds a unit, or updates the name of the one with the same address (a real name beats "(no name)"). */
    fun add(units: List<KnownUnit>, unit: KnownUnit): List<KnownUnit> {
        val addr = unit.address.uppercase()
        val i = units.indexOfFirst { it.address == addr }
        val u = KnownUnit(unit.name, addr)
        return when {
            i < 0 -> units + u
            unit.name == "(no name)" || unit.name.isBlank() -> units
            else -> units.toMutableList().also { it[i] = u }
        }
    }

    fun remove(units: List<KnownUnit>, address: String): List<KnownUnit> =
        units.filter { it.address != address.uppercase() }

    fun nameOf(units: List<KnownUnit>, address: String?): String? =
        units.firstOrNull { it.address == address?.uppercase() }?.name
}

object Colours {
    /** The six presets of the unit's own menu, in the order of `COLOUR 1..6`. */
    val PRESETS: List<Pair<String, Int>> = listOf(
        "White" to 0xFFFFFF,
        "Red" to 0xFF0000,
        "Green" to 0x00FF00,
        "Blue" to 0x0060FF,
        "Yellow" to 0xFFC800,
        "Cyan" to 0x00FFFF,
    )

    fun toHex(rgb: Int): String = "%06X".format(rgb and 0xFFFFFF)

    /** Exactly six hex digits (no `#`); null otherwise. */
    fun parseHex(text: String): Int? =
        if (text.length == 6 && text.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }) text.toInt(16) else null

    /** Hue 0..360, saturation 0..100, brightness 0..100 to 0xRRGGBB. */
    fun hsvToRgb(h: Int, s: Int, v: Int): Int {
        val hh = ((h % 360) + 360) % 360 / 60.0
        val ss = s.coerceIn(0, 100) / 100.0
        val vv = v.coerceIn(0, 100) / 100.0
        val c = vv * ss
        val x = c * (1 - Math.abs(hh % 2 - 1))
        val m = vv - c
        val (r, g, b) = when (hh.toInt()) {
            0 -> Triple(c, x, 0.0)
            1 -> Triple(x, c, 0.0)
            2 -> Triple(0.0, c, x)
            3 -> Triple(0.0, x, c)
            4 -> Triple(x, 0.0, c)
            else -> Triple(c, 0.0, x)
        }
        fun ch(d: Double) = Math.round((d + m) * 255).toInt().coerceIn(0, 255)
        return (ch(r) shl 16) or (ch(g) shl 8) or ch(b)
    }

    /** 0xRRGGBB to (hue 0..359, saturation 0..100, brightness 0..100). */
    fun rgbToHsv(rgb: Int): Triple<Int, Int, Int> {
        val r = (rgb shr 16 and 0xFF) / 255.0
        val g = (rgb shr 8 and 0xFF) / 255.0
        val b = (rgb and 0xFF) / 255.0
        val max = maxOf(r, g, b)
        val d = max - minOf(r, g, b)
        val h = when {
            d == 0.0 -> 0.0
            max == r -> 60 * (((g - b) / d + 6) % 6)
            max == g -> 60 * ((b - r) / d + 2)
            else -> 60 * ((r - g) / d + 4)
        }
        val s = if (max == 0.0) 0.0 else d / max
        return Triple(Math.round(h).toInt() % 360, Math.round(s * 100).toInt(), Math.round(max * 100).toInt())
    }
}

data class AlarmState(
    val n: Int,
    val on: Boolean,
    val hour: Int,
    val minute: Int,
    val days: Int,
    val sound: Int,
    val volume: Int,
    /** False: a free alarm (`set=0`). Older firmware has no `set=`: every listed alarm is in use. */
    val inUse: Boolean = true,
    /** Snooze length in minutes, 0 = off; null: older firmware without snooze (no controls). */
    val snooze: Int? = null,
    /** How many snoozes are allowed, 0 = no limit. */
    val times: Int = 0,
)

/**
 * The ring state of `@@ALARM state=...` (plan 18 R4): nothing rings, alarm [n] rings, or it pauses (a snooze
 * or between unanswered rings) until [until] (`HH:MM`, `--:--` without a valid time). [snoozed]: the snoozes used
 * in this ring sequence (`snoozed=<k>`, 0 when the firmware does not say).
 */
data class RingState(val kind: Kind, val n: Int = 0, val until: String? = null, val snoozed: Int = 0) {
    enum class Kind { IDLE, RINGING, PAUSED }

    companion object {
        val IDLE = RingState(Kind.IDLE)
    }
}

/** The alarm that rings next ([n] 1..10, at [at]); [NONE] when no alarm will ring. */
data class NextAlarm(val n: Int, val at: LocalDateTime?) {
    companion object {
        val NONE = NextAlarm(0, null)
    }
}

data class Sound(val n: Int, val entry: Int, val bytes: Int, val name: String)

/** The alarm sounds the unit reported; sound 0 is always the beep. */
data class SoundList(val count: Int, val default: Int, val source: String, val sounds: List<Sound>) {
    /** Picker texts for sounds 0..count. */
    fun labels(): List<String> = listOf("0 (beep)") + sounds.map { "${it.n} ${it.name}" }
}

/** Collects `@@SOUNDS` and `@@SOUND` lines; gives the list once all lines have arrived. */
class SoundListBuilder {
    private var count = 0
    private var default = 0
    private var source = ""
    private var active = false
    private val sounds = ArrayList<Sound>()

    fun feed(r: Reply): SoundList? {
        when (r.word) {
            "SOUNDS" -> {
                sounds.clear()
                val c = r.int("count")
                val d = r.int("default")
                active = c != null && d != null && c in 1..Protocol.SOUND_MAX && d in 0..c
                if (active) { count = c!!; default = d!!; source = r.fields["list"] ?: "" }
            }
            "SOUND" -> {
                if (!active) return null
                val i = r.int("n") ?: return null
                if (i != sounds.size + 1 || i > count) return null
                val name = r.raw.substringAfter("name=", "").trim().ifEmpty { "sound $i" }
                sounds.add(Sound(i, r.int("entry") ?: 0, r.int("bytes") ?: 0, name))
                if (sounds.size == count) {
                    active = false
                    return SoundList(count, default, source, sounds.toList())
                }
            }
        }
        return null
    }
}

object Protocol {
    const val SOUND_MAX = 32
    const val ALARMS_MAX = 10 // plan 24; older firmware has 2 (see Info.alarmCount)
    const val SNOOZE_MAX = 60
    const val TIMES_MAX = 15
    const val ALARMS_ALL = (1 shl ALARMS_MAX) - 1
    const val FONT_MAX = 15

    /** Names of fonts 0..4 (the unit only reports the current one). */
    val FONT_NAMES = listOf("classic", "bold", "slim", "rounded", "segment")

    /** Names of the clock faces and visualiser styles in the firmware's order (the replies give the current one and the count). */
    val FACE_NAMES = listOf("digits", "seconds", "date", "analogue", "binary", "night")
    val VIS_NAMES = listOf("bars", "mirror", "meter", "waterfall", "pulse", "wave",
        "sunburst", "fire", "sparks", "ripples", "scope", "equaliser")
    const val FACE_MAX = 5 // CMD_FACE_MAX in the firmware
    const val VIS_MAX = 11 // CMD_VIS_MAX in the firmware
    const val SOUND_DEFAULT = 8
    const val VOLUME_DEFAULT = 39 // the unit's alarm default (15 before the firmware's plan 17 curve)
    const val DAYS_EVERY = 127
    const val DAYS_WEEKDAYS = 31
    const val DAYS_WEEKEND = 96
    const val DAYS_ONCE = 0

    /** Parses one reply line; null when it does not start with `@@`. */
    fun parseReply(line: String): Reply? {
        val text = line.trim()
        if (!text.startsWith("@@")) return null
        val tokens = text.substring(2).split(Regex("\\s+")).filter { it.isNotEmpty() }
        if (tokens.isEmpty()) return null
        val fields = LinkedHashMap<String, String>()
        val args = ArrayList<String>()
        for (t in tokens.drop(1)) {
            val eq = t.indexOf('=')
            if (eq > 0) fields[t.substring(0, eq)] = t.substring(eq + 1) else args.add(t)
        }
        return Reply(tokens[0].uppercase(), fields, args, text)
    }

    fun parseInfo(r: Reply): Info? {
        if (r.word != "INFO") return null
        val f = r.fields
        return Info(
            build = f["build"] ?: "?",
            slot = f["slot"] ?: "?",
            trial = f["trial"] ?: "?",
            mv = r.int("bat"),
            pct = r.int("pct"),
            charging = f["charging"] == "1" || f["chg"] == "1",
            volume = r.int("vol"),
            brightness = r.int("bright"),
            hour12 = f["hour12"]?.let { it == "1" },
            colour = r.int("colour"),
            mode = f["mode"] ?: "?",
            time = f["time"] ?: "none",
            alarms = f["alarms"] ?: "",
            hourColour = ClockColour.parse(f["hourc"]),
            minuteColour = ClockColour.parse(f["minc"]),
            font = r.int("font"),
            name = f["name"]?.takeIf { it.isNotBlank() },
            brightAuto = f["bauto"]?.let { it == "1" },
            nightBright = r.int("bnight"),
            nightFrom = parseHhmm(f["bfrom"]),
            nightTo = parseHhmm(f["bto"]),
            autoConnect = parseFlag(f["autoconn"]),
            bd = f["bd"]?.takeIf { BD_ADDRESS.matches(it) }?.uppercase(),
        )
    }

    private val BD_ADDRESS = Regex("""[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}""")

    /** `1` or `0` to true or false; null for anything else (or no field). */
    private fun parseFlag(text: String?): Boolean? = when (text) { "1" -> true; "0" -> false; else -> null }

    /** `HHMM` (four digits) to minutes of the day; null when it is not a time of day. */
    fun parseHhmm(text: String?): Int? {
        if (text == null || text.length != 4 || !text.all { it in '0'..'9' }) return null
        val h = text.substring(0, 2).toInt()
        val m = text.substring(2).toInt()
        return if (h in 0..23 && m in 0..59) h * 60 + m else null
    }

    /** Minutes of the day to `HHMM`, as the commands take them. */
    fun hhmm(minutes: Int): String = "%02d%02d".format(minutes / 60, minutes % 60)

    /** Minutes of the day to `HH:MM`, for the screen. */
    fun clockText(minutes: Int): String = "%02d:%02d".format(minutes / 60, minutes % 60)

    /** `@@BRIGHT auto=1 day=9 night=1 from=2200 to=0700 now=1`; null for `@@BRIGHT ok <n>`, errors and bad fields. */
    fun parseBright(r: Reply): BrightState? {
        if (r.word != "BRIGHT") return null
        val auto = r.fields["auto"] ?: return null
        if (auto != "0" && auto != "1") return null
        val day = r.int("day") ?: return null
        val night = r.int("night") ?: return null
        val now = r.int("now") ?: return null
        if (day !in 1..15 || night !in 1..15 || now !in 1..15) return null
        return BrightState(
            auto = auto == "1",
            day = day,
            night = night,
            from = parseHhmm(r.fields["from"]) ?: return null,
            to = parseHhmm(r.fields["to"]) ?: return null,
            now = now,
        )
    }

    /** `@@COLOUR ok hour=... minute=...`; null for an older unit's reply without the two fields. */
    fun parseColour(r: Reply): ColourState? {
        if (r.word != "COLOUR") return null
        val h = ClockColour.parse(r.fields["hour"]) ?: return null
        val m = ClockColour.parse(r.fields["minute"]) ?: return null
        return ColourState(h, m)
    }

    /** `@@FONT font=2 name=rounded count=5`; null for errors and other lines. */
    fun parseFont(r: Reply): FontState? {
        if (r.word != "FONT") return null
        val n = r.int("font") ?: return null
        val count = r.int("count") ?: return null
        if (count < 1 || n !in 0 until count) return null
        return FontState(n, r.fields["name"] ?: FONT_NAMES.getOrNull(n) ?: "font $n", count)
    }

    private val DATE_SHORT = DateTimeFormatter.ofPattern("d MMM", Locale.ENGLISH)
    private val DATE_LONG = DateTimeFormatter.ofPattern("d MMM yyyy", Locale.ENGLISH)

    /** `d MMM`, as in "24 Dec". */
    fun dateShort(d: LocalDate): String = DATE_SHORT.format(d)
    fun dateLong(d: LocalDate): String = DATE_LONG.format(d)

    /** `YYYY-MM-DD` only; null otherwise (also for a day that does not exist). */
    fun parseDate(text: String?): LocalDate? {
        if (text == null || !Regex("""\d{4}-\d\d-\d\d""").matches(text)) return null
        return try { LocalDate.parse(text) } catch (e: DateTimeParseException) { null }
    }

    /**
     * The alarms of a holiday reply to the mask (bit n-1 for alarm n): the new list `1,3,10` (ascending), or the
     * older words `1`, `2` and `12` (alarms 1 and 2); null for anything else.
     */
    fun parseAlarmMask(text: String?): Int? {
        if (text == null) return null
        if (text == "12") return 3
        var mask = 0
        var last = 0
        for (part in text.split(",")) {
            if (part.isEmpty() || !part.all { it in '0'..'9' }) return null
            val n = part.toIntOrNull() ?: return null
            if (n !in 1..ALARMS_MAX || n <= last) return null
            mask = mask or (1 shl (n - 1))
            last = n
        }
        return mask
    }

    /** The numbers of the alarms in a holiday [mask], ascending. */
    fun maskAlarms(mask: Int): List<Int> = (1..ALARMS_MAX).filter { (mask shr (it - 1)) and 1 == 1 }

    /** `@@HOLIDAY from=2026-12-24 to=2027-01-02 alarms=12` or `@@HOLIDAY off`; null for errors and bad fields. */
    fun parseHoliday(r: Reply): HolidayState? {
        if (r.word != "HOLIDAY") return null
        if (r.fields.isEmpty() && r.args == listOf("off")) return HolidayState(null, null, ALARMS_ALL)
        val from = parseDate(r.fields["from"]) ?: return null
        val to = parseDate(r.fields["to"]) ?: return null
        if (to < from) return null
        return HolidayState(from, to, parseAlarmMask(r.fields["alarms"]) ?: return null)
    }

    /**
     * The holiday line of the Alarms tab: "Alarms paused from 24 Dec to 2 Jan (alarms 1 and 2)" or "No holiday".
     * With [times] (alarm number to its time text) the alarms are named by time: "(07:00 and 08:30)".
     */
    fun holidayText(h: HolidayState, today: LocalDate, times: Map<Int, String> = emptyMap()): String {
        val to = h.to
        val from = h.from
        if (h.off || from == null || to == null || to < today) return "No holiday"
        val nums = maskAlarms(h.alarms)
        // in the order of [times] (the caller's alarms sorted by time), not by alarm number
        val named = times.filterKeys { it in nums }.values.toList()
        val which = when {
            named.isNotEmpty() -> joinAnd(named)
            nums.size == 1 -> "alarm ${nums[0]}"
            else -> "alarms " + joinAnd(nums.map { it.toString() })
        }
        return "Alarms paused from ${dateShort(from)} to ${dateShort(to)} ($which)"
    }

    private fun joinAnd(items: List<String>): String =
        if (items.size < 2) items.joinToString("") else items.dropLast(1).joinToString(", ") + " and " + items.last()

    /** `@@FACE face=3 name=analogue count=6 night=1`; null for errors and bad fields. */
    fun parseFace(r: Reply): FaceState? {
        if (r.word != "FACE") return null
        val n = r.int("face") ?: return null
        val count = r.int("count") ?: return null
        val night = r.fields["night"] ?: return null
        if (count < 1 || n !in 0 until count || (night != "0" && night != "1")) return null
        return FaceState(n, r.fields["name"] ?: "face $n", count, night == "1")
    }

    /** `@@VIS style=2 name=meter count=6 colour=rainbow`; null for errors and bad fields. */
    fun parseVis(r: Reply): VisState? {
        if (r.word != "VIS") return null
        val n = r.int("style") ?: return null
        val count = r.int("count") ?: return null
        val colour = r.fields["colour"] ?: return null
        if (count < 1 || n !in 0 until count || (colour != "rainbow" && colour != "clock")) return null
        return VisState(n, r.fields["name"] ?: "style $n", count, colour == "rainbow")
    }

    /** `@@LOUDNESS on|off`; null for errors and anything else. */
    fun parseLoudness(r: Reply): Boolean? {
        if (r.word != "LOUDNESS" || r.args.size != 1) return null
        return when (r.args[0]) { "on" -> true; "off" -> false; else -> null }
    }

    /** `@@AUTOCONN on|off` (plan 23); null for errors and anything else. */
    fun parseAutoConnect(r: Reply): Boolean? {
        if (r.word != "AUTOCONN" || r.args.size != 1) return null
        return when (r.args[0]) { "on" -> true; "off" -> false; else -> null }
    }

    const val MAX_DUMP_HEX = 1024

    /** Non empty, an even number of hex digits, not longer than [MAX_DUMP_HEX]. */
    fun isHex(text: String): Boolean =
        text.isNotEmpty() && text.length % 2 == 0 && text.length <= MAX_DUMP_HEX &&
            text.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    /** `@@SETTINGS dump=<hex>`; null for the full settings line (no `dump=`), errors and bad hex. */
    fun parseSettingsDump(r: Reply): String? {
        if (r.word != "SETTINGS") return null
        return r.fields["dump"]?.takeIf { isHex(it) }
    }

    /** `@@SETTINGS ok loaded version <n>`: the record's version; null for any other line. */
    fun parseSettingsLoaded(r: Reply): Int? {
        if (r.word != "SETTINGS" || r.args.size != 4) return null
        if (r.args[0] != "ok" || r.args[1] != "loaded" || r.args[2] != "version") return null
        return r.args[3].toIntOrNull()
    }

    /**
     * The music display (`clock`, `anim` or `vis`) from the full `@@SETTINGS ... musicdisp=<v>` line or a
     * `@@MUSICDISP` line (`musicdisp=<v>` or the bare value); null otherwise.
     */
    fun parseMusicDisp(r: Reply): String? {
        val v = when (r.word) {
            "SETTINGS" -> r.fields["musicdisp"]
            "MUSICDISP" -> r.fields["musicdisp"] ?: r.fields["mode"] ?: r.args.firstOrNull()
            else -> null
        }?.lowercase()
        return v?.takeIf { it in MUSIC_DISPLAYS }
    }

    /**
     * `@@ALARM n=1 on=1 time=07:00 days=31 sound=8 vol=15` and, from firmware with plan 24,
     * `snooze=<0..60> times=<0..15> set=<0|1>` (a `holiday=` suffix is ignored); null for the other ALARM lines.
     */
    fun parseAlarm(r: Reply): AlarmState? {
        if (r.word != "ALARM") return null
        val n = r.int("n") ?: return null
        val t = r.fields["time"]?.split(":") ?: return null
        if (t.size != 2) return null
        val h = t[0].toIntOrNull() ?: return null
        val m = t[1].toIntOrNull() ?: return null
        return AlarmState(
            n = n,
            on = r.fields["on"] == "1",
            hour = h,
            minute = m,
            days = r.int("days") ?: 0,
            sound = r.int("sound") ?: SOUND_DEFAULT,
            volume = r.int("vol") ?: VOLUME_DEFAULT,
            inUse = r.fields["set"] != "0",
            snooze = r.int("snooze")?.coerceIn(0, SNOOZE_MAX),
            times = (r.int("times") ?: 0).coerceIn(0, TIMES_MAX),
        )
    }

    private val STATE_LINE = Regex("""^@@ALARM state=(idle|ringing (10|[1-9])|paused (10|[1-9]) until (\d\d:\d\d|--:--))( .*)?$""")

    /**
     * `@@ALARM state=<idle|ringing <n>|paused <n> until <hh:mm>> next=...` (the last line of `ALARM`);
     * null for the other ALARM lines and anything else.
     */
    fun parseRingState(r: Reply): RingState? {
        if (r.word != "ALARM") return null
        val m = STATE_LINE.matchEntire(r.raw) ?: return null
        val snoozed = SNOOZED.find(r.raw)?.groupValues?.get(1)?.toIntOrNull() ?: 0
        return when {
            m.groupValues[2].isNotEmpty() -> RingState(RingState.Kind.RINGING, m.groupValues[2].toInt(), snoozed = snoozed)
            m.groupValues[3].isNotEmpty() -> RingState(RingState.Kind.PAUSED, m.groupValues[3].toInt(), m.groupValues[4], snoozed)
            else -> RingState.IDLE
        }
    }

    private val SNOOZED = Regex("""\ssnoozed=(\d+)(\s|$)""")
    private val NEXT = Regex("""\snext=(none|(10|[1-9]) (\d{4}-\d\d-\d\d) (\d\d):(\d\d))(\s|$)""")

    /**
     * The `next=` part of the state line (`next=2 2026-11-21 09:05` or `next=none`): the alarm that rings
     * next, [NextAlarm.NONE] when none will; null for other lines or a broken field.
     */
    fun parseNextAlarm(r: Reply): NextAlarm? {
        if (parseRingState(r) == null) return null
        val m = NEXT.find(r.raw) ?: return null
        if (m.groupValues[1] == "none") return NextAlarm.NONE
        val date = parseDate(m.groupValues[3]) ?: return null
        val h = m.groupValues[4].toInt()
        val min = m.groupValues[5].toInt()
        if (h > 23 || min > 59) return null
        return NextAlarm(m.groupValues[2].toInt(), date.atTime(h, min))
    }

    /** The number after `ok` in `@@VOLUME ok 30 gain=...`, `@@BRIGHT ok 9` or `@@HOUR12 ok 1` for [word]; null otherwise. */
    fun parseOkNumber(r: Reply, word: String): Int? {
        if (r.word != word || r.args.size < 2 || r.args[0] != "ok") return null
        return r.args[1].toIntOrNull()
    }

    /** `@@MODE ok clock`: the display mode now; null otherwise. */
    fun parseMode(r: Reply): String? {
        if (r.word != "MODE" || r.args.size != 2 || r.args[0] != "ok") return null
        return r.args[1]
    }

    /** The unit's time from INFO (`2026-11-14T18:00:05`); null for `none` or anything else. */
    fun parseUnitTime(text: String?): LocalDateTime? {
        if (text == null || !Regex("""\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d""").matches(text)) return null
        return try { LocalDateTime.parse(text) } catch (e: DateTimeParseException) { null }
    }

    /** Short text for a reply that is an error, else null. */
    fun errorText(r: Reply): String? = when {
        r.word == "ERR" -> r.args.joinToString(" ").ifEmpty { "unknown error" }
        r.args.firstOrNull() == "err" -> r.word + ": " + r.args.drop(1).joinToString(" ")
        else -> null
    }

    // Command builders: each returns one line without the newline.

    fun time(t: LocalDateTime): String = "TIME %04d-%02d-%02d %02d:%02d:%02d".format(
        t.year, t.monthValue, t.dayOfMonth, t.hour, t.minute, t.second,
    )

    const val INFO = "INFO"
    const val PING = "PING"
    const val ALARM_READ = "ALARM"
    const val ALARM_SOUNDS = "ALARM SOUNDS"
    const val ALARM_STOP = "ALARM STOP"
    const val ALARM_SNOOZE = "ALARM SNOOZE" // plan 18 R4: as the clock key on a ringing alarm

    /** [snooze] (minutes, 0 off) and [times] (0 no limit) go out only when [snooze] is given: firmware without snooze must not get them. */
    fun alarmSet(
        n: Int, hour: Int, minute: Int, days: Int, sound: Int, volume: Int, soundCount: Int = SOUND_MAX,
        snooze: Int? = null, times: Int = 0,
    ): String {
        require(n in 1..ALARMS_MAX && hour in 0..23 && minute in 0..59)
        require(days in 0..127 && sound in 0..minOf(soundCount, SOUND_MAX) && volume in 0..100)
        require(times in 0..TIMES_MAX && (snooze == null || snooze in 0..SNOOZE_MAX))
        val base = "ALARM SET %d %02d:%02d %d %d %d".format(n, hour, minute, days, sound, volume)
        return if (snooze == null) base else "$base $snooze $times"
    }

    fun alarmOff(n: Int): String { require(n in 1..ALARMS_MAX); return "ALARM OFF $n" }
    fun alarmRing(n: Int): String { require(n in 1..ALARMS_MAX); return "ALARM RING $n" }
    fun alarmClear(n: Int): String { require(n in 1..ALARMS_MAX); return "ALARM CLEAR $n" }
    fun volume(v: Int): String { require(v in 0..100); return "VOLUME $v" }
    fun brightness(b: Int): String { require(b in 1..15); return "BRIGHT $b" }
    fun brightAuto(on: Boolean): String = "BRIGHT AUTO ${if (on) "ON" else "OFF"}"
    fun brightNight(level: Int): String { require(level in 1..15); return "BRIGHT NIGHT $level" }
    fun brightTimes(from: Int, to: Int): String {
        require(from in 0..1439 && to in 0..1439)
        return "BRIGHT TIMES ${hhmm(from)} ${hhmm(to)}"
    }
    fun hour12(on: Boolean): String = "HOUR12 ${if (on) 1 else 0}"
    fun colour(c: Int): String { require(c in 0..6); return "COLOUR $c" }
    fun colourHour(c: ClockColour) = "COLOUR HOUR ${c.text().uppercase()}"
    fun colourMinute(c: ClockColour) = "COLOUR MINUTE ${c.text().uppercase()}"
    const val FONT_READ = "FONT"
    fun font(n: Int): String { require(n in 0..FONT_MAX); return "FONT $n" }
    fun mode(m: String): String { require(m in listOf("clock", "anim", "text")); return "MODE $m" }

    // plan 21
    const val HOLIDAY_READ = "ALARM HOLIDAY"
    const val HOLIDAY_OFF = "ALARM HOLIDAY OFF"
    const val FACE_READ = "FACE"
    const val VIS_READ = "VIS"
    const val LOUDNESS_READ = "LOUDNESS"
    const val SETTINGS_READ = "SETTINGS"
    const val SETTINGS_DUMP = "SETTINGS DUMP"
    val MUSIC_DISPLAYS = listOf("clock", "anim", "vis")

    /**
     * [alarms] is the mask (bit n-1 alarm n); the device takes a list (`1,3,10`). [legacy]: firmware with two
     * alarms and no snooze, which takes `1`, `2` or `12`.
     */
    fun holidaySet(from: LocalDate, to: LocalDate, alarms: Int, legacy: Boolean = false): String {
        require(to >= from && alarms in 1..ALARMS_ALL)
        if (legacy) {
            require(alarms in 1..3)
            return "ALARM HOLIDAY $from $to ${when (alarms) { 1 -> "1"; 2 -> "2"; else -> "12" }}"
        }
        return "ALARM HOLIDAY $from $to ${maskAlarms(alarms).joinToString(",")}"
    }

    fun face(n: Int): String { require(n in 0..FACE_MAX); return "FACE $n" }
    fun faceNight(on: Boolean): String = "FACE NIGHT ${if (on) "ON" else "OFF"}"
    fun vis(n: Int): String { require(n in 0..VIS_MAX); return "VIS $n" }
    fun visRainbow(on: Boolean): String = "VIS ${if (on) "RAINBOW" else "CLOCK"}"
    fun loudness(on: Boolean): String = "LOUDNESS ${if (on) "ON" else "OFF"}"
    fun autoConnect(on: Boolean): String = "AUTOCONN ${if (on) "ON" else "OFF"}" // plan 23
    fun musicDisplay(m: String): String { require(m in MUSIC_DISPLAYS); return "MUSICDISP ${m.uppercase()}" }
    fun settingsLoad(hex: String): String { require(isHex(hex)); return "SETTINGS LOAD $hex" }

    const val POWER_RESTART = "POWER RESTART" // the device answers `@@POWER restart`, acts 500 ms later
    const val POWER_OFF = "POWER OFF" // `@@POWER off`

    fun animNext() = "ANIM NEXT"
    fun animPrev() = "ANIM PREV"

    /** Days mask bit 0 = Monday. */
    fun dayOn(mask: Int, day: Int): Boolean = (mask shr day) and 1 == 1
    fun withDay(mask: Int, day: Int, on: Boolean): Int =
        if (on) mask or (1 shl day) else mask and (1 shl day).inv()
}

/** Joins notification chunks into complete lines (a line ends with `\n`). */
class LineBuffer {
    private val sb = StringBuilder()

    fun feed(chunk: String): List<String> {
        sb.append(chunk)
        val out = ArrayList<String>()
        while (true) {
            val i = sb.indexOf("\n")
            if (i < 0) break
            val line = sb.substring(0, i).trimEnd('\r')
            sb.delete(0, i + 1)
            if (line.isNotEmpty()) out.add(line)
        }
        if (sb.length > 4096) sb.setLength(0)
        return out
    }

    fun clear() = sb.setLength(0)
}
