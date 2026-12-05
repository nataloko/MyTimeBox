package local.timebox.app

/** What the update section shows (plan 25). Pure Kotlin. */
enum class FwBusy { IDLE, CHECKING, UPDATING, WAITING }

data class FwScreen(
    /** Build id of the image bundled in the app, the only one it installs; null: built without one. */
    val bundledBuild: String? = null,
    val busy: FwBusy = FwBusy.IDLE,
    val progress: FwProgress? = null,
    val status: String = "",
    val error: Boolean = false,
) {
    /** True while the transfer or the wait for the restart runs (the screen stays on). */
    val running: Boolean get() = busy != FwBusy.IDLE
}

object FwText {
    // a suffix may hold digits too (-p25a, -dirty-ownhost)
    private val BUILD_ID = Regex("""^platform-v(\d+)-(\d+)-g([0-9a-f]+)((?:-[a-z0-9]+)*)$""")

    /** Fraction of the progress bar; null: no known length (the bar spins). */
    fun fraction(p: FwProgress): Float? =
        if ((p.phase == FwPhase.WRITING || p.phase == FwPhase.COMPARING) && p.total > 0) p.done.toFloat() / p.total else null

    fun progress(p: FwProgress): String = when (p.phase) {
        FwPhase.CONNECTING -> "Connecting to the device..."
        FwPhase.COMPARING -> "Comparing the images..."
        FwPhase.ERASING -> "Erasing..."
        FwPhase.WRITING -> if (p.total > 0) "Writing sector ${minOf(p.done + 1, p.total)} of ${p.total}" else "Writing..."
        FwPhase.VERIFYING -> "Checking what was written..."
        FwPhase.SWITCHING -> "Switching to the new build..."
        FwPhase.RESTARTING -> "Restarting"
        FwPhase.CHECKING -> "Checking the new build..."
    }

    /** The dry run's answer. */
    fun check(c: FwCheck): String =
        if (c.identical) "Nothing to write: the device's other slot holds this build already. An update only switches to it."
        else "${c.differing} of ${Fw.SECTORS} sectors would change."

    // plan 20 M8.3: the default build runs the own controller and host and carries this tag; a build without it
    // runs the stock controller (BBLib2, firmware/build.sh BT=1 until plan 20 M8.4; a device may still run one)
    private const val OWN = "ownhost"

    private fun tags(m: MatchResult): List<String> = m.groupValues[4].split('-').filter { it.isNotEmpty() }

    /**
     * The warning for the confirmation (D4: any different build may be installed): the device runs a test build
     * (a suffix after the git describe part other than the default's -ownhost, such as -dirty or -maint) or a
     * higher commit count than the image. Null: nothing to warn about.
     */
    fun warning(deviceBuild: String?, imageBuild: String): String? {
        if (deviceBuild == null) return null
        val d = BUILD_ID.find(deviceBuild)
            ?: return "The device runs a build the app does not recognise ($deviceBuild). It is replaced by $imageBuild."
        val img = BUILD_ID.find(imageBuild)
        val warn = ArrayList<String>()
        if (tags(d).any { it != OWN }) warn.add("The device runs a test build ($deviceBuild). Its changes are lost.")
        val dc = d.groupValues[2].toIntOrNull()
        val ic = img?.groupValues?.get(2)?.toIntOrNull()
        if (dc != null && ic != null && dc > ic) warn.add("The device runs a newer build (${Texts.version(deviceBuild)}) than the one to install (${Texts.version(imageBuild)}).")
        return warn.takeIf { it.isNotEmpty() }?.joinToString(" ")
    }

    /**
     * A note for the confirmation when the update changes the device's Bluetooth controller (plan 20 M8.3: the
     * stock one to the custom one, or back). Both share the key region and the settings record, so nothing is lost.
     * Null: the same controller, or a device build the app does not recognise (the warning names that).
     */
    fun controllerNote(deviceBuild: String?, imageBuild: String): String? {
        val d = deviceBuild?.let { BUILD_ID.find(it) } ?: return null
        val img = BUILD_ID.find(imageBuild) ?: return null
        val fromOwn = OWN in tags(d)
        val toOwn = OWN in tags(img)
        return when {
            fromOwn == toOwn -> null
            toOwn -> "This update moves the device from the stock Bluetooth controller to the custom one. Its pairings and settings carry over."
            else -> "This update moves the device back to the stock Bluetooth controller. Its pairings and settings carry over."
        }
    }

    /** D6: the reason to refuse an update for the battery, else null. */
    fun batteryRefusal(pct: Int?, charging: Boolean): String? =
        if (pct != null && pct < 20 && !charging) "The battery is at $pct %. Charge the device first: an update needs at least 20 %, or the charger." else null
}
