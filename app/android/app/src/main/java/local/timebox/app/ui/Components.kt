package local.timebox.app.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TimePicker
import androidx.compose.material3.rememberTimePickerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import local.timebox.app.ClockColour
import local.timebox.app.Colours
import local.timebox.app.FaceFrame
import local.timebox.app.FaceRender

/** A titled card holding one group of settings. */
@Composable
fun Section(title: String?, modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Card(
        modifier = modifier.fillMaxWidth(),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer),
        shape = RoundedCornerShape(20.dp),
    ) {
        Column(Modifier.padding(horizontal = 16.dp, vertical = 14.dp)) {
            if (title != null) {
                Text(title, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary)
                Spacer(Modifier.height(8.dp))
            }
            content()
        }
    }
}

/** Small explanatory text under a control. */
@Composable
fun Hint(text: String, modifier: Modifier = Modifier) {
    Text(text, modifier = modifier, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
}

/** A switch with its label; the whole row toggles it. */
@Composable
fun SwitchRow(label: String, checked: Boolean, enabled: Boolean, hint: String? = null, onChange: (Boolean) -> Unit) {
    Row(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .clickable(enabled = enabled, role = Role.Switch) { onChange(!checked) }
            .padding(vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(label, style = MaterialTheme.typography.bodyLarge)
            if (hint != null) Hint(hint)
        }
        Spacer(Modifier.width(12.dp))
        Switch(checked = checked, onCheckedChange = onChange, enabled = enabled)
    }
}

/**
 * A slider for a value the unit holds: it follows the finger while dragged, sends on release, and shows the
 * sent value until the unit's reply with it arrives (or 2 s pass), so it does not jump back meanwhile.
 * With [fine] above 0, a minus and a plus button either side move it by [fine] a tap (the volume: one level of
 * 0.5 dB, which is hard to hit with the finger on 101 positions); quick taps add up.
 */
@Composable
fun ValueSlider(
    label: String,
    value: Int?,
    range: IntRange,
    enabled: Boolean,
    format: (Int) -> String = { "$it" },
    fine: Int = 0,
    onCommit: (Int) -> Unit,
) {
    var drag by remember { mutableStateOf<Float?>(null) }
    var sent by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(value) { if (value == sent) sent = null }
    LaunchedEffect(sent) { if (sent != null) { delay(2_000); sent = null } }
    val shown = drag ?: (sent ?: value ?: range.first).toFloat()
    val on = enabled && value != null
    val nudge = { d: Int ->
        val base = sent ?: value
        if (base != null) {
            val v = (base + d).coerceIn(range)
            if (v != base) { sent = v; onCommit(v) }
        }
    }
    Column(Modifier.fillMaxWidth()) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, style = MaterialTheme.typography.bodyLarge, modifier = Modifier.weight(1f))
            Text(
                if (value == null && drag == null && sent == null) "?" else format(shown.roundToInt()),
                style = MaterialTheme.typography.labelLarge,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            if (fine > 0) {
                IconButton(onClick = { nudge(-fine) }, enabled = on && (sent ?: value ?: range.first) > range.first) {
                    Icon(TbIcons.Minus, "$label down")
                }
            }
            Slider(
                value = shown,
                onValueChange = { drag = it },
                onValueChangeFinished = {
                    drag?.let { d -> val v = d.roundToInt(); sent = v; onCommit(v) }
                    drag = null
                },
                valueRange = range.first.toFloat()..range.last.toFloat(),
                steps = if (range.last - range.first <= 20) range.last - range.first - 1 else 0,
                enabled = on,
                modifier = Modifier.weight(1f),
            )
            if (fine > 0) {
                IconButton(onClick = { nudge(fine) }, enabled = on && (sent ?: value ?: range.last) < range.last) {
                    Icon(TbIcons.Plus, "$label up")
                }
            }
        }
    }
}

/** A dialog with the Material time picker; [minutes] are minutes of the day. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TimePickDialog(title: String, minutes: Int, is24h: Boolean, onDismiss: () -> Unit, onPick: (Int) -> Unit) {
    val state = rememberTimePickerState(minutes / 60, minutes % 60, is24h)
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(title) },
        text = { TimePicker(state = state) },
        confirmButton = { TextButton(onClick = { onPick(state.hour * 60 + state.minute) }) { Text("OK") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}

fun rgbColour(rgb: Int): Color = Color(0xFF000000.toInt() or (rgb and 0xFFFFFF))

/** Black on a light colour, white on a dark one (by perceived lightness). */
fun inkOn(rgb: Int): Color {
    val y = 0.299 * (rgb shr 16 and 0xFF) + 0.587 * (rgb shr 8 and 0xFF) + 0.114 * (rgb and 0xFF)
    return if (y > 150) Color.Black else Color.White
}

private val RAINBOW = Brush.sweepGradient(
    listOf(Color.Red, Color.Yellow, Color.Green, Color.Cyan, Color.Blue, Color.Magenta, Color.Red),
)

/** One round colour swatch; [selected] draws a ring and a tick. */
@Composable
private fun Swatch(
    description: String,
    fill: Color?,
    brush: Brush?,
    tick: Color,
    selected: Boolean,
    enabled: Boolean,
    label: String? = null,
    onClick: () -> Unit,
) {
    val ring = if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outlineVariant
    Box(
        Modifier
            .size(38.dp)
            .border(BorderStroke(if (selected) 3.dp else 1.dp, ring), CircleShape)
            .padding(4.dp)
            .clip(CircleShape)
            .then(if (brush != null) Modifier.background(brush) else Modifier.background(fill ?: Color.Gray))
            .clickable(enabled = enabled, role = Role.RadioButton, onClick = onClick)
            .semantics { contentDescription = description },
        contentAlignment = Alignment.Center,
    ) {
        if (selected) Icon(Icons.Filled.Check, null, tint = tick, modifier = Modifier.size(18.dp))
        else if (label != null) Text(label, style = MaterialTheme.typography.labelMedium, color = tick, fontWeight = FontWeight.Bold)
    }
}

/**
 * Auto, the six presets and a custom colour. The custom swatch shows the unit's colour when it is not a preset;
 * tapping it opens [CustomColourDialog].
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ColourRow(title: String, colour: ClockColour?, enabled: Boolean, onPick: (ClockColour) -> Unit) {
    var custom by remember { mutableStateOf(false) }
    val rgb = colour?.rgb
    val isPreset = rgb != null && Colours.PRESETS.any { it.second == rgb }
    Text(title, style = MaterialTheme.typography.bodyLarge)
    Spacer(Modifier.height(6.dp))
    // eight swatches on one line on a phone; SpaceBetween spreads them, a narrow screen wraps
    FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween,
        verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Swatch("Auto (by the hour)", MaterialTheme.colorScheme.surfaceVariant, null,
            MaterialTheme.colorScheme.onSurfaceVariant, colour?.isAuto == true, enabled, label = "A") { onPick(ClockColour.AUTO) }
        for ((name, p) in Colours.PRESETS) {
            Swatch(name, rgbColour(p), null, inkOn(p), rgb == p, enabled) { onPick(ClockColour(p)) }
        }
        val own = rgb != null && !isPreset
        Swatch("Custom colour", if (own) rgbColour(rgb) else null, if (own) null else RAINBOW,
            if (own) inkOn(rgb) else Color.White, own, enabled, label = if (own) null else "+") { custom = true }
    }
    Hint(if (colour == null) "Not read yet" else if (colour.isAuto) "Auto: changes with the hour" else "#" + colour.text())
    if (custom) {
        CustomColourDialog(rgb ?: 0xFF8000, onDismiss = { custom = false }) { picked ->
            custom = false
            onPick(ClockColour(picked))
        }
    }
}

/** Hue, saturation and brightness sliders with a preview of the colour. */
@Composable
fun CustomColourDialog(start: Int, onDismiss: () -> Unit, onPick: (Int) -> Unit) {
    val hsv = remember { Colours.rgbToHsv(start) }
    var hue by remember { mutableStateOf(hsv.first.toFloat()) }
    var sat by remember { mutableStateOf(hsv.second.toFloat()) }
    var bri by remember { mutableStateOf(hsv.third.toFloat()) }
    val rgb = Colours.hsvToRgb(hue.roundToInt(), sat.roundToInt(), bri.roundToInt())
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Custom colour") },
        text = {
            Column {
                Box(
                    Modifier.fillMaxWidth().height(64.dp).clip(RoundedCornerShape(16.dp)).background(rgbColour(rgb)),
                    contentAlignment = Alignment.Center,
                ) { Text("#" + Colours.toHex(rgb), color = inkOn(rgb), style = MaterialTheme.typography.titleMedium) }
                Spacer(Modifier.height(12.dp))
                Text("Hue ${hue.roundToInt()}")
                Box(Modifier.fillMaxWidth().height(6.dp).clip(RoundedCornerShape(3.dp)).background(
                    Brush.horizontalGradient(listOf(Color.Red, Color.Yellow, Color.Green, Color.Cyan, Color.Blue, Color.Magenta, Color.Red)),
                ))
                Slider(hue, { hue = it }, valueRange = 0f..359f)
                Text("Saturation ${sat.roundToInt()}")
                Slider(sat, { sat = it }, valueRange = 0f..100f)
                Text("Brightness ${bri.roundToInt()}")
                Slider(bri, { bri = it }, valueRange = 0f..100f)
            }
        },
        confirmButton = { TextButton(onClick = { onPick(rgb) }) { Text("Use colour") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}

/** A battery outline filled to [pct] (red below 20 %), with a bolt while charging. */
@Composable
fun BatteryGlyph(pct: Int?, charging: Boolean, modifier: Modifier = Modifier) {
    val ink = MaterialTheme.colorScheme.onSurface
    val low = StatusColours.off
    Canvas(modifier.size(width = 26.dp, height = 14.dp)) {
        val w = size.width - 3.dp.toPx()
        val h = size.height
        val sw = 1.5.dp.toPx()
        drawRoundRect(ink, Offset(sw / 2, sw / 2), Size(w - sw, h - sw), CornerRadius(3.dp.toPx()), style = Stroke(sw))
        drawRect(ink, Offset(w, h * 0.3f), Size(3.dp.toPx() - sw / 2, h * 0.4f))
        if (pct != null) {
            val inset = 3.dp.toPx()
            val full = w - 2 * inset
            drawRoundRect(if (pct < 20 && !charging) low else ink, Offset(inset, inset),
                Size(full * pct.coerceIn(0, 100) / 100f, h - 2 * inset), CornerRadius(1.dp.toPx()))
        }
        if (charging) {
            val p = androidx.compose.ui.graphics.Path().apply {
                moveTo(w * 0.55f, h * 0.05f); lineTo(w * 0.3f, h * 0.55f); lineTo(w * 0.5f, h * 0.55f)
                lineTo(w * 0.42f, h * 0.95f); lineTo(w * 0.72f, h * 0.42f); lineTo(w * 0.52f, h * 0.42f); close()
            }
            drawPath(p, StatusColours.busy)
        }
    }
}

/** A small round status light. */
@Composable
fun StatusDot(colour: Color, modifier: Modifier = Modifier) {
    Box(modifier.size(10.dp).clip(CircleShape).background(colour))
}

// ---- clock face previews: the unit's 16 x 16 LED matrix, drawn from the firmware's own pictures (FaceRender)

/** [frame] on a 16 x 16 grid; the colours go through the LED brightness curves of the unit's [level]. */
@Composable
fun FacePreview(frame: FaceFrame, level: Int?, modifier: Modifier = Modifier) {
    val off = Color.White.copy(alpha = 0.06f)
    val colours = remember(frame.pal.toList(), level) {
        frame.pal.map { c -> if (c == 0) null else rgbColour(FaceRender.ledRgb(c, level)) }
    }
    Canvas(modifier) {
        drawRoundRect(Color(0xFF05070D), cornerRadius = CornerRadius(size.width * 0.08f))
        val cell = size.width / 16f
        for (y in 0..15) for (x in 0..15) {
            val c = colours.getOrNull(frame.pix[y * 16 + x].toInt()) ?: off
            drawRoundRect(c, Offset(x * cell + cell * 0.1f, y * cell + cell * 0.1f), Size(cell * 0.8f, cell * 0.8f),
                CornerRadius(cell * 0.2f))
        }
    }
}
