package local.timebox.app.ui

import android.text.format.DateFormat
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import java.time.LocalDate
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.Locale
import kotlinx.coroutines.delay
import local.timebox.app.Protocol
import local.timebox.app.Texts
import local.timebox.app.TimeboxViewModel
import local.timebox.app.UnitState

private val MODES = listOf("clock" to "Clock", "anim" to "Animation", "text" to "Text")

/** The phone's clock, ticking each second. */
@Composable
fun rememberNow(): LocalDateTime {
    var now by remember { mutableStateOf(LocalDateTime.now()) }
    LaunchedEffect(Unit) {
        while (true) {
            now = LocalDateTime.now()
            delay(1_000 - System.currentTimeMillis() % 1_000)
        }
    }
    return now
}

@Composable
fun HomeScreen(vm: TimeboxViewModel, unit: UnitState, connected: Boolean) {
    if (!unit.infoSeen) { NothingYet(connected); return }
    val h24 = DateFormat.is24HourFormat(LocalContext.current)
    val now = rememberNow()
    val fmt = remember(h24) { DateTimeFormatter.ofPattern(if (h24) "HH:mm:ss" else "h:mm:ss a", Locale.ENGLISH) }

    Section("Time") {
        val offset = unit.clockOffset
        Text(
            if (offset != null) fmt.format(now.plusSeconds(offset)) else "--:--",
            style = MaterialTheme.typography.displayMedium.copy(fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Medium),
        )
        Text(
            if (offset != null) "On the device · ${Texts.offset(offset)}" else "The device has no time set",
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(Modifier.height(4.dp))
        Text("Phone ${fmt.format(now)}", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Spacer(Modifier.height(10.dp))
        FilledTonalButton(onClick = { vm.syncTime() }, enabled = connected) {
            Icon(TbIcons.Sync, null)
            Spacer(Modifier.width(8.dp))
            Text("Sync time from phone")
        }
    }

    Row(Modifier.height(IntrinsicSize.Min), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Section("Battery", Modifier.weight(1f).fillMaxHeight()) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                BatteryGlyph(unit.batteryPct, unit.charging)
                Spacer(Modifier.width(8.dp))
                Text(unit.batteryPct?.let { "$it %" } ?: "?", style = MaterialTheme.typography.headlineSmall)
            }
            Hint(listOfNotNull(if (unit.charging) "Charging" else null, unit.batteryMv?.let { "$it mV" }).joinToString(" · ").ifEmpty { " " })
        }
        Section("Next alarm", Modifier.weight(1f).fillMaxHeight()) {
            val next = unit.next
            Text(
                if (next == null) "?" else Texts.nextAt(next, LocalDate.now()) ?: "None",
                style = MaterialTheme.typography.titleMedium,
            )
            Hint(next?.takeIf { it.at != null }?.let { n -> unit.alarms[n.n]?.let { Texts.days(it.days) } } ?: " ")
        }
    }

    val holiday = unit.holiday
    if (holiday != null && Protocol.holidayText(holiday, LocalDate.now(), unit.alarmTimes(h24)) != "No holiday") {
        Section("Holiday") { Text(Protocol.holidayText(holiday, LocalDate.now(), unit.alarmTimes(h24)), style = MaterialTheme.typography.bodyLarge) }
    }

    Section("Quick controls") {
        ValueSlider("Volume", unit.volume, 0..100, connected, fine = 1) { vm.setVolume(it) }
        ValueSlider("Brightness", unit.brightness, 1..15, connected) { vm.setBrightness(it) }
        unit.dim?.let { d ->
            SwitchRow("Dim at night", d.auto, connected,
                hint = "${Protocol.clockText(d.from)} to ${Protocol.clockText(d.to)}, level ${d.night}") { vm.setDim(it) }
        }
        unit.loudness?.let { l ->
            SwitchRow("Loudness", l, connected, hint = "More bass and treble at low volume") { vm.setLoudness(it) }
        }
        Spacer(Modifier.height(10.dp))
        Text("Display", style = MaterialTheme.typography.bodyLarge)
        Spacer(Modifier.height(6.dp))
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
            MODES.forEachIndexed { i, (m, title) ->
                SegmentedButton(
                    selected = unit.mode == m,
                    onClick = { if (unit.mode != m) vm.setMode(m) },
                    shape = SegmentedButtonDefaults.itemShape(i, MODES.size),
                    enabled = connected,
                ) { Text(title, maxLines = 1, fontSize = 13.sp) }
            }
        }
        Spacer(Modifier.height(8.dp))
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedButton(onClick = { vm.animPrev() }, enabled = connected, modifier = Modifier.weight(1f)) {
                Icon(TbIcons.Previous, null)
                Text("Previous")
            }
            OutlinedButton(onClick = { vm.animNext() }, enabled = connected, modifier = Modifier.weight(1f)) {
                Text("Next")
                Icon(TbIcons.Next, null)
            }
        }
        Hint("Previous and next animation")
    }
}
