package local.timebox.app

import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.LinkedBlockingQueue
import kotlin.concurrent.thread
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlin.coroutines.cancellation.CancellationException

/*
 * The normal Bluetooth install of tools/update.py (plan 25), over a plain stream: no Android here, so
 * the JVM tests run it against the host simulator of the firmware (firmware/test/host_updbt.c).
 */

/** An open update link: the streams of an RFCOMM socket (or a test socket). */
interface FwTransport {
    val input: InputStream
    val output: OutputStream
    fun close()
}

/** Opens one connection attempt to the device's update service; blocks, throws [IOException]. */
fun interface FwConnector {
    fun connectOnce(): FwTransport
}

/** The waits of update.py; [scale] shrinks the frame timeouts for tests. */
data class FwTiming(
    val readyWaitMs: Long = 10_000,
    val connectWaitMs: Long = 20_000,
    val reconnectWaitMs: Long = 60_000,
    val settleMs: Long = 5_000, // after the SWITCH ACK the device restarts and needs about 5 s to boot
    val retryGapMs: Long = 2_000,
    val nakGapMs: Long = 300,
    val scale: Double = 1.0,
)

enum class FwPhase { CONNECTING, COMPARING, ERASING, WRITING, VERIFYING, SWITCHING, RESTARTING, CHECKING }

/** [done] of [total] steps of a phase (sectors while writing, 64 KiB blocks while comparing). */
data class FwProgress(val phase: FwPhase, val done: Int = 0, val total: Int = 0)

enum class FwFailure { REFUSED, LINK_LOST, NO_CONNECTION, FAILED, WRONG_BUILD }

/** A failed check or install; [message] is for the screen, [reason] the device's NAK word. */
class FwException(message: String, val kind: FwFailure, val reason: String? = null) : Exception(message)

/** What a dry run found. */
data class FwCheck(
    val deviceBuild: String,
    val running: Int,
    val target: Int,
    val identical: Boolean, // the inactive slot holds this image already
    val differing: Int, // sectors of [Fw.SECTORS] that differ
    val eraseFrames: Int,
    val toWrite: Int, // the differing sectors that are not blank in the image
)

/**
 * The device restarted on the new build. [checked] false: the update link did not open again after the restart, so
 * the slot and build that run are not known yet; the caller checks them over the app link (plan 25 finding 6).
 */
data class FwInstalled(val slot: Int, val build: String, val checked: Boolean = true)

internal class LinkLost(message: String) : IOException(message)

/** The device's reply words of one frame: `@@ACK|@@NAK|@@CRC <seq> ...`; null for any other line. */
internal fun parseFwReply(line: String): List<String>? {
    val words = line.trim().split(Regex("\\s+"))
    if (words.size < 2 || words[0] !in setOf("@@ACK", "@@NAK", "@@CRC")) return null
    return words
}

/** `@@READY v2 slot=007a0000 ...` to `version` and the fields. */
internal fun parseFwReady(line: String): Map<String, String> {
    val parts = line.trim().split(Regex("\\s+"))
    val out = LinkedHashMap<String, String>()
    out["version"] = parts.getOrElse(1) { "" }
    for (p in parts.drop(2)) {
        val eq = p.indexOf('=')
        if (eq > 0) out[p.substring(0, eq)] = p.substring(eq + 1)
    }
    return out
}

internal object FwFrame {
    const val PING = 1
    const val ERASE = 2
    const val WRITE = 3
    const val CRC = 4
    const val ABORT = 6
    const val SWITCH = 7

    /** `"TBXF"`, type, flags 0, seq, off, len, arg, payload, CRC32 of all before it; little endian. */
    fun encode(type: Int, seq: Int, off: Int = 0, len: Int = 0, arg: Long = 0, payload: ByteArray = ByteArray(0)): ByteArray {
        val b = ByteBuffer.allocate(20 + payload.size + 4).order(ByteOrder.LITTLE_ENDIAN)
        b.put("TBXF".toByteArray(Charsets.US_ASCII))
        b.put(type.toByte()).put(0)
        b.putShort((seq and 0xFFFF).toShort())
        b.putInt(off).putInt(len).putInt(arg.toInt())
        b.put(payload)
        b.putInt(Fw.crc32(b.array(), 0, 20 + payload.size).toInt())
        return b.array()
    }
}

private val RETRY_REASONS = setOf("crc", "flash")
private const val TRIES = 5
private const val EOF_MARK = "\u0000EOF"

/** What a refusal means, in plain words (update.py's HINTS reworded for the screen). */
internal fun refusalText(reason: String, extra: String): String = when (reason) {
    "trial" -> "The device is still checking its last update. Try again in a minute."
    "noslot" -> "The device has no second slot to write to. Restart the device and try again."
    "table" -> "The device cannot change its slot table. It needs a one time setup from the computer."
    "maint" -> "The device runs a service build that cannot take updates from the phone."
    "image" -> "The device found no firmware in the slot after the transfer. Try again."
    "nocrc" -> "The device did not check the whole image after the last change. Try again."
    "badcrc" -> "The device read back a different image than the one sent. Try again."
    else -> "The device refused the update ($reason${if (extra.isEmpty()) "" else " $extra"})."
}

/** One open link: frames out, text lines in (a reader thread, so waits can time out and be cancelled). */
internal class FwSession(private val transport: FwTransport, private val timing: FwTiming) {
    private val lines = LinkedBlockingQueue<String>()
    private var seq = 0
    var changed = false
        private set

    init {
        thread(isDaemon = true, name = "fw-reader") {
            val buf = ByteArray(4096)
            val cur = ByteArrayOutputStream()
            try {
                while (true) {
                    val n = transport.input.read(buf)
                    if (n < 0) break
                    for (i in 0 until n) {
                        if (buf[i] == '\n'.code.toByte()) {
                            lines.put(cur.toString(Charsets.ISO_8859_1).trimEnd('\r'))
                            cur.reset()
                        } else if (cur.size() < 4096) cur.write(buf[i].toInt())
                    }
                }
            } catch (_: IOException) {
            }
            lines.put(EOF_MARK)
        }
    }

    fun close() {
        try { transport.close() } catch (_: Exception) {}
    }

    /** The next line, null at [deadlineNs] (System.nanoTime); [LinkLost] when the other end closed. */
    private suspend fun line(deadlineNs: Long): String? {
        while (true) {
            currentCoroutineContext().ensureActive()
            val left = deadlineNs - System.nanoTime()
            if (left <= 0) return null
            val l = lines.poll(minOf(left / 1_000_000 + 1, 100L), java.util.concurrent.TimeUnit.MILLISECONDS) ?: continue
            if (l == EOF_MARK) { lines.put(EOF_MARK); throw LinkLost("The link to the device closed.") }
            return l
        }
    }

    private fun drain() {
        while (true) {
            val l = lines.poll() ?: return
            if (l == EOF_MARK) { lines.put(EOF_MARK); return }
        }
    }

    suspend fun readReady(): Map<String, String> {
        val deadline = System.nanoTime() + (timing.readyWaitMs * 1_000_000)
        while (true) {
            val l = line(deadline) ?: throw FwException(
                "The device did not answer on its update link. Is its firmware new enough?", FwFailure.FAILED)
            if (l.startsWith("@@READY")) return parseFwReady(l)
        }
    }

    private fun send(frame: ByteArray) {
        try {
            transport.output.write(frame)
            transport.output.flush()
        } catch (e: IOException) {
            throw LinkLost("The link to the device was lost.")
        }
    }

    /** One frame, stop and wait: same seq on a retry, replies of another seq ignored; the reply words. */
    suspend fun transact(type: Int, off: Int = 0, len: Int = 0, arg: Long = 0, payload: ByteArray = ByteArray(0), timeoutMs: Long): List<String> {
        seq = (seq + 1) and 0xFFFF
        if (seq == 0) seq = 1
        if (type == FwFrame.ERASE || type == FwFrame.WRITE) changed = true
        val frame = FwFrame.encode(type, seq, off, len, arg, payload)
        val want = "%04x".format(seq)
        val timeout = (timeoutMs * timing.scale).toLong().coerceAtLeast(1)
        for (attempt in 1..TRIES) {
            send(frame)
            val deadline = System.nanoTime() + timeout * 1_000_000
            while (true) {
                val l = line(deadline) ?: break // no answer: send the same frame again
                val w = parseFwReply(l) ?: continue
                if (w[1] != want) continue // a late answer to an earlier attempt
                if (w[0] != "@@NAK") return w
                val reason = w.getOrElse(2) { "?" }
                if (reason !in RETRY_REASONS) {
                    throw FwException(refusalText(reason, w.drop(3).joinToString(" ")), FwFailure.REFUSED, reason)
                }
                delay((timing.nakGapMs * timing.scale).toLong())
                drain()
                break
            }
        }
        throw FwException("The device did not answer ($TRIES tries). Nothing is broken: try again.", FwFailure.FAILED)
    }

    suspend fun ping() = transact(FwFrame.PING, timeoutMs = 3_000)

    suspend fun erase(off: Int, len: Int) =
        transact(FwFrame.ERASE, off, len, timeoutMs = 4_000 + 400L * (len / Fw.SECTOR))

    suspend fun write(off: Int, data: ByteArray) =
        transact(FwFrame.WRITE, off, data.size, payload = data, timeoutMs = 6_000)

    suspend fun crc(off: Int, len: Int): Long {
        val w = transact(FwFrame.CRC, off, len, timeoutMs = 4_000 + 100L * (len / Fw.SECTOR))
        return w.getOrNull(2)?.toLongOrNull(16)?.and(0xFFFFFFFFL)
            ?: throw FwException("The device sent an unreadable CRC reply.", FwFailure.FAILED)
    }

    suspend fun abortQuietly() {
        try { if (!changed) transact(FwFrame.ABORT, timeoutMs = 3_000) } catch (_: Exception) {}
    }
}

private class Ready(val slot: Int, val running: Int, val build: String)

/**
 * The install of update.py's normal Bluetooth path: READY checks, PING, compare (whole slot, 64 KiB
 * blocks, 4 KiB sectors), erase runs, writes with the verify retry, whole slot CRC, SWITCH, then the
 * reconnect and the check of the slot and build that runs (no reconnect: [FwInstalled.checked] false, the
 * caller checks over the app link). [onProgress] is called from the worker
 * thread. Cancel the calling coroutine to stop; the caller closes what the connector opened.
 */
class FwUpdater(
    private val connector: FwConnector,
    private val image: FwImage,
    private val timing: FwTiming = FwTiming(),
    private val onProgress: (FwProgress) -> Unit = {},
) {
    /** Dry run: compare only, then ABORT. */
    suspend fun check(): FwCheck = withContext(Dispatchers.IO) {
        val (s, ready) = open(timing.connectWaitMs)
        try {
            val r = checkReady(ready)
            s.ping()
            val diff = differing(s)
            val check = FwCheck(r.build, r.running, r.slot, diff.isEmpty(), diff.size, eraseRuns(diff).size,
                diff.count { it in image.notBlank })
            s.abortQuietly()
            check
        } finally {
            s.close()
        }
    }

    suspend fun install(): FwInstalled = withContext(Dispatchers.IO) {
        onProgress(FwProgress(FwPhase.CONNECTING))
        val (s, ready) = open(timing.connectWaitMs)
        val r = try {
            checkReady(ready)
        } catch (e: FwException) {
            s.close() // a refusal must not leave the device's one update session open
            throw e
        }
        try {
            s.ping()
            val diff = differing(s)
            val runs = eraseRuns(diff)
            val notBlank = image.notBlank.toSet()
            val sectors = diff.filter { it in notBlank }
            runs.forEachIndexed { i, (off, n) ->
                onProgress(FwProgress(FwPhase.ERASING, i, runs.size))
                s.erase(off, n)
            }
            sectors.forEachIndexed { i, off ->
                onProgress(FwProgress(FwPhase.WRITING, i, sectors.size))
                writeSector(s, off)
            }
            onProgress(FwProgress(FwPhase.WRITING, sectors.size, sectors.size))
            if (diff.isNotEmpty()) {
                onProgress(FwProgress(FwPhase.VERIFYING))
                val crc = s.crc(0, Fw.SLOT_SIZE)
                if (crc != image.crc) {
                    throw FwException("The device read back a different image than the one sent. The device keeps " +
                        "running its current build. Try again.", FwFailure.FAILED)
                }
            }
            s.ping()
            onProgress(FwProgress(FwPhase.SWITCHING))
            try {
                s.transact(FwFrame.SWITCH, arg = image.crc, timeoutMs = 10_000)
            } catch (_: LinkLost) {
                // the link closed before the ACK: the device may have switched already; checked after its restart
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: LinkLost) {
            throw FwException("The link to the device was lost. The device keeps running its current build. " +
                "Update again: it carries on where it stopped.", FwFailure.LINK_LOST)
        } catch (e: FwException) {
            s.abortQuietly()
            if (e.kind == FwFailure.REFUSED || !s.changed) throw e
            throw FwException(e.message + " The device keeps running its current build; update again to carry on.",
                e.kind, e.reason)
        } finally {
            s.close()
        }
        afterSwitch(r.slot)
    }

    private suspend fun writeSector(s: FwSession, off: Int) {
        val data = image.padded.copyOfRange(off, off + Fw.SECTOR)
        for (attempt in 0 until 3) {
            try {
                s.write(off, data)
                return
            } catch (e: FwException) {
                // a half written sector reads back wrong: erase it again
                if (e.kind != FwFailure.REFUSED || attempt == 2 || e.reason !in setOf("verify", "notblank")) throw e
                s.erase(off, Fw.SECTOR)
            }
        }
    }

    private suspend fun afterSwitch(written: Int): FwInstalled {
        onProgress(FwProgress(FwPhase.RESTARTING))
        delay(timing.settleMs)
        val (s, ready) = try {
            open(timing.reconnectWaitMs)
        } catch (_: FwException) {
            // Finding 6 (device 2, 2026-11-17): after the restart another phone took the device's one classic link,
            // so the update link stayed shut although the new build ran and confirmed itself. The SWITCH was sent:
            // not a failure; the device checks the new build itself and the caller asks it over the app link.
            return FwInstalled(written, image.buildId, checked = false)
        }
        try {
            onProgress(FwProgress(FwPhase.CHECKING))
            val running = ready["running"]?.toIntOrNull(16) ?: 0
            val build = ready["build"] ?: "?"
            if (running != written) {
                throw FwException("The device went back to its previous build: the new one did not start.", FwFailure.WRONG_BUILD)
            }
            if (build != image.buildId) {
                throw FwException("The device restarted on build $build, not the one that was sent (${image.buildId}).",
                    FwFailure.WRONG_BUILD)
            }
            s.abortQuietly()
            return FwInstalled(running, build)
        } finally {
            s.close()
        }
    }

    /** Whole slot CRC first (equal: nothing differs), else 64 KiB block CRCs, then 4 KiB sectors in the blocks that differ. */
    private suspend fun differing(s: FwSession): List<Int> {
        onProgress(FwProgress(FwPhase.COMPARING))
        if (s.crc(0, Fw.SLOT_SIZE) == image.crc) return emptyList()
        val out = ArrayList<Int>()
        val blocks = (Fw.SLOT_SIZE + Fw.BLOCK - 1) / Fw.BLOCK
        for (b in 0 until Fw.SLOT_SIZE step Fw.BLOCK) {
            onProgress(FwProgress(FwPhase.COMPARING, b / Fw.BLOCK, blocks))
            val n = minOf(Fw.BLOCK, Fw.SLOT_SIZE - b)
            if (s.crc(b, n) == image.crcOf(b, n)) continue
            for (o in b until b + n step Fw.SECTOR) {
                if (s.crc(o, Fw.SECTOR) != image.crcOf(o, Fw.SECTOR)) out.add(o)
            }
        }
        return out
    }

    /** (offset, length) of the ERASE frames: runs of consecutive sectors, a new frame at every 64 KiB boundary. */
    private fun eraseRuns(sectors: List<Int>): List<Pair<Int, Int>> {
        val runs = ArrayList<IntArray>()
        for (o in sectors.sorted()) {
            val last = runs.lastOrNull()
            if (last != null && last[0] + last[1] == o && o % Fw.BLOCK != 0) last[1] += Fw.SECTOR else runs.add(intArrayOf(o, Fw.SECTOR))
        }
        return runs.map { it[0] to it[1] }
    }

    private fun checkReady(ready: Map<String, String>): Ready {
        if (ready["version"] != "v2" || ready["size"] != "%08x".format(Fw.SLOT_SIZE) || ready["page"] != Fw.SECTOR.toString()) {
            throw FwException("The device speaks another update protocol than this app. Update the app.", FwFailure.FAILED)
        }
        val slot = ready["slot"]?.toIntOrNull(16)
        val running = ready["running"]?.toIntOrNull(16)
        if (slot == null || running == null) throw FwException("The device did not say which slot it runs.", FwFailure.FAILED)
        if (slot == 0) {
            throw FwException("The device has no second slot to write to. Restart the device and try again.", FwFailure.REFUSED, "noslot")
        }
        if (slot !in listOf(Fw.SLOT_A, Fw.SLOT_B) || running !in listOf(Fw.SLOT_A, Fw.SLOT_B) || slot == running) {
            throw FwException("The device reports slots this app does not know. Update the app.", FwFailure.FAILED)
        }
        return Ready(slot, running, ready["build"] ?: "?")
    }

    /** Connect and read READY, trying again for up to [waitMs]. */
    private suspend fun open(waitMs: Long): Pair<FwSession, Map<String, String>> {
        val end = System.nanoTime() + waitMs * 1_000_000
        while (true) {
            currentCoroutineContext().ensureActive()
            var s: FwSession? = null
            var problem: String
            try {
                s = FwSession(connector.connectOnce(), timing)
                return s to s.readReady()
            } catch (e: CancellationException) {
                s?.close()
                throw e
            } catch (e: IOException) {
                s?.close()
                problem = e.message ?: e.javaClass.simpleName
            } catch (e: FwException) {
                s?.close()
                if (System.nanoTime() >= end) throw e
                problem = e.message ?: ""
            }
            if (System.nanoTime() >= end) {
                throw FwException("Could not connect to the device's update link ($problem). Check that the device is " +
                    "on and in range, and paired with this phone in Android's Bluetooth settings.", FwFailure.NO_CONNECTION)
            }
            delay(minOf(timing.retryGapMs, (end - System.nanoTime()) / 1_000_000).coerceAtLeast(0))
        }
    }
}
