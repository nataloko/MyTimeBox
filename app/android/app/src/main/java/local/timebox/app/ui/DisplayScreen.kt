package local.timebox.app.ui

import android.text.format.DateFormat
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import java.time.LocalDateTime
import kotlinx.coroutines.delay
import local.timebox.app.CalTime
import local.timebox.app.Colours
import local.timebox.app.FaceFrame
import local.timebox.app.FaceRender
import local.timebox.app.Texts
import local.timebox.app.TimeboxViewModel
import local.timebox.app.UnitState

private val MUSIC_TITLES = mapOf("clock" to "Clock", "anim" to "Animation", "vis" to "Visualiser")

private fun title(name: String) = name.replaceFirstChar { it.uppercase() }

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun DisplayScreen(vm: TimeboxViewModel, unit: UnitState, connected: Boolean) {
    if (!unit.infoSeen) { NothingYet(connected); return }

    unit.face?.let { face ->
        Section("Clock face") {
            val names = unit.faceNames()
            val now by produceState(LocalDateTime.now()) {
                while (true) {
                    value = LocalDateTime.now()
                    delay(1000L - System.currentTimeMillis() % 1000L + 5L) // wake just after each new second
                }
            }
            val time = CalTime.of(now)
            val alarm = FaceRender.alarmArmed(unit.alarms.values, unit.holiday, now.toLocalDate())
            for (row in names.indices.chunked(3)) {
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(bottom = 10.dp)) {
                    for (k in row) {
                        val frame = FaceRender.withDots(
                            FaceRender.draw(k, time, time.sec, unit.hour12 == true, unit.hourColour?.rgb,
                                unit.minuteColour?.rgb, unit.font?.n ?: 0),
                            alarm, connected)
                        FaceTile(names[k], frame, unit.brightness, k == face.n, connected, Modifier.weight(1f)) { vm.setFace(k) }
                    }
                    repeat(3 - row.size) { Spacer(Modifier.weight(1f)) }
                }
            }
            val dimOn = unit.dim?.auto == true
            SwitchRow("Night face when dimmed", face.night, connected,
                hint = if (dimOn) "Shows the night face while Dim at night has the display dimmed"
                else "Needs Dim at night on (Brightness, below)") { vm.setFaceNight(it) }
        }
    }

    unit.font?.let { f ->
        Section("Font") {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                unit.fontNames().forEachIndexed { k, name ->
                    FilterChip(selected = k == f.n, onClick = { if (k != f.n) vm.setFont(k) }, label = { Text(title(name)) },
                        enabled = connected)
                }
            }
        }
    }

    Section("Colours") {
        if (unit.hourColour != null || unit.minuteColour != null) {
            ColourRow("Hour", unit.hourColour, connected) { vm.setHourColour(it) }
            Spacer(Modifier.height(12.dp))
            ColourRow("Minute", unit.minuteColour, connected) { vm.setMinuteColour(it) }
        } else {
            // older firmware: the six presets for the hour only (0 = automatic)
            Text("Clock colour", style = MaterialTheme.typography.bodyLarge)
            Spacer(Modifier.height(6.dp))
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterChip(selected = unit.legacyColour == 0, onClick = { vm.setLegacyColour(0) }, label = { Text("Auto") },
                    enabled = connected)
                Colours.PRESETS.forEachIndexed { i, (name, _) ->
                    FilterChip(selected = unit.legacyColour == i + 1, onClick = { vm.setLegacyColour(i + 1) },
                        label = { Text(name) }, enabled = connected)
                }
            }
        }
    }

    Section("Brightness") { BrightnessControls(vm, unit, connected) }

    unit.hour12?.let { h12 ->
        Section("Clock") { SwitchRow("12 hour clock", h12, connected) { vm.setHour12(it) } }
    }

    unit.musicDisp?.let { m ->
        Section("While music plays") {
            val choices = unit.musicChoices()
            SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                choices.forEachIndexed { i, c ->
                    SegmentedButton(
                        selected = m == c,
                        onClick = { if (m != c) vm.setMusicDisplay(c) },
                        shape = SegmentedButtonDefaults.itemShape(i, choices.size),
                        enabled = connected,
                    ) { Text(MUSIC_TITLES.getValue(c), maxLines = 1) }
                }
            }
            val vis = unit.vis
            if (m == "vis" && vis != null) {
                Spacer(Modifier.height(14.dp))
                Text("Visualiser style", style = MaterialTheme.typography.bodyLarge)
                Spacer(Modifier.height(6.dp))
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    unit.visNames().forEachIndexed { k, name ->
                        FilterChip(selected = k == vis.style, onClick = { if (k != vis.style) vm.setVis(k) },
                            label = { Text(title(name)) }, enabled = connected)
                    }
                }
                SwitchRow("Rainbow colours", vis.rainbow, connected, hint = "Off: the visualiser uses the clock colour") {
                    vm.setVisRainbow(it)
                }
            }
        }
    }
}

@Composable
private fun FaceTile(
    name: String,
    frame: FaceFrame,
    level: Int?,
    selected: Boolean,
    enabled: Boolean,
    modifier: Modifier,
    onClick: () -> Unit,
) {
    Card(
        onClick = onClick,
        enabled = enabled,
        modifier = modifier,
        shape = RoundedCornerShape(16.dp),
        colors = CardDefaults.cardColors(
            containerColor = if (selected) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceContainerHighest,
            disabledContainerColor = MaterialTheme.colorScheme.surfaceContainerHighest.copy(alpha = 0.5f),
        ),
        border = if (selected) BorderStroke(2.dp, MaterialTheme.colorScheme.primary) else null,
    ) {
        Column(Modifier.padding(8.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            FacePreview(frame, level, Modifier.fillMaxWidth().aspectRatio(1f))
            Spacer(Modifier.height(6.dp))
            Text(title(name), style = MaterialTheme.typography.labelLarge, textAlign = TextAlign.Center, maxLines = 1)
        }
    }
}

/** Brightness with Dim at night: its night level and the two times. */
@Composable
fun BrightnessControls(vm: TimeboxViewModel, unit: UnitState, connected: Boolean) {
    val h24 = DateFormat.is24HourFormat(LocalContext.current)
    var picking by remember { mutableStateOf<String?>(null) } // "from" or "to"
    val d = unit.dim
    ValueSlider(if (d?.auto == true) "Brightness now" else "Brightness", unit.brightness, 1..15, connected) { vm.setBrightness(it) }
    if (d == null) return
    HorizontalDivider(Modifier.padding(vertical = 6.dp))
    SwitchRow("Dim at night", d.auto, connected) { vm.setDim(it) }
    if (d.auto) {
        ValueSlider("Night level", d.night, 1..15, connected) { vm.setNightLevel(it) }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
            OutlinedButton(onClick = { picking = "from" }, enabled = connected, modifier = Modifier.weight(1f)) {
                Text("From ${Texts.time(d.from / 60, d.from % 60, h24)}")
            }
            OutlinedButton(onClick = { picking = "to" }, enabled = connected, modifier = Modifier.weight(1f)) {
                Text("To ${Texts.time(d.to / 60, d.to % 60, h24)}")
            }
        }
        Hint("With it on, the brightness slider sets the level of the current period.")
    }
    picking?.let { which ->
        TimePickDialog(
            title = if (which == "from") "Night from" else "Night to",
            minutes = if (which == "from") d.from else d.to,
            is24h = h24,
            onDismiss = { picking = null },
        ) { m ->
            picking = null
            if (which == "from") vm.setNightTimes(m, d.to) else vm.setNightTimes(d.from, m)
        }
    }
}
