package local.timebox.app.ui

import android.text.format.DateFormat
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Home
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.launch
import local.timebox.app.Connection
import local.timebox.app.LinkState
import local.timebox.app.RingState
import local.timebox.app.Texts
import local.timebox.app.TimeboxViewModel
import local.timebox.app.UnitState

enum class Tab(val label: String, val icon: ImageVector) {
    HOME("Home", Icons.Filled.Home),
    ALARMS("Alarms", TbIcons.Alarm),
    DISPLAY("Display", TbIcons.Display),
    UNITS("Devices", TbIcons.Unit),
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TimeboxApp(vm: TimeboxViewModel) {
    val unit by vm.unit.collectAsStateWithLifecycle()
    val conn by vm.conn.collectAsStateWithLifecycle()
    val refreshing by vm.refreshing.collectAsStateWithLifecycle()
    val fw by vm.fw.collectAsStateWithLifecycle()
    val view = LocalView.current
    DisposableEffect(fw.running) { // plan 25: the update must not be cut by the screen turning off, on any tab
        view.keepScreenOn = fw.running
        onDispose { view.keepScreenOn = false }
    }
    var tab by rememberSaveable { mutableStateOf(Tab.HOME) }
    val snackbar = remember { SnackbarHostState() }
    val scope = rememberCoroutineScope()
    LaunchedEffect(Unit) {
        vm.messages.collect { n ->
            snackbar.currentSnackbarData?.dismiss() // the newest message replaces the one shown
            scope.launch {
                snackbar.showSnackbar(n.text, withDismissAction = n.error,
                    duration = if (n.error) SnackbarDuration.Long else SnackbarDuration.Short)
            }
        }
    }
    val connected = conn.state == LinkState.READY

    Scaffold(
        topBar = { TopBar(vm, conn, unit, onAddUnit = { tab = Tab.UNITS }) },
        bottomBar = {
            NavigationBar {
                for (t in Tab.entries) {
                    NavigationBarItem(
                        selected = tab == t,
                        onClick = { tab = t },
                        icon = { Icon(t.icon, contentDescription = null) },
                        label = { Text(t.label) },
                    )
                }
            }
        },
        snackbarHost = { SnackbarHost(snackbar) },
    ) { padding ->
        Column(Modifier.padding(padding).consumeWindowInsets(padding).fillMaxSize()) {
            if (!connected) ConnectionBanner(vm, conn, onUnits = { tab = Tab.UNITS })
            if (connected && unit.ring.kind != RingState.Kind.IDLE) RingCard(unit, vm)
            val body: @Composable () -> Unit = {
                Column(
                    Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 16.dp, vertical = 12.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    when (tab) {
                        Tab.HOME -> HomeScreen(vm, unit, connected)
                        Tab.ALARMS -> AlarmsScreen(vm, unit, connected)
                        Tab.DISPLAY -> DisplayScreen(vm, unit, connected)
                        Tab.UNITS -> UnitsScreen(vm, unit, conn)
                    }
                    Spacer(Modifier.height(8.dp))
                }
            }
            if (tab == Tab.UNITS) body()
            else PullToRefreshBox(isRefreshing = refreshing, onRefresh = { vm.refresh() }, modifier = Modifier.fillMaxSize()) { body() }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun TopBar(vm: TimeboxViewModel, conn: Connection, unit: UnitState, onAddUnit: () -> Unit) {
    val units by vm.units.collectAsStateWithLifecycle()
    var menu by remember { mutableStateOf(false) }
    val name = vm.nameOf(conn.address) ?: if (units.isEmpty()) "MyTimeBox" else "No device"
    TopAppBar(
        colors = TopAppBarDefaults.topAppBarColors(containerColor = MaterialTheme.colorScheme.surfaceContainerLow),
        title = {
            Box {
                TextButton(onClick = { menu = true }, contentPadding = PaddingValues(horizontal = 4.dp)) {
                    Text(name, style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Icon(Icons.Filled.ArrowDropDown, contentDescription = "Switch device", tint = MaterialTheme.colorScheme.onSurface)
                }
                DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
                    for (u in units) {
                        val mine = u.address == conn.address
                        DropdownMenuItem(
                            text = { Column { Text(u.name); Hint(u.address) } },
                            leadingIcon = { if (mine) Icon(Icons.Filled.Check, null) else Spacer(Modifier.size(24.dp)) },
                            onClick = { menu = false; if (!(mine && conn.state == LinkState.READY)) vm.connect(u.address) },
                        )
                    }
                    if (units.isNotEmpty()) HorizontalDivider()
                    DropdownMenuItem(
                        text = { Text("Add a device") },
                        leadingIcon = { Icon(Icons.Filled.Add, null) },
                        onClick = { menu = false; onAddUnit() },
                    )
                }
            }
        },
        actions = {
            val (colour, text) = when (conn.state) {
                LinkState.READY -> StatusColours.ok to "Connected"
                LinkState.CONNECTING, LinkState.BONDING -> StatusColours.busy to "Connecting"
                else -> StatusColours.off to "Not connected"
            }
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(end = 16.dp)) {
                StatusDot(colour, Modifier.semantics { contentDescription = text })
                if (conn.state != LinkState.READY) { // connected: the dot and the battery say enough
                    Spacer(Modifier.width(6.dp))
                    Text(text, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (conn.state == LinkState.READY && unit.batteryPct != null) {
                    Spacer(Modifier.width(14.dp))
                    BatteryGlyph(unit.batteryPct, unit.charging)
                    Spacer(Modifier.width(4.dp))
                    Text("${unit.batteryPct}%", style = MaterialTheme.typography.labelLarge)
                }
            }
        },
    )
}

/** Not connected: why, and what to do (Reconnect, or add a unit). */
@Composable
private fun ConnectionBanner(vm: TimeboxViewModel, conn: Connection, onUnits: () -> Unit) {
    val units by vm.units.collectAsStateWithLifecycle()
    val busy = conn.state == LinkState.CONNECTING || conn.state == LinkState.BONDING
    Card(
        modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 12.dp),
        colors = CardDefaults.cardColors(
            containerColor = if (busy) MaterialTheme.colorScheme.secondaryContainer else MaterialTheme.colorScheme.surfaceContainerHighest,
        ),
        shape = RoundedCornerShape(20.dp),
    ) {
        Column(Modifier.padding(16.dp)) {
            val title = when {
                conn.state == LinkState.BONDING -> "Pairing"
                busy -> "Connecting to ${vm.nameOf(conn.address) ?: "the unit"}"
                units.isEmpty() -> "No device yet"
                else -> "Not connected"
            }
            Text(title, style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
            val detail = when {
                units.isEmpty() && conn.state == LinkState.IDLE -> "Add your TimeBox on the Devices tab."
                conn.state == LinkState.IDLE -> "Controls work once a device is connected."
                else -> conn.message
            }
            Spacer(Modifier.height(4.dp))
            Text(detail, style = MaterialTheme.typography.bodyMedium)
            Spacer(Modifier.height(10.dp))
            if (busy) {
                LinearProgressIndicator(Modifier.fillMaxWidth())
            } else if (units.isEmpty()) {
                Button(onClick = onUnits) { Text("Add a device") }
            } else {
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(onClick = { if (!vm.reconnect()) onUnits() }) { Text("Reconnect") }
                    TextButton(onClick = onUnits) { Text("Devices") }
                }
            }
        }
    }
}

/** An alarm rings or is snoozed: on every screen, with large Snooze and Stop. */
@Composable
private fun RingCard(unit: UnitState, vm: TimeboxViewModel) {
    val ring = unit.ring
    val h24 = DateFormat.is24HourFormat(LocalContext.current)
    val ringing = ring.kind == RingState.Kind.RINGING
    Card(
        modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 12.dp),
        colors = CardDefaults.cardColors(
            containerColor = if (ringing) MaterialTheme.colorScheme.tertiaryContainer else MaterialTheme.colorScheme.secondaryContainer,
        ),
        shape = RoundedCornerShape(24.dp),
    ) {
        Column(Modifier.padding(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(TbIcons.Alarm, null, modifier = Modifier.size(28.dp))
                Spacer(Modifier.width(10.dp))
                Text(Texts.ring(ring, unit.alarms[ring.n]?.let { Texts.time(it.hour, it.minute, h24) }) ?: "", style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.SemiBold)
            }
            Spacer(Modifier.height(14.dp))
            // Snooze, when offered, is the big button (the user, 2026-11-16); Stop sits below it, smaller
            val snooze = ringing && unit.canSnooze(ring)
            if (snooze) {
                FilledTonalButton(onClick = { vm.snooze() }, modifier = Modifier.fillMaxWidth().height(80.dp)) {
                    Icon(TbIcons.Snooze, null, modifier = Modifier.size(30.dp))
                    Spacer(Modifier.width(10.dp))
                    Text(unit.snoozesLeft(ring)?.let { "Snooze ($it left)" } ?: "Snooze", style = MaterialTheme.typography.headlineSmall)
                }
                Spacer(Modifier.height(10.dp))
            }
            Button(
                onClick = { vm.stopAlarm() },
                modifier = Modifier.fillMaxWidth().height(if (snooze) 48.dp else 56.dp),
                colors = ButtonDefaults.buttonColors(containerColor = MaterialTheme.colorScheme.tertiary),
            ) {
                Icon(TbIcons.Stop, null)
                Spacer(Modifier.width(8.dp))
                Text("Stop", style = if (snooze) MaterialTheme.typography.titleSmall else MaterialTheme.typography.titleMedium)
            }
        }
    }
}

/** Shown on a screen that has nothing from the unit yet. */
@Composable
fun NothingYet(connected: Boolean) {
    Box(Modifier.fillMaxWidth().padding(vertical = 48.dp), contentAlignment = Alignment.Center) {
        Text(
            if (connected) "Reading the device..." else "Connect to a device to see its settings.",
            style = MaterialTheme.typography.bodyLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
