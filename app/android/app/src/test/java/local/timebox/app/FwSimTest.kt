package local.timebox.app

import java.io.File
import java.net.UnixDomainSocketAddress
import java.nio.channels.Channels
import java.nio.channels.SocketChannel
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test

/**
 * End to end installs against firmware/build/host_updbt (the firmware's own step engine over a unix socket,
 * started as firmware/test/check_updbt.py does). Skipped when the simulator or firmware/build/timebox-ownhost.bin
 * is not built (firmware/check.sh builds both).
 */
class FwSimTest {
    private val flashSize = 16 shl 20
    private val slotA = Fw.SLOT_A
    private val slotB = Fw.SLOT_B
    private val fast = FwTiming(settleMs = 300, connectWaitMs = 2_000, reconnectWaitMs = 10_000, retryGapMs = 200)
    private lateinit var sim: File
    private lateinit var imageFile: File
    private lateinit var work: File
    private val running = ArrayList<Sim>()

    private fun repoFile(rel: String): File? {
        var d: File? = File(System.getProperty("user.dir")).absoluteFile
        repeat(8) {
            val f = File(d, rel)
            if (f.isFile) return f
            d = d?.parentFile ?: return null
        }
        return null
    }

    @Before fun setUp() {
        val s = repoFile("firmware/build/host_updbt")
        val i = repoFile("firmware/build/timebox-ownhost.bin")
        assumeTrue("firmware/build/host_updbt is not built", s != null)
        assumeTrue("firmware/build/timebox-ownhost.bin is not built", i != null)
        sim = s!!
        imageFile = i!!
        work = Files.createTempDirectory("fwsim").toFile()
    }

    @After fun tearDown() {
        running.forEach { it.kill() }
        if (this::work.isInitialized) work.deleteRecursively()
    }

    private val image: ByteArray by lazy { imageFile.readBytes() }
    private val img: FwImage by lazy { FwImage.parse(image) }

    /** An older image: another build id of the same length, bytes flipped at [flips]. */
    private fun variant(tag: String, vararg flips: Int): ByteArray {
        val b = image.copyOf()
        val id = img.buildId
        val nid = tag + id.substring(tag.length)
        nid.toByteArray().copyInto(b, Fw.HEADER.length)
        for (o in flips) b[o] = (b[o].toInt() xor 0xFF).toByte()
        return b
    }

    private fun flashWith(slots: Map<Int, ByteArray>): ByteArray {
        val f = ByteArray(flashSize) { 0xFF.toByte() }
        "filetable stand-in".toByteArray().copyOf(16).copyInto(f, 0x6000)
        "trial record....".toByteArray().copyInto(f, 0xC17000)
        for ((base, data) in slots) data.copyInto(f, base)
        return f
    }

    inner class Sim(name: String, private val flash: ByteArray, vararg args: String) {
        private val sock = File(work, "$name.sock").path
        private val fin = File(work, "$name.in")
        private val fout = File(work, "$name.out")
        private val err = File(work, "$name.err")
        private val proc: Process
        val initial = flash
        var out: ByteArray? = null
        var endLine = ""

        init {
            fin.writeBytes(flash)
            proc = ProcessBuilder(sim.path, fin.path, fout.path, sock, *args)
                .redirectError(err).start()
            val first = proc.inputStream.bufferedReader().readLine() ?: ""
            if (!first.startsWith("SOCK")) { proc.destroyForcibly(); fail("host_updbt did not start: '$first' ${err.readText()}") }
            thread(isDaemon = true) { try { proc.inputStream.copyTo(java.io.OutputStream.nullOutputStream()) } catch (_: Exception) {} }
            running.add(this)
        }

        fun connector() = FwConnector {
            val ch = SocketChannel.open(UnixDomainSocketAddress.of(sock))
            object : FwTransport {
                override val input = Channels.newInputStream(ch)
                override val output = Channels.newOutputStream(ch)
                override fun close() { try { ch.close() } catch (_: Exception) {} }
            }
        }

        fun updater(image: FwImage = img, timing: FwTiming = fast, progress: (FwProgress) -> Unit = {}) =
            FwUpdater(connector(), image, timing, progress)

        fun kill() { if (proc.isAlive) proc.destroy() }

        /** SIGTERM, then the flash the simulator wrote and its counters. */
        fun stop(): ByteArray {
            proc.destroy()
            assertTrue("host_updbt did not end", proc.waitFor(30, TimeUnit.SECONDS))
            out = fout.readBytes()
            endLine = err.readLines().last { it.startsWith("sim: end;") }
            return out!!
        }

        fun num(key: String): Int {
            val m = Regex("""(?:^|[,;] ?)$key (\d+)""").find(endLine.removePrefix("sim: end;").let { "; $it" })
            return m?.groupValues?.get(1)?.toInt() ?: error("no '$key' in: $endLine")
        }

        fun runningSlot(): Int = endLine.substringAfter("running ").trim().toInt(16)
    }

    private fun <T> blocking(block: suspend () -> T): T = runBlocking { withTimeout(120_000) { block() } }

    private fun failure(f: suspend () -> Unit): FwException {
        try { blocking { f() } } catch (e: FwException) { return e }
        fail("expected a FwException")
        throw IllegalStateException()
    }

    private fun slotOf(f: ByteArray, base: Int) = f.copyOfRange(base, base + Fw.SLOT_SIZE)

    @Test fun freshInstallSlotARunning() {
        val old = variant("o")
        val s = Sim("fullA", flashWith(mapOf(slotA to old)), "--running", "A", "--refuse", "0")
        val progress = ArrayList<FwProgress>()
        val r = blocking { s.updater(progress = { progress.add(it) }).install() }
        val flash = s.stop()
        assertEquals(FwInstalled(slotB, img.buildId), r)
        assertArrayEquals(img.padded, slotOf(flash, slotB))
        assertArrayEquals(slotOf(s.initial, slotA), slotOf(flash, slotA))
        assertEquals(1, s.num("switches"))
        assertEquals(slotB, s.runningSlot())
        assertEquals(0, s.num("refused flash calls"))
        assertTrue(progress.any { it.phase == FwPhase.WRITING && it.total == img.notBlank.size })
    }

    @Test fun freshInstallSlotBRunning() {
        val s = Sim("fullB", flashWith(mapOf(slotB to variant("o"))), "--running", "B")
        val r = blocking { s.updater().install() }
        val flash = s.stop()
        assertEquals(slotA, r.slot)
        assertArrayEquals(img.padded, slotOf(flash, slotA))
        assertEquals(slotA, s.runningSlot())
    }

    @Test fun differentialOnlyTheChangedSectors() {
        val s = Sim("diff", flashWith(mapOf(slotA to variant("r"), slotB to variant("i", 0x15000))), "--running", "A")
        val check = blocking { s.updater().check() }
        blocking { s.updater().install() }
        val flash = s.stop()
        // the older image differs from the new one in sector 0 (the build id) and the flipped sector 0x15
        assertEquals(2, check.differing)
        assertEquals(2, s.num("erase 4 KiB"))
        assertArrayEquals(img.padded, slotOf(flash, slotB))
    }

    @Test fun nothingToWrite() {
        val s = Sim("same", flashWith(mapOf(slotA to variant("r"), slotB to image)), "--running", "A")
        val check = blocking { s.updater().check() }
        assertTrue(check.identical)
        assertEquals(0, check.differing)
        blocking { s.updater().install() }
        s.stop()
        assertEquals(0, s.num("erase 4 KiB"))
        assertEquals(0, s.num("page writes"))
        assertEquals(1, s.num("switches"))
    }

    @Test fun dryRunChangesNothing() {
        val s = Sim("dry", flashWith(mapOf(slotA to variant("d"))), "--running", "A")
        val c = blocking { s.updater().check() }
        val flash = s.stop()
        assertFalse(c.identical)
        assertEquals(img.notBlank.size, c.toWrite)
        assertEquals("a dry run found the sectors the image fills", true, c.differing >= c.toWrite)
        assertEquals(slotA, c.running)
        assertEquals(slotB, c.target)
        assertArrayEquals(s.initial, flash)
        assertEquals(0, s.num("switches"))
        assertEquals(0, s.num("erase 4 KiB"))
    }

    @Test fun theUnitPagesThePhoneAfterTheRestart() {
        val s = Sim("page", flashWith(mapOf(slotA to variant("o"))), "--running", "A", "--refuse", "2")
        blocking { s.updater().install() }
        s.stop()
        assertEquals(2, s.num("refused"))
    }

    @Test fun aLostLinkMidTransferThenTheRestOfIt() {
        val s = Sim("lost", flashWith(mapOf(slotA to variant("o"))), "--running", "A", "--drop-after-pages", "1000")
        val e = failure { s.updater().install() }
        assertEquals(FwFailure.LINK_LOST, e.kind)
        // the same install again finds what is left and finishes
        val r = blocking { s.updater().install() }
        val flash = s.stop()
        assertEquals(img.buildId, r.build)
        assertArrayEquals(img.padded, slotOf(flash, slotB))
        assertEquals(1, s.num("drops"))
        assertEquals(1, s.num("switches"))
    }

    @Test fun refusalsInPlainWords() {
        val old = flashWith(mapOf(slotA to variant("o")))
        val trial = Sim("trial", old, "--running", "A", "--note-nak", "trial")
        val e = failure { trial.updater().install() }
        assertEquals("trial", e.reason)
        assertEquals("The device is still checking its last update. Try again in a minute.", e.message)
        trial.stop()
        assertArrayEquals(trial.initial.copyOfRange(slotB, slotB + 0x1000), trial.out!!.copyOfRange(slotB, slotB + 0x1000))
        assertEquals(0, trial.num("switches"))

        val noslot = Sim("noslot", old, "--running", "A", "--noslot")
        val e2 = failure { noslot.updater().install() }
        assertEquals(FwFailure.REFUSED, e2.kind)
        assertArrayEquals(noslot.initial, noslot.stop())
    }

    @Test fun theDryRunWorksWhileTheRunningBuildIsOnTrial() {
        val s = Sim("trialdry", flashWith(mapOf(slotA to variant("o"))), "--running", "A", "--note-nak", "trial")
        val c = blocking { s.updater().check() }
        s.stop()
        assertTrue(c.differing > 0)
    }

    @Test fun anotherBuildAfterTheRestart() {
        val s = Sim("wrong", flashWith(mapOf(slotA to variant("o"))), "--running", "A", "--run-build", "wrong-1")
        val e = failure { s.updater().install() }
        s.stop()
        assertEquals(FwFailure.WRONG_BUILD, e.kind)
        assertTrue(e.message!!.contains("wrong-1"))
    }

    @Test fun theOldSlotAgainAfterTheRestart() {
        val s = Sim("revert", flashWith(mapOf(slotA to variant("o"))), "--running", "A", "--revert")
        val e = failure { s.updater().install() }
        s.stop()
        assertEquals(FwFailure.WRONG_BUILD, e.kind)
        assertEquals("The device went back to its previous build: the new one did not start.", e.message)
    }
}
