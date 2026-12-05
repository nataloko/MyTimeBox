package local.timebox.app.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import local.timebox.app.Backup
import local.timebox.app.BuildConfig
import local.timebox.app.Connection
import local.timebox.app.FwBusy
import local.timebox.app.FwText
import local.timebox.app.KnownUnit
import local.timebox.app.LinkState
import local.timebox.app.Texts
import local.timebox.app.TimeboxViewModel
import local.timebox.app.UnitState

@Composable
fun UnitsScreen(vm: TimeboxViewModel, unit: UnitState, conn: Connection) {
    val units by vm.units.collectAsStateWithLifecycle()
    val scan by vm.scan.collectAsStateWithLifecycle()
    val backups by vm.backups.collectAsStateWithLifecycle()
    val connected = conn.state == LinkState.READY
    var forgetting by remember { mutableStateOf<KnownUnit?>(null) }
    var restoring by remember { mutableStateOf(false) }
    var chosen by remember { mutableStateOf<Backup?>(null) }
    val fw by vm.fw.collectAsStateWithLifecycle()
    var confirmingUpdate by remember { mutableStateOf(false) }
    var confirmingRestart by remember { mutableStateOf(false) }
    var confirmingPowerOff by remember { mutableStateOf(false) }
    // the screen is kept on while updating by TimeboxApp, on every tab

    if (connected && unit.infoSeen) {
        Section(vm.nameOf(conn.address) ?: "This device") {
            InfoLine("Firmware", unit.build?.let { Texts.version(it) } ?: "?")
            InfoLine("Slot", unit.slot ?: "?")
            InfoLine("Trial", unit.trial ?: "?")
            InfoLine("Battery", listOfNotNull(unit.batteryPct?.let { "$it %" }, unit.batteryMv?.let { "$it mV" },
                if (unit.charging) "charging" else null).joinToString(", ").ifEmpty { "?" })
            unit.autoConnect?.let { on ->
                Spacer(Modifier.height(6.dp))
                SwitchRow("Auto connect", on, connected,
                    hint = "Reconnects to the last phone or tablet after a restart, and for 10 minutes after it goes " +
                        "out of range. Off: waits for the phone or tablet to connect.") { vm.setAutoConnect(it) }
            }
            Spacer(Modifier.height(10.dp))
            FilledTonalButton(onClick = { vm.syncTime() }, modifier = Modifier.fillMaxWidth()) {
                Icon(TbIcons.Sync, null)
                Spacer(Modifier.width(8.dp))
                Text("Sync time from phone")
            }
            Spacer(Modifier.height(12.dp))
            Text("Settings backup", style = MaterialTheme.typography.bodyLarge)
            Hint("Backups stay on this phone and can be loaded into any device.")
            Spacer(Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = { vm.backUp() }, modifier = Modifier.weight(1f)) { Text("Back up") }
                OutlinedButton(onClick = { restoring = true }, enabled = backups.isNotEmpty(), modifier = Modifier.weight(1f)) {
                    Text("Restore...")
                }
            }
        }
    }

    // also while the device restarts after an update (no LE link then), so progress and Cancel stay in view
    if ((connected && unit.infoSeen) || fw.running || fw.status.isNotEmpty()) {
        Section("Firmware update") {
            InfoLine("Device runs", unit.build?.let { Texts.version(it) } ?: "?")
            InfoLine("App has", fw.bundledBuild?.let { Texts.version(it) } ?: "no firmware")
            Spacer(Modifier.height(8.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = { vm.checkFirmware() }, enabled = !fw.running && fw.bundledBuild != null, modifier = Modifier.weight(1f)) {
                    Text("Check")
                }
                Button(onClick = { confirmingUpdate = true }, enabled = !fw.running && fw.bundledBuild != null, modifier = Modifier.weight(1f)) {
                    Text("Update")
                }
            }
            if (fw.running) {
                Spacer(Modifier.height(10.dp))
                val fraction = fw.progress?.let { FwText.fraction(it) }
                if (fraction != null) LinearProgressIndicator(progress = { fraction }, modifier = Modifier.fillMaxWidth())
                else LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
                Spacer(Modifier.height(4.dp))
                if (fw.busy != FwBusy.WAITING) Hint("Keep the app open. Music pauses during the update.")
                TextButton(onClick = { vm.cancelFirmware() }) { Text("Cancel") }
            }
            if (fw.status.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Text(fw.status, style = MaterialTheme.typography.bodyMedium,
                    color = if (fw.error) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface)
            }
            if (fw.bundledBuild == null) Hint("This copy of the app was built without firmware, so it cannot update the device.")
        }
    }

    if (connected && unit.infoSeen) {
        Section("Power") {
            Hint("Restart the device or turn it off.")
            Spacer(Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = { confirmingRestart = true }, enabled = !fw.running, modifier = Modifier.weight(1f)) {
                    Text("Restart")
                }
                OutlinedButton(onClick = { confirmingPowerOff = true }, enabled = !fw.running, modifier = Modifier.weight(1f)) {
                    Text("Power off")
                }
            }
        }
    }

    Section("Your devices") {
        if (units.isEmpty()) Hint("No devices yet. Tap Scan below.")
        units.forEachIndexed { i, u ->
            if (i > 0) HorizontalDivider()
            val mine = u.address == conn.address
            val status = when {
                mine && conn.state == LinkState.READY -> "Connected"
                mine && (conn.state == LinkState.CONNECTING || conn.state == LinkState.BONDING) -> "Connecting..."
                else -> null
            }
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp))
                    .clickable(enabled = !(mine && status != null)) { vm.connect(u.address) }
                    .padding(vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                StatusDot(when (status) {
                    "Connected" -> StatusColours.ok
                    null -> MaterialTheme.colorScheme.outlineVariant
                    else -> StatusColours.busy
                })
                Spacer(Modifier.width(12.dp))
                Column(Modifier.weight(1f)) {
                    Text(u.name, style = MaterialTheme.typography.bodyLarge)
                    Hint(listOfNotNull(status ?: "Tap to connect", u.address).joinToString(" · "))
                }
                IconButton(onClick = { forgetting = u }) { Icon(Icons.Filled.Delete, "Forget ${u.name}") }
            }
        }
    }

    Section("Add a device") {
        Text(
            "The first time, put the device in pairing mode: hold the clock key for 6 s. Android then asks to pair: " +
                "accept it and keep \"contacts access\" off. An unanswered request removes the device's pairing on the phone.",
            style = MaterialTheme.typography.bodyMedium,
        )
        Spacer(Modifier.height(10.dp))
        Row(verticalAlignment = Alignment.CenterVertically) {
            Button(onClick = { if (scan.scanning) vm.stopScan() else vm.scan() }) {
                if (scan.scanning) {
                    CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp, color = MaterialTheme.colorScheme.onPrimary)
                    Spacer(Modifier.width(8.dp))
                    Text("Stop")
                } else {
                    Icon(Icons.Filled.Search, null)
                    Spacer(Modifier.width(8.dp))
                    Text("Scan")
                }
            }
            Spacer(Modifier.width(12.dp))
            Hint(scan.text, Modifier.weight(1f))
        }
    }

    Section("App") {
        InfoLine("Version", BuildConfig.VERSION_NAME)
    }

    if (confirmingUpdate) {
        val image = fw.bundledBuild
        val warning = image?.let { FwText.warning(unit.build, it) }
        val note = image?.let { FwText.controllerNote(unit.build, it) }
        AlertDialog(
            onDismissRequest = { confirmingUpdate = false },
            title = { Text("Update the device?") },
            text = {
                Column {
                    Text("Install ${image?.let { Texts.version(it) } ?: "?"} on ${vm.nameOf(conn.address) ?: "the device"}. " +
                        "The device restarts and the app reconnects. Keep the app open until it is done. Music pauses meanwhile.")
                    if (note != null) {
                        Spacer(Modifier.height(8.dp))
                        Text(note)
                    }
                    if (warning != null) {
                        Spacer(Modifier.height(8.dp))
                        Text(warning, color = MaterialTheme.colorScheme.error)
                    }
                }
            },
            confirmButton = { TextButton(onClick = { confirmingUpdate = false; vm.updateFirmware() }) { Text("Update") } },
            dismissButton = { TextButton(onClick = { confirmingUpdate = false }) { Text("Cancel") } },
        )
    }

    if (confirmingRestart) {
        AlertDialog(
            onDismissRequest = { confirmingRestart = false },
            title = { Text("Restart the device?") },
            text = {
                Text("Restart ${vm.nameOf(conn.address) ?: "the device"} now? Music and alarms stop for a few seconds, " +
                    "then the app reconnects by itself.")
            },
            confirmButton = { TextButton(onClick = { confirmingRestart = false; vm.restartDevice() }) { Text("Restart") } },
            dismissButton = { TextButton(onClick = { confirmingRestart = false }) { Text("Cancel") } },
        )
    }

    if (confirmingPowerOff) {
        AlertDialog(
            onDismissRequest = { confirmingPowerOff = false },
            title = { Text("Power off the device?") },
            text = {
                Text("Turn ${vm.nameOf(conn.address) ?: "the device"} off? Music stops and the app disconnects. " +
                    "With the charger plugged in it keeps charging with its display off. Turn it on again with its power key.")
            },
            confirmButton = { TextButton(onClick = { confirmingPowerOff = false; vm.powerOffDevice() }) { Text("Power off") } },
            dismissButton = { TextButton(onClick = { confirmingPowerOff = false }) { Text("Cancel") } },
        )
    }

    forgetting?.let { u ->
        AlertDialog(
            onDismissRequest = { forgetting = null },
            title = { Text("Forget ${u.name}?") },
            text = { Text("The app forgets this device. The phone's Bluetooth pairing stays; a scan finds it again.") },
            confirmButton = { TextButton(onClick = { forgetting = null; vm.forget(u) }) { Text("Forget") } },
            dismissButton = { TextButton(onClick = { forgetting = null }) { Text("Cancel") } },
        )
    }

    if (restoring) {
        AlertDialog(
            onDismissRequest = { restoring = false },
            title = { Text("Restore settings") },
            text = {
                LazyColumn(Modifier.heightIn(max = 400.dp)) {
                    items(backups) { b ->
                        Text(
                            b.label(),
                            Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp))
                                .clickable { restoring = false; chosen = b }.padding(vertical = 12.dp, horizontal = 4.dp),
                            style = MaterialTheme.typography.bodyLarge,
                        )
                    }
                }
            },
            confirmButton = { TextButton(onClick = { restoring = false }) { Text("Cancel") } },
        )
    }

    chosen?.let { b ->
        val name = vm.nameOf(conn.address) ?: "the connected device"
        AlertDialog(
            onDismissRequest = { chosen = null },
            title = { Text("Restore settings?") },
            text = { Text("Load the settings backed up from ${b.label()} into $name? Its current settings are replaced.") },
            confirmButton = { TextButton(onClick = { chosen = null; vm.restore(b) }) { Text("Restore") } },
            dismissButton = {
                Row {
                    TextButton(onClick = { chosen = null; vm.deleteBackup(b) }) { Text("Delete backup") }
                    TextButton(onClick = { chosen = null }) { Text("Cancel") }
                }
            },
        )
    }
}

@Composable
private fun InfoLine(label: String, value: String) {
    Row(Modifier.fillMaxWidth().padding(vertical = 2.dp)) {
        Text(label, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.weight(1f))
        Text(value, style = MaterialTheme.typography.bodyMedium)
    }
}
