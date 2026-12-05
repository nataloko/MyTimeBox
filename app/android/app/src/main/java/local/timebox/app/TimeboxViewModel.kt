package local.timebox.app

import android.Manifest
import android.annotation.SuppressLint
import android.app.Application
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.ParcelUuid
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import java.time.Instant
import java.time.LocalDate
import java.time.LocalDateTime
import java.time.ZoneId
import java.io.IOException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

private const val SCAN_MS = 10_000L
private const val PREFS = "timebox"
private const val PREF_ADDRESS = "address" // the unit used last: reconnected on start
private const val PREF_UNITS = "units"
private const val PREF_BACKUPS = "backups" // plan 21 B: see BackupList
private const val PROBE_MS = 6_000L // how long the connect time feature queries may stay unanswered
private const val RING_POLL_MS = 5_000L // plan 18 R4: the alarm state asked this often while connected and in view
private const val REFRESH_MS = 4_000L // the pull to refresh spinner at most this long
private const val SYNC_LEAD_MS = 50L // a written line reaches the unit's command handler this long after (measured, see syncTime)
private const val SYNC_TRIES = 10 // seconds to wait for an idle link
private const val CONFIRM_POLL_MS = 5_000L // plan 25: INFO asked this often after an update restart
private const val CONFIRM_MS = 120_000L // and for this long, until the trial is confirmed
private const val TEST_DROP_MS = 15_000L // a link lost this soon after a test ring: the unit paused its radio for it

/** The link as the screens show it. */
data class Connection(val state: LinkState = LinkState.IDLE, val message: String = "Not connected", val address: String? = null)

data class ScanStatus(val scanning: Boolean = false, val text: String = "")

/** One snackbar message. */
data class Note(val text: String, val error: Boolean = false)

/**
 * Holds the link to the unit and its state; the screens observe the flows and call the methods, which send
 * commands. Values come from the unit's replies only (see [UnitStore]).
 */
@SuppressLint("MissingPermission")
class TimeboxViewModel(app: Application) : AndroidViewModel(app), LinkListener {
    private val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    private val link = BleLink(app, this)
    private val store = UnitStore()
    private val classic = ClassicLink(app)

    private val _unit = MutableStateFlow(UnitState())
    val unit: StateFlow<UnitState> = _unit.asStateFlow()
    private val _conn = MutableStateFlow(Connection())
    val conn: StateFlow<Connection> = _conn.asStateFlow()
    private val _units = MutableStateFlow(UnitList.decode(prefs.getString(PREF_UNITS, null)))
    val units: StateFlow<List<KnownUnit>> = _units.asStateFlow()
    private val _backups = MutableStateFlow(BackupList.decode(prefs.getString(PREF_BACKUPS, null)))
    val backups: StateFlow<List<Backup>> = _backups.asStateFlow()
    private val _scan = MutableStateFlow(ScanStatus())
    val scan: StateFlow<ScanStatus> = _scan.asStateFlow()
    private val _refreshing = MutableStateFlow(false)
    val refreshing: StateFlow<Boolean> = _refreshing.asStateFlow()
    /** True while the activity should ask for the Bluetooth permissions. */
    private val _askPermissions = MutableStateFlow(false)
    val askPermissions: StateFlow<Boolean> = _askPermissions.asStateFlow()
    private val _fw = MutableStateFlow(FwScreen())
    val fw: StateFlow<FwScreen> = _fw.asStateFlow()
    private val notes = Channel<Note>(Channel.BUFFERED)
    val messages = notes.receiveAsFlow()

    private var currentAddress: String? = null // the unit being connected or connected
    private var pendingAction: (() -> Unit)? = null
    private var autoTried = false
    private var resumeAddress: String? = null // the unit let go of in onStop, connected again in onStart
    private var inView = false
    private var pollJob: Job? = null
    private var probeJob: Job? = null
    private var scanJob: Job? = null
    private var refreshJob: Job? = null
    private var syncJob: Job? = null
    private var foundCount = 0
    private var testAt = 0L // elapsed realtime of the last test ring
    private var bundledImage: FwImage? = null
    private var fwJob: Job? = null
    private var infoCount = 0 // INFO replies seen: the wait after an update restart takes only newer ones

    init {
        prefs.getString(PREF_ADDRESS, null)?.let { saved -> // the unit of an older app version
            if (_units.value.none { it.address == saved.uppercase() }) saveUnits(UnitList.add(_units.value, KnownUnit("Timebox", saved)))
        }
    }

    init {
        bundledImage = try {
            app.assets.open("firmware/timebox.bin").use { FwImage.parse(it.readBytes()) }
        } catch (_: Exception) { null } // no image bundled at build time: no update offered from the app's own
        _fw.value = FwScreen(bundledBuild = bundledImage?.buildId)
    }

    /** True while a check or the transfer runs: nothing else is sent on the LE link. */
    private val fwTransfer: Boolean get() = _fw.value.busy == FwBusy.CHECKING || _fw.value.busy == FwBusy.UPDATING

    val connected: Boolean get() = link.state == LinkState.READY

    fun nameOf(address: String?): String? = UnitList.nameOf(_units.value, address)

    // ---- lifecycle (from the activity)

    fun onStart() {
        inView = true
        val saved = prefs.getString(PREF_ADDRESS, null)
        val back = resumeAddress
        resumeAddress = null
        when {
            !autoTried && saved != null && link.state == LinkState.IDLE -> { autoTried = true; withPermissions { connectTo(saved) } }
            back != null && link.state == LinkState.DISCONNECTED -> withPermissions { connectTo(back) }
            link.state == LinkState.READY -> startPoll()
        }
    }

    /** [changing]: a configuration change (rotation), after which the same view model is used again at once. */
    fun onStop(changing: Boolean) {
        inView = false
        pollJob?.cancel()
        if (changing) return
        if (fwJob != null) {
            cancelFirmware(if (_fw.value.busy == FwBusy.WAITING) "Stopped watching because the app left the screen. The device carries on by itself."
                else "Stopped because the app left the screen. The device keeps running its current build; update again to carry on.", true)
        }
        stopScan()
        // A unit takes one app link at a time and stops advertising while it has one: let it go
        // while the app is not in view (another phone can then find and use it), and connect
        // again in onStart. Not during pairing: Android's pairing dialog must finish.
        if (link.state == LinkState.READY || link.state == LinkState.CONNECTING) {
            resumeAddress = currentAddress
            link.disconnect("Disconnected while the app was in the background.")
        }
    }

    override fun onCleared() {
        fwJob?.cancel()
        classic.closeActive()
        stopScan()
        link.release()
    }

    // ---- permissions

    private fun hasPermissions(): Boolean {
        val c = getApplication<Application>()
        return PERMISSIONS.all { c.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }
    }

    private fun withPermissions(action: () -> Unit) {
        if (hasPermissions()) action() else { pendingAction = action; _askPermissions.value = true }
    }

    fun onPermissionsResult(granted: Boolean) {
        _askPermissions.value = false
        val action = pendingAction
        pendingAction = null
        if (granted) action?.invoke() else note("Bluetooth permissions are needed (Nearby devices).", true)
    }

    // ---- link callbacks

    override fun onState(state: LinkState, message: String) {
        _conn.value = Connection(state, message, if (state == LinkState.IDLE) null else currentAddress)
        pollJob?.cancel()
        if (state != LinkState.READY) {
            store.disconnected()
            publish()
            _refreshing.value = false
            if (state == LinkState.DISCONNECTED && testAt != 0L && SystemClock.elapsedRealtime() - testAt < TEST_DROP_MS) {
                note("The device paused its Bluetooth for the tune: stop it on the device (any key but the clock key), then Reconnect.", true)
            }
            testAt = 0L
            return
        }
        if (!fwTransfer) store.connectQueries().forEach { link.send(it) }
        syncTime(quiet = true)
        startProbeTimer()
        startPoll()
    }

    override fun onReply(reply: Reply) {
        for (o in store.onReply(reply, LocalDateTime.now())) {
            when (o) {
                is StoreOut.Send -> link.send(o.line)
                is StoreOut.Message -> note(o.text, o.error)
                is StoreOut.UnitName -> currentAddress?.let { a ->
                    if (nameOf(a) != o.name) saveUnits(UnitList.add(_units.value, KnownUnit(o.name, a)))
                }
                is StoreOut.BackupMade -> {
                    val name = nameOf(currentAddress) ?: "Timebox"
                    saveBackups(BackupList.add(_backups.value, Backup(name, System.currentTimeMillis() / 1000, o.hex)))
                    note("Settings of $name backed up.")
                }
            }
        }
        if (reply.word == "INFO") { _refreshing.value = false; infoCount++ }
        publish()
    }

    private fun publish() { _unit.value = store.state }

    private fun note(text: String, error: Boolean = false) { notes.trySend(Note(text, error)) }

    private fun startProbeTimer() {
        probeJob?.cancel()
        probeJob = viewModelScope.launch { delay(PROBE_MS); store.probesTimedOut() }
    }

    private fun startPoll() {
        pollJob?.cancel()
        if (!inView) return
        pollJob = viewModelScope.launch {
            while (isActive) {
                delay(RING_POLL_MS)
                if (link.state != LinkState.READY) break
                if (!fwTransfer) link.send(Protocol.ALARM_READ)
            }
        }
    }

    // ---- units

    private fun saveUnits(list: List<KnownUnit>) {
        _units.value = list
        prefs.edit().putString(PREF_UNITS, UnitList.encode(list)).apply()
    }

    /** Connects to a unit (the link drops the current one first) and remembers it as the last used. */
    fun connect(address: String) {
        stopScan()
        withPermissions { connectTo(address) }
    }

    /** Reconnects to the unit used last; false when there is none. */
    fun reconnect(): Boolean {
        val a = currentAddress ?: prefs.getString(PREF_ADDRESS, null) ?: return false
        connect(a)
        return true
    }

    private fun connectTo(address: String) {
        val a = address.uppercase()
        if (a != currentAddress) store.reset() // another unit: nothing of the last one stays on screen
        currentAddress = a
        publish()
        prefs.edit().putString(PREF_ADDRESS, a).apply()
        link.connect(a)
    }

    fun forget(u: KnownUnit) {
        if (currentAddress == u.address && link.state != LinkState.IDLE) {
            link.disconnect()
            currentAddress = null
            store.reset()
            publish()
            _conn.value = Connection()
        }
        if (prefs.getString(PREF_ADDRESS, null)?.uppercase() == u.address) prefs.edit().remove(PREF_ADDRESS).apply()
        saveUnits(UnitList.remove(_units.value, u.address))
        note("${u.name} forgotten (the phone's pairing stays).")
    }

    // ---- scanning

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            val d = result.device
            val name = try { d.name } catch (e: SecurityException) { null } ?: "(no name)"
            val before = _units.value.size
            saveUnits(UnitList.add(_units.value, KnownUnit(name, d.address)))
            if (_units.value.size > before) foundCount++
        }

        override fun onScanFailed(errorCode: Int) {
            scanJob?.cancel()
            _scan.value = ScanStatus(false, "Scan failed ($errorCode)")
        }
    }

    fun scan() = withPermissions { startScan() }

    private fun scanner() = getApplication<Application>().getSystemService(BluetoothManager::class.java).adapter?.bluetoothLeScanner

    private fun startScan() {
        if (_scan.value.scanning) return
        val s = scanner()
        if (s == null) {
            _scan.value = ScanStatus(false, "Bluetooth is off or unavailable.")
            return
        }
        foundCount = 0
        val filters = listOf(ScanFilter.Builder().setServiceUuid(ParcelUuid(TIMEBOX_SERVICE_UUID)).build())
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        s.startScan(filters, settings, scanCallback)
        _scan.value = ScanStatus(true, "Scanning...")
        scanJob = viewModelScope.launch { delay(SCAN_MS); stopScan() }
    }

    fun stopScan() {
        if (!_scan.value.scanning) return
        scanJob?.cancel()
        try { scanner()?.stopScan(scanCallback) } catch (_: SecurityException) {}
        _scan.value = ScanStatus(false, "Scan done, $foundCount new. Tap a device to connect.")
    }

    // ---- commands

    private fun cmd(line: String) {
        if (fwTransfer) { note("An update is running.", true); return }
        if (link.state != LinkState.READY) { note("Not connected.", true); return }
        link.send(line)
    }

    /** Sends [line] and shows [text] when its reply `@@<word> [ok]` arrives. */
    private fun cmdAck(line: String, word: String, text: String, okOnly: Boolean = true) {
        if (fwTransfer) { note("An update is running.", true); return }
        if (link.state != LinkState.READY) { note("Not connected.", true); return }
        store.expect(word, okOnly, text)
        link.send(line)
    }

    /** The reply `@@POWER restart` / `@@POWER off` comes first; the device acts 500 ms later. Older firmware answers an error. */
    fun restartDevice() = cmdAck(Protocol.POWER_RESTART, "POWER", "Restarting the device...", okOnly = false)

    fun powerOffDevice() = cmdAck(Protocol.POWER_OFF, "POWER", "Powering off...", okOnly = false)

    fun refresh() {
        if (link.state != LinkState.READY || fwTransfer) { _refreshing.value = false; return }
        _refreshing.value = true
        store.refreshQueries().forEach { link.send(it) }
        startProbeTimer()
        refreshJob?.cancel()
        refreshJob = viewModelScope.launch { delay(REFRESH_MS); _refreshing.value = false }
    }

    /**
     * The unit takes the time it is sent as the time the line arrives. Sent with the fraction of a second cut off,
     * it ran up to 1 s behind the phone; so the line goes out [SYNC_LEAD_MS] (the time to reach the unit) before
     * one of the phone's seconds starts and carries that second (as the bench tool's `time-sync` does), and only
     * when the link is idle: behind other commands (the connect queries) it would leave late, so a busy second is
     * skipped. [quiet]: at connect, no message.
     */
    fun syncTime(quiet: Boolean = false) {
        if (fwTransfer) { if (!quiet) note("An update is running.", true); return }
        if (link.state != LinkState.READY) { if (!quiet) note("Not connected.", true); return }
        syncJob?.cancel()
        syncJob = viewModelScope.launch {
            repeat(SYNC_TRIES) {
                val now = System.currentTimeMillis()
                var second = now / 1000 + 1
                if (second * 1000 - now < SYNC_LEAD_MS + 50) second++
                delay(second * 1000 - SYNC_LEAD_MS - System.currentTimeMillis())
                if (link.state != LinkState.READY) { if (!quiet) note("Not connected.", true); return@launch }
                if (!link.isIdle()) return@repeat // try the next second
                if (!quiet) store.expect("TIME", true, "Time synced.")
                link.send(Protocol.time(LocalDateTime.ofInstant(Instant.ofEpochMilli(second * 1000), ZoneId.systemDefault())))
                link.send(Protocol.INFO)
                return@launch
            }
            if (!quiet) note("The link stayed busy: the time was not synced.", true)
        }
    }

    fun setVolume(v: Int) = cmd(Protocol.volume(v.coerceIn(0, 100)))
    fun setBrightness(b: Int) = cmd(Protocol.brightness(b.coerceIn(1, 15)))
    fun setDim(on: Boolean) = cmd(Protocol.brightAuto(on))
    fun setNightLevel(level: Int) = cmd(Protocol.brightNight(level.coerceIn(1, 15)))
    fun setNightTimes(from: Int, to: Int) = cmd(Protocol.brightTimes(from, to))
    fun setHour12(on: Boolean) = cmd(Protocol.hour12(on))
    fun setLoudness(on: Boolean) = cmd(Protocol.loudness(on))
    fun setAutoConnect(on: Boolean) = cmd(Protocol.autoConnect(on))
    fun setMode(m: String) = cmd(Protocol.mode(m))
    fun animPrev() = cmd(Protocol.animPrev())
    fun animNext() = cmd(Protocol.animNext())
    fun setLegacyColour(k: Int) { cmd(Protocol.colour(k)); cmd(Protocol.INFO) }
    fun setHourColour(c: ClockColour) = cmd(Protocol.colourHour(c))
    fun setMinuteColour(c: ClockColour) = cmd(Protocol.colourMinute(c))
    fun setFont(n: Int) = cmd(Protocol.font(n))
    fun setFace(n: Int) = cmd(Protocol.face(n))
    fun setFaceNight(on: Boolean) = cmd(Protocol.faceNight(on))
    fun setVis(n: Int) = cmd(Protocol.vis(n))
    fun setVisRainbow(on: Boolean) = cmd(Protocol.visRainbow(on))

    fun setMusicDisplay(m: String) {
        cmd(Protocol.musicDisplay(m))
        if (m == "vis") cmd(Protocol.VIS_READ)
    }

    // ---- alarms

    /**
     * Saves alarm [n] (the device puts it in use and turns it on). [snooze] and [times] are sent only to firmware
     * that lists snooze settings.
     */
    fun saveAlarm(n: Int, hour: Int, minute: Int, days: Int, sound: Int, volume: Int, snooze: Int? = null, times: Int = 0) {
        val count = _unit.value.soundCount
        val withSnooze = if (_unit.value.hasSnooze) snooze else null
        cmdAck(Protocol.alarmSet(n, hour, minute, days, sound.coerceIn(0, count), volume, count, withSnooze, times),
            "ALARM", "Alarm ${Protocol.clockText(hour * 60 + minute)} saved.")
        cmd(Protocol.ALARM_READ)
    }

    /** The switch on an alarm's card: on saves the alarm as the unit has it, off turns it off. */
    fun setAlarmOn(n: Int, on: Boolean) {
        val name = _unit.value.alarmName(n)
        if (on) {
            val a = _unit.value.alarms[n] ?: return
            val count = _unit.value.soundCount
            cmdAck(Protocol.alarmSet(n, a.hour, a.minute, a.days, a.sound.coerceIn(0, count), a.volume, count),
                "ALARM", "Alarm $name on.")
        } else {
            cmdAck(Protocol.alarmOff(n), "ALARM", "Alarm $name off.")
        }
        cmd(Protocol.ALARM_READ)
    }

    /** Frees alarm [n] (plan 24 firmware only). */
    fun deleteAlarm(n: Int) {
        if (!_unit.value.hasSnooze) { note("This device cannot delete alarms.", true); return }
        val name = _unit.value.alarmName(n)
        cmdAck(Protocol.alarmClear(n), "ALARM", "Alarm $name deleted.")
        cmd(Protocol.ALARM_READ)
    }

    /** Rings alarm [n] as the unit has it saved (plan 18: with the radio on when the unit has the memory). */
    fun testAlarm(n: Int) {
        if (!connected) { note("Not connected.", true); return }
        testAt = SystemClock.elapsedRealtime()
        cmdAck(Protocol.alarmRing(n), "ALARM", "Alarm ${_unit.value.alarmName(n)} rings.")
        cmd(Protocol.ALARM_READ)
    }

    fun stopAlarm() {
        cmdAck(Protocol.ALARM_STOP, "ALARM", "Alarm stopped.")
        cmd(Protocol.ALARM_READ)
    }

    fun snooze() {
        cmdAck(Protocol.ALARM_SNOOZE, "ALARM", "Snoozed.")
        cmd(Protocol.ALARM_READ)
    }

    /** [mask]: bit n-1 for alarm n. Firmware without snooze (two alarms) takes the older words. */
    fun setHoliday(from: LocalDate, to: LocalDate, mask: Int) {
        if (mask == 0) { note("Choose at least one alarm.", true); return }
        cmdAck(Protocol.holidaySet(from, to, mask, legacy = !_unit.value.hasSnooze), "HOLIDAY", "Holiday set.", okOnly = false)
    }

    fun clearHoliday() = cmdAck(Protocol.HOLIDAY_OFF, "HOLIDAY", "Holiday cleared.", okOnly = false)

    // ---- firmware update (plan 25)

    // The app installs only the firmware bundled into it at build time (the user, 2026-11-17: firmware and app go
    // together, no manual upload).

    /** Dry run: what would change; nothing is written. */
    fun checkFirmware() = startFirmware(FwBusy.CHECKING)

    fun updateFirmware() {
        FwText.batteryRefusal(_unit.value.batteryPct, _unit.value.charging)?.let { note(it, true); return }
        startFirmware(FwBusy.UPDATING)
    }

    private fun startFirmware(mode: FwBusy) {
        if (fwJob != null) return
        val img = bundledImage
        if (img == null) { note("This copy of the app was built without firmware.", true); return }
        if (link.state != LinkState.READY) { note("Connect to the device first.", true); return }
        withPermissions { launchFirmware(mode, img) }
    }

    private fun launchFirmware(mode: FwBusy, img: FwImage) {
        val dev = classic.findBonded(_unit.value.classicAddress, nameOf(currentAddress))
        if (dev == null) {
            note("Pair this phone with the device in Android's Bluetooth settings first.", true)
            return
        }
        pollJob?.cancel()
        syncJob?.cancel()
        _fw.update { it.copy(busy = mode, progress = FwProgress(FwPhase.CONNECTING), status = FwText.progress(FwProgress(FwPhase.CONNECTING)), error = false) }
        fwJob = viewModelScope.launch {
            try {
                val updater = FwUpdater(classic.connector(dev), img, onProgress = { p ->
                    // after Cancel (busy IDLE) the worker may still report once before its socket closes: ignored
                    _fw.update { if (it.busy == FwBusy.IDLE) it else it.copy(progress = p, status = FwText.progress(p)) }
                })
                if (mode == FwBusy.CHECKING) {
                    finishFirmware(FwText.check(updater.check()), false)
                } else {
                    awaitConfirmation(img.buildId, updater.install().checked)
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // Cancel closes the socket, so the worker ends with a lost link; cancelFirmware's "Cancelled." stays
                if (!isActive) return@launch
                when (e) {
                    is FwException -> finishFirmware(e.message ?: "The update failed.", true)
                    is IOException -> finishFirmware("The Bluetooth link failed: ${e.message ?: "unknown error"}.", true)
                    is SecurityException -> finishFirmware("Bluetooth permission is missing.", true)
                    else -> throw e
                }
            } finally {
                classic.closeActive()
            }
        }
    }

    private fun finishFirmware(text: String, error: Boolean) {
        fwJob = null
        _fw.update { it.copy(busy = FwBusy.IDLE, progress = null, status = text, error = error) }
        if (link.state == LinkState.READY) startPoll()
    }

    /**
     * After SWITCH: the LE link comes back by itself (or is asked to), INFO every 5 s until the trial is confirmed or
     * closed. [checked] false: the update link did not open after the restart (finding 6), so only INFO tells which
     * build runs.
     */
    private suspend fun awaitConfirmation(build: String, checked: Boolean) {
        _fw.update { it.copy(busy = FwBusy.WAITING, progress = null, status = "Restarting", error = false) }
        val seen = infoCount
        var runs = checked // the new build is known to run (the update link's READY, or an INFO naming it)
        var other = 0 // INFO replies that name another build: two in a row, so a late reply of the old link does not count
        val end = SystemClock.elapsedRealtime() + CONFIRM_MS
        while (SystemClock.elapsedRealtime() < end) {
            when (link.state) {
                LinkState.READY -> link.send(Protocol.INFO)
                LinkState.IDLE, LinkState.DISCONNECTED -> currentAddress?.let { connectTo(it) }
                else -> {}
            }
            delay(CONFIRM_POLL_MS)
            if (infoCount == seen) continue
            val u = _unit.value
            other = if (u.build != null && u.build != build) other + 1 else 0
            if (u.build == build) runs = true
            when {
                other >= 2 -> { finishFirmware("The device went back to its previous build.", true); return }
                // the new build's own confirmation: without the update link's check (finding 6) the old build may answer
                u.trial == "confirmed" && u.build == build -> { finishFirmware("Confirmed. The device runs ${Texts.version(build)}.", false); return }
                u.trial == "closed" -> { finishFirmware("The device went back to its previous build.", true); return }
                else -> _fw.update {
                    it.copy(status = if (u.build == build) "Running ${Texts.version(build)}, checking (trial ${u.trial ?: "?"})"
                        else "Checking which build runs...")
                }
            }
        }
        finishFirmware(if (runs) "The new build runs but is not confirmed yet. Check the device again in a minute."
            else "The app could not reach the device after its restart. The device checks the new build itself and goes " +
                "back to the previous one if it does not start. Connect again in a minute to see which build runs.", true)
    }

    /** Stops a check or an update (or the wait after it) and closes the update socket. */
    fun cancelFirmware(text: String = "Cancelled.", error: Boolean = false) {
        val job = fwJob ?: return
        fwJob = null
        job.cancel()
        classic.closeActive()
        _fw.update { it.copy(busy = FwBusy.IDLE, progress = null, status = text, error = error) }
        if (inView && link.state == LinkState.READY) startPoll()
    }

    // ---- settings backup

    private fun saveBackups(list: List<Backup>) {
        _backups.value = list
        prefs.edit().putString(PREF_BACKUPS, BackupList.encode(list)).apply()
    }

    fun backUp() {
        if (!connected) { note("Connect to a device first.", true); return }
        store.startBackup()
        note("Backing up...")
        link.send(Protocol.SETTINGS_DUMP)
    }

    fun restore(b: Backup) {
        if (!connected) { note("Connect to a device first.", true); return }
        store.startRestore()
        note("Restoring...")
        link.send(Protocol.settingsLoad(b.hex))
    }

    fun deleteBackup(b: Backup) {
        saveBackups(BackupList.remove(_backups.value, b))
        note("Backup deleted.")
    }

    companion object {
        val PERMISSIONS = arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
    }
}
