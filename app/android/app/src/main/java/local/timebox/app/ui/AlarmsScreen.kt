package local.timebox.app.ui

import android.text.format.DateFormat
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.DateRange
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.DatePickerDialog
import androidx.compose.material3.DateRangePicker
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SelectableDates
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TimeInput
import androidx.compose.material3.TimePicker
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.rememberDateRangePickerState
import androidx.compose.material3.rememberTimePickerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneOffset
import local.timebox.app.AlarmState
import local.timebox.app.HolidayState
import local.timebox.app.Protocol
import local.timebox.app.Texts
import local.timebox.app.TimeboxViewModel
import local.timebox.app.UnitState

private val DAY_LETTERS = listOf("M", "T", "W", "T", "F", "S", "S")
private val DAY_PRESETS = listOf(
    "Weekdays" to Protocol.DAYS_WEEKDAYS,
    "Weekend" to Protocol.DAYS_WEEKEND,
    "Every day" to Protocol.DAYS_EVERY,
    "Once" to Protocol.DAYS_ONCE,
)

private val SNOOZE_MINUTES = listOf(0, 3, 5, 9, 10, 15, 20, 30)
private val SNOOZE_TIMES = listOf(1, 2, 3, 5, 10, 0)
private const val NEW_SNOOZE = 9 // the default for a new alarm: 9 minutes, no limit

/** The alarm in the editor; [isNew]: a free alarm being added (nothing is sent until Save). */
private data class EditTarget(val alarm: AlarmState, val isNew: Boolean)

@Composable
fun AlarmsScreen(vm: TimeboxViewModel, unit: UnitState, connected: Boolean) {
    if (unit.alarms.isEmpty()) { NothingYet(connected); return }
    var editing by remember { mutableStateOf<EditTarget?>(null) }
    val h24 = DateFormat.is24HourFormat(LocalContext.current)
    val inUse = unit.alarmsInUse()
    val free = unit.freeAlarm()
    for (a in inUse) {
        AlarmCard(a, unit, h24, connected, onToggle = { vm.setAlarmOn(a.n, it) }, onOpen = { editing = EditTarget(a, false) })
    }
    if (inUse.isEmpty()) Hint("No alarms yet.", Modifier.padding(horizontal = 4.dp))
    OutlinedButton(
        onClick = {
            if (free != null) {
                val snooze = if (unit.hasSnooze) NEW_SNOOZE else null
                editing = EditTarget(
                    AlarmState(free, true, 7, 0, Protocol.DAYS_WEEKDAYS, unit.soundDefault, Protocol.VOLUME_DEFAULT,
                        inUse = false, snooze = snooze, times = 0),
                    true,
                )
            }
        },
        enabled = connected && free != null,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Icon(Icons.Filled.Add, null)
        Spacer(Modifier.width(8.dp))
        Text("Add alarm")
    }
    if (free == null) Hint("All ${unit.alarmCount} alarms are in use", Modifier.padding(horizontal = 4.dp))
    Hint("Tap an alarm to change it. Pull down to read the device again.", Modifier.padding(horizontal = 4.dp))
    unit.holiday?.let { HolidayCard(vm, it, unit, h24, connected) }
    editing?.let { t -> AlarmEditor(vm, t, unit, h24, connected, onClose = { editing = null }) }
}

/** The days as seven small letters, the chosen ones lit. */
@Composable
private fun DayDots(mask: Int) {
    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        DAY_LETTERS.forEachIndexed { d, l ->
            val on = Protocol.dayOn(mask, d)
            Box(
                Modifier.size(24.dp),
                contentAlignment = Alignment.Center,
            ) {
                Surface(
                    shape = CircleShape,
                    color = if (on) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceContainerHighest,
                    modifier = Modifier.size(24.dp),
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(l, fontSize = 11.sp, fontWeight = if (on) FontWeight.Bold else FontWeight.Normal,
                            color = if (on) MaterialTheme.colorScheme.onPrimaryContainer else MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
            }
        }
    }
}

@Composable
private fun AlarmCard(a: AlarmState, unit: UnitState, h24: Boolean, connected: Boolean, onToggle: (Boolean) -> Unit, onOpen: () -> Unit) {
    val paused = unit.holiday?.let { h -> h.to?.takeIf { h.pausesAlarm(a.n, LocalDate.now()) } }
    Card(
        modifier = Modifier.fillMaxWidth().clickable(enabled = connected, onClick = onOpen),
        colors = CardDefaults.cardColors(
            containerColor = if (a.on) MaterialTheme.colorScheme.surfaceContainerHigh else MaterialTheme.colorScheme.surfaceContainer,
        ),
        shape = RoundedCornerShape(24.dp),
    ) {
        Column(Modifier.padding(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text("Alarm", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
                    Text(
                        Texts.time(a.hour, a.minute, h24),
                        style = MaterialTheme.typography.displayMedium,
                        color = if (a.on) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                Switch(checked = a.on, onCheckedChange = onToggle, enabled = connected)
            }
            Spacer(Modifier.height(6.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                DayDots(a.days)
                Spacer(Modifier.width(10.dp))
                Text(Texts.days(a.days), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Spacer(Modifier.height(6.dp))
            Hint(listOfNotNull("Sound ${unit.soundName(a.sound)} · volume ${a.volume}", Texts.snooze(a)).joinToString(" · "))
            if (paused != null) {
                Spacer(Modifier.height(4.dp))
                Text("Paused for the holiday until ${Protocol.dateShort(paused)}",
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.secondary)
            }
        }
    }
}

/** A full screen editor; edits stay here until Save. */
@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
private fun AlarmEditor(vm: TimeboxViewModel, target: EditTarget, unit: UnitState, h24: Boolean, connected: Boolean, onClose: () -> Unit) {
    val a = target.alarm
    val time = rememberTimePickerState(a.hour, a.minute, h24)
    var days by remember { mutableIntStateOf(a.days) }
    var sound by remember { mutableIntStateOf(a.sound.coerceIn(0, unit.soundCount)) }
    var volume by remember { mutableStateOf(a.volume.toFloat()) }
    var snooze by remember { mutableIntStateOf(a.snooze ?: 0) }
    var times by remember { mutableIntStateOf(a.times) }
    var chooseSound by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf(false) }
    var keyboard by remember { mutableStateOf(false) }
    // a short screen (landscape) gets the time as two fields instead of the dial
    val small = LocalConfiguration.current.screenHeightDp < 600
    val hasSnooze = a.snooze != null
    val save = {
        vm.saveAlarm(a.n, time.hour, time.minute, days, sound, volume.toInt(), if (hasSnooze) snooze else null, times)
        onClose()
    }

    Dialog(onDismissRequest = onClose, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        Scaffold(
            topBar = {
                TopAppBar(
                    navigationIcon = { IconButton(onClick = onClose) { Icon(Icons.Filled.Close, "Close") } },
                    title = { Text(if (target.isNew) "New alarm" else "Edit alarm") },
                    actions = {
                        TextButton(enabled = connected, onClick = save) { Text("Save") }
                    },
                )
            },
        ) { pad ->
            Column(
                Modifier.padding(pad).fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp).imePadding()
                    .navigationBarsPadding(),
                verticalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.Center) {
                    if (keyboard || small) TimeInput(state = time) else TimePicker(state = time)
                }
                if (!small) {
                    TextButton(onClick = { keyboard = !keyboard }) { Text(if (keyboard) "Use the dial" else "Type the time") }
                }

                Text("Repeat", style = MaterialTheme.typography.titleMedium)
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    DAY_LETTERS.forEachIndexed { d, l ->
                        val on = Protocol.dayOn(days, d)
                        Surface(
                            shape = CircleShape,
                            color = if (on) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceContainerHighest,
                            modifier = Modifier.size(42.dp).selectable(selected = on, role = Role.Checkbox) {
                                days = Protocol.withDay(days, d, !on)
                            },
                        ) {
                            Box(contentAlignment = Alignment.Center) {
                                Text(l, fontWeight = FontWeight.SemiBold,
                                    color = if (on) MaterialTheme.colorScheme.onPrimary else MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                    }
                }
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    for ((label, mask) in DAY_PRESETS) {
                        FilterChip(selected = days == mask, onClick = { days = mask }, label = { Text(label) })
                    }
                }
                Hint(Texts.days(days) + if (days == Protocol.DAYS_ONCE) ": rings at the next time it comes, then turns off" else "")

                Text("Sound", style = MaterialTheme.typography.titleMedium)
                OutlinedButton(onClick = { chooseSound = true }, modifier = Modifier.fillMaxWidth()) {
                    Text(unit.soundName(sound), modifier = Modifier.weight(1f))
                    Text("Change")
                }

                Text("Volume ${volume.toInt()}", style = MaterialTheme.typography.titleMedium)
                androidx.compose.material3.Slider(volume, { volume = it }, valueRange = 0f..100f)

                if (hasSnooze) {
                    Text("Snooze", style = MaterialTheme.typography.titleMedium)
                    val lengths = (SNOOZE_MINUTES + snooze).distinct().sorted()
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        for (m in lengths) {
                            FilterChip(selected = snooze == m, onClick = { snooze = m },
                                label = { Text(if (m == 0) "Off" else "$m min") })
                        }
                    }
                    if (snooze > 0) {
                        Text("Times", style = MaterialTheme.typography.titleMedium)
                        val counts = SNOOZE_TIMES.toMutableList().apply { if (times !in this) add(size - 1, times) }
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            for (t in counts) {
                                FilterChip(selected = times == t, onClick = { times = t },
                                    label = { Text(if (t == 0) "No limit" else "$t") })
                            }
                        }
                        Hint("How often the clock key or the app can snooze one ring.")
                    }
                }

                Text("Try it", style = MaterialTheme.typography.titleMedium)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedButton(onClick = { vm.testAlarm(a.n) }, enabled = connected && !target.isNew, modifier = Modifier.weight(1f)) {
                        Icon(Icons.Filled.PlayArrow, null)
                        Spacer(Modifier.width(6.dp))
                        Text("Test")
                    }
                    OutlinedButton(onClick = { vm.stopAlarm() }, enabled = connected, modifier = Modifier.weight(1f)) {
                        Icon(TbIcons.Stop, null)
                        Spacer(Modifier.width(6.dp))
                        Text("Stop")
                    }
                }
                Hint("Test rings the alarm as saved on the device: save first to hear a new sound or volume.")

                Button(
                    onClick = save,
                    enabled = connected,
                    modifier = Modifier.fillMaxWidth().height(52.dp),
                ) { Text("Save alarm") }
                if (!target.isNew && unit.hasSnooze) {
                    OutlinedButton(
                        onClick = { confirmDelete = true },
                        enabled = connected,
                        modifier = Modifier.fillMaxWidth().height(52.dp),
                        colors = ButtonDefaults.outlinedButtonColors(contentColor = MaterialTheme.colorScheme.error),
                    ) { Text("Delete alarm") }
                }
                Spacer(Modifier.height(12.dp))
            }
        }
    }

    if (confirmDelete) {
        AlertDialog(
            onDismissRequest = { confirmDelete = false },
            title = { Text("Delete this alarm?") },
            text = { Text("The ${Texts.time(a.hour, a.minute, h24)} alarm is removed from the device.") },
            confirmButton = {
                TextButton(onClick = { confirmDelete = false; vm.deleteAlarm(a.n); onClose() }) { Text("Delete") }
            },
            dismissButton = { TextButton(onClick = { confirmDelete = false }) { Text("Cancel") } },
        )
    }

    if (chooseSound) {
        SoundDialog(unit, sound, onDismiss = { chooseSound = false }) { sound = it; chooseSound = false }
    }
}

@Composable
private fun SoundDialog(unit: UnitState, current: Int, onDismiss: () -> Unit, onPick: (Int) -> Unit) {
    val labels = unit.soundLabels()
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Alarm sound") },
        text = {
            LazyColumn(Modifier.heightIn(max = 420.dp), state = rememberLazyListState(current.coerceAtLeast(0))) {
                itemsIndexed(labels) { i, l ->
                    Row(
                        Modifier.fillMaxWidth().selectable(selected = i == current, role = Role.RadioButton) { onPick(i) }
                            .padding(vertical = 4.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RadioButton(selected = i == current, onClick = null)
                        Spacer(Modifier.width(8.dp))
                        Text(l)
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = onDismiss) { Text("Close") } },
    )
}

private fun LocalDate.utcMillis(): Long = atStartOfDay(ZoneOffset.UTC).toInstant().toEpochMilli()
private fun Long.utcDate(): LocalDate = Instant.ofEpochMilli(this).atZone(ZoneOffset.UTC).toLocalDate()

/** One period in which the chosen alarms stay quiet (plan 21). */
@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
private fun HolidayCard(vm: TimeboxViewModel, h: HolidayState, unit: UnitState, h24: Boolean, connected: Boolean) {
    val inUse = unit.alarmsInUse()
    val allMask = inUse.fold(0) { m, a -> m or (1 shl (a.n - 1)) }
    val today = LocalDate.now()
    val active = !h.off && (h.to ?: today) >= today
    var from by remember(h) { mutableStateOf(if (active) h.from!! else today) }
    var to by remember(h) { mutableStateOf(if (active) h.to!! else today.plusDays(7)) }
    var mask by remember(h, allMask) { mutableIntStateOf(if (active) h.alarms else allMask) }
    var picking by remember { mutableStateOf(false) }

    Section("Holiday") {
        Text(Protocol.holidayText(h, today, unit.alarmTimes(h24)), style = MaterialTheme.typography.bodyLarge)
        Spacer(Modifier.height(10.dp))
        OutlinedButton(onClick = { picking = true }, enabled = connected, modifier = Modifier.fillMaxWidth()) {
            Icon(Icons.Filled.DateRange, null)
            Spacer(Modifier.width(8.dp))
            Text("${Protocol.dateLong(from)} to ${Protocol.dateLong(to)}")
        }
        Spacer(Modifier.height(6.dp))
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            for (a in inUse) {
                val bit = 1 shl (a.n - 1)
                FilterChip(selected = mask and bit != 0, onClick = { mask = mask xor bit },
                    label = { Text(Texts.time(a.hour, a.minute, h24)) }, enabled = connected)
            }
        }
        Hint("The chosen alarms stay quiet from the first day to the last.")
        Spacer(Modifier.height(8.dp))
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(onClick = { vm.setHoliday(from, to, mask and allMask) }, enabled = connected && mask and allMask != 0, modifier = Modifier.weight(1f)) {
                Text(if (active) "Update" else "Set holiday")
            }
            OutlinedButton(onClick = { vm.clearHoliday() }, enabled = connected && !h.off, modifier = Modifier.weight(1f)) {
                Text("Clear")
            }
        }
    }

    if (picking) {
        val todayMs = today.utcMillis()
        val state = rememberDateRangePickerState(
            initialSelectedStartDateMillis = from.utcMillis(),
            initialSelectedEndDateMillis = to.utcMillis(),
            selectableDates = object : SelectableDates {
                override fun isSelectableDate(utcTimeMillis: Long) = utcTimeMillis >= todayMs
                override fun isSelectableYear(year: Int) = year >= today.year
            },
        )
        DatePickerDialog(
            onDismissRequest = { picking = false },
            confirmButton = {
                TextButton(
                    enabled = state.selectedStartDateMillis != null,
                    onClick = {
                        val s = state.selectedStartDateMillis
                        if (s != null) {
                            from = s.utcDate()
                            to = state.selectedEndDateMillis?.utcDate() ?: from
                        }
                        picking = false
                    },
                ) { Text("OK") }
            },
            dismissButton = { TextButton(onClick = { picking = false }) { Text("Cancel") } },
        ) {
            DateRangePicker(state = state, modifier = Modifier.weight(1f), title = {
                Text("Holiday", Modifier.padding(start = 24.dp, top = 16.dp))
            }, headline = {
                // the default headline ("15 Nov 2026 - 22 Nov 2026" in a large font) wraps on a phone
                val s = state.selectedStartDateMillis?.utcDate()
                val e = state.selectedEndDateMillis?.utcDate()
                Text(
                    when {
                        s == null -> "Tap the first day"
                        e == null -> "${Protocol.dateShort(s)} to ..."
                        else -> "${Protocol.dateShort(s)} to ${Protocol.dateLong(e)}"
                    },
                    Modifier.padding(start = 24.dp, end = 12.dp, bottom = 12.dp),
                    style = MaterialTheme.typography.headlineSmall, maxLines = 1,
                )
            })
        }
    }
}
