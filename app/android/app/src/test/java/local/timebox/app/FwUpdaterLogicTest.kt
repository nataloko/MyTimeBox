package local.timebox.app

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

/** The updater's logic against [FakeDevice], with short waits. */
class FwUpdaterLogicTest {
    private val fast = FwTiming(settleMs = 50, retryGapMs = 50, nakGapMs = 300, scale = 0.02, readyWaitMs = 1_000,
        connectWaitMs = 2_000, reconnectWaitMs = 3_000)

    /** Header, then data in sectors 1 and 3 (sectors 2 and 4.. blank). */
    private fun image(id: String = "new-build"): FwImage {
        val b = ByteArray(0x5000) { 0xFF.toByte() }
        (Fw.HEADER + id).toByteArray().copyInto(b)
        b[(Fw.HEADER + id).length] = 0
        for (i in 0x1000 until 0x2000) b[i] = (i * 7).toByte()
        for (i in 0x3000 until 0x4000) b[i] = (i * 13).toByte()
        return FwImage.parse(b)
    }

    private fun <T> blocking(block: suspend () -> T): T = runBlocking { withTimeout(60_000) { block() } }

    private fun failure(f: suspend () -> Unit): FwException {
        try {
            blocking { f() }
        } catch (e: FwException) {
            return e
        }
        fail("expected a FwException")
        throw IllegalStateException()
    }

    @Test fun freshInstall() {
        val img = image()
        val dev = FakeDevice("new-build")
        val progress = ArrayList<FwProgress>()
        val out = blocking { FwUpdater(dev.connector(), img, fast) { progress.add(it) }.install() }
        assertEquals(FwInstalled(Fw.SLOT_B, "new-build"), out)
        assertArrayEquals(img.padded, dev.inactive)
        assertTrue(dev.switched)
        assertEquals(2, dev.connections.get())
        // the differing sectors are 0, 1 and 3 (2 and 4 are blank on both sides): two erase runs, three writes
        assertEquals(2, dev.count(FwFrame.ERASE))
        assertEquals(3, dev.count(FwFrame.WRITE))
        assertEquals(1, dev.count(FwFrame.SWITCH))
        assertEquals(img.crc, dev.frames.first { it.type == FwFrame.SWITCH }.arg)
        // the frames use increasing seq from 1, never 0
        assertEquals(1, dev.frames.first().seq)
        assertTrue(dev.frames.none { it.seq == 0 })
        assertTrue(progress.any { it.phase == FwPhase.WRITING && it.done == 3 && it.total == 3 })
        assertTrue(progress.any { it.phase == FwPhase.RESTARTING })
        // the second link only reads READY and says ABORT
        assertEquals(1, dev.count(FwFrame.ABORT))
    }

    @Test fun nothingToWrite() {
        val img = image()
        val dev = FakeDevice("new-build", inactive = img.padded.copyOf())
        blocking { FwUpdater(dev.connector(), img, fast).install() }
        assertEquals(0, dev.count(FwFrame.WRITE))
        assertEquals(0, dev.count(FwFrame.ERASE))
        assertEquals(1, dev.count(FwFrame.SWITCH))
    }

    @Test fun differentialInstall() {
        val img = image()
        val old = img.padded.copyOf()
        old[0x3010] = 0 // one byte wrong in sector 3
        val dev = FakeDevice("new-build", inactive = old)
        blocking { FwUpdater(dev.connector(), img, fast).install() }
        assertEquals(1, dev.count(FwFrame.WRITE))
        assertEquals(1, dev.count(FwFrame.ERASE))
        assertEquals(0x3000, dev.frames.first { it.type == FwFrame.ERASE }.off)
        assertArrayEquals(img.padded, dev.inactive)
    }

    @Test fun dryRunChangesNothing() {
        val img = image()
        val old = img.padded.copyOf()
        old[0x3010] = 0
        old[0x4000] = 1 // a differing sector the image has blank
        val dev = FakeDevice("new-build", inactive = old)
        val c = blocking { FwUpdater(dev.connector(), img, fast).check() }
        assertEquals(2, c.differing)
        assertEquals(1, c.toWrite)
        assertFalse(c.identical)
        assertEquals("old-build", c.deviceBuild)
        assertEquals(0, dev.count(FwFrame.ERASE) + dev.count(FwFrame.WRITE) + dev.count(FwFrame.SWITCH))
        assertEquals(1, dev.count(FwFrame.ABORT))
        assertFalse(dev.switched)
    }

    @Test fun verifyNakErasesTheSectorAndWritesAgain() {
        val img = image()
        val dev = FakeDevice("new-build")
        var once = true
        dev.override = { f, _ -> if (f.type == FwFrame.WRITE && f.off == 0x1000 && once) { once = false; listOf("@@NAK SEQ verify off=1000") } else null }
        blocking { FwUpdater(dev.connector(), img, fast).install() }
        assertArrayEquals(img.padded, dev.inactive)
        val w = dev.frames.filter { it.type == FwFrame.WRITE && it.off == 0x1000 }
        assertEquals(2, w.size)
        assertTrue("a new seq for the new frame", w[0].seq != w[1].seq)
        // the extra erase of just that sector
        assertTrue(dev.frames.any { it.type == FwFrame.ERASE && it.off == 0x1000 && it.len == Fw.SECTOR && it.seq > w[0].seq })
    }

    @Test fun threeVerifyFailuresGiveUp() {
        val dev = FakeDevice("new-build")
        dev.override = { f, _ -> if (f.type == FwFrame.WRITE && f.off == 0x1000) listOf("@@NAK SEQ notblank") else null }
        val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
        assertEquals("notblank", e.reason)
        assertEquals(3, dev.frames.count { it.type == FwFrame.WRITE && it.off == 0x1000 })
        assertFalse(dev.switched)
    }

    @Test fun crcNakIsRetriedWithTheSameSeq() {
        val dev = FakeDevice("new-build")
        var once = true
        dev.override = { f, _ -> if (f.type == FwFrame.WRITE && f.off == 0x3000 && once) { once = false; listOf("@@NAK SEQ crc") } else null }
        blocking { FwUpdater(dev.connector(), image(), fast).install() }
        val w = dev.frames.filter { it.type == FwFrame.WRITE && it.off == 0x3000 }
        assertEquals(2, w.size)
        assertEquals(w[0].seq, w[1].seq)
    }

    @Test fun repliesOfAnotherSeqAndLogLinesAreIgnored() {
        val dev = FakeDevice("new-build")
        dev.extraLines = listOf("log: something", "@@ACK 0fff", "@@NAK 0fff trial", "@@CRC 0fff 00000000")
        blocking { FwUpdater(dev.connector(), image(), fast).install() }
        assertArrayEquals(image().padded, dev.inactive)
    }

    @Test fun aLostReplyIsAskedAgainWithTheSameSeq() {
        val dev = FakeDevice("new-build")
        dev.override = { f, before -> if (f.type == FwFrame.PING && before == 0) emptyList() else null }
        blocking { FwUpdater(dev.connector(), image(), fast).install() }
        val p = dev.frames.filter { it.type == FwFrame.PING }
        assertTrue(p.size >= 3 && p[0].seq == p[1].seq)
    }

    @Test fun noAnswerAtAllFailsAfterFiveTries() {
        val dev = FakeDevice("new-build")
        dev.silentFor = FwFrame.PING
        val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
        assertEquals(FwFailure.FAILED, e.kind)
        assertEquals(5, dev.count(FwFrame.PING))
        assertEquals(1, dev.frames.filter { it.type == FwFrame.PING }.map { it.seq }.distinct().size)
    }

    @Test fun trialIsARefusalInPlainWords() {
        val dev = FakeDevice("new-build")
        dev.override = { f, _ -> if (f.type == FwFrame.ERASE) listOf("@@NAK SEQ trial") else null }
        val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
        assertEquals(FwFailure.REFUSED, e.kind)
        assertEquals("trial", e.reason)
        assertEquals("The device is still checking its last update. Try again in a minute.", e.message)
        assertEquals(1, dev.count(FwFrame.ERASE)) // not retried
    }

    @Test fun readyChecks() {
        for (bad in listOf(
            "@@READY v1 slot=009e0000 running=007a0000 size=000df000 page=4096 build=x",
            "@@READY v2 slot=009e0000 running=007a0000 size=000de000 page=4096 build=x",
            "@@READY v2 slot=009e0000 running=007a0000 size=000df000 page=512 build=x",
            "@@READY v2 slot=007a0000 running=007a0000 size=000df000 page=4096 build=x",
            "@@READY v2 slot=00123000 running=007a0000 size=000df000 page=4096 build=x",
            "@@READY v2 slot=00000000 running=007a0000 size=000df000 page=4096 build=x",
            "@@READY v2 size=000df000 page=4096 build=x",
        )) {
            val dev = FakeDevice("new-build", ready = bad)
            val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
            assertEquals(bad, 0L, (dev.count(FwFrame.ERASE) + dev.count(FwFrame.WRITE)).toLong())
            assertTrue(bad + ": " + e.message, e.message!!.isNotEmpty())
        }
    }

    @Test fun wrongBuildAfterTheRestart() {
        val dev = FakeDevice("another-build")
        val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
        assertEquals(FwFailure.WRONG_BUILD, e.kind)
        assertTrue(e.message!!.contains("another-build"))
    }

    @Test fun noUpdateLinkAfterTheRestartLeavesTheCheckToTheAppLink() {
        // finding 6 (device 2, 2026-11-17): after the restart another phone held the device's one classic link
        val dev = FakeDevice("new-build")
        val inner = dev.connector()
        val conn = FwConnector { if (dev.switched) throw java.io.IOException("read failed, socket might closed or timeout") else inner.connectOnce() }
        val progress = ArrayList<FwProgress>()
        val out = blocking { FwUpdater(conn, image(), fast.copy(reconnectWaitMs = 300, retryGapMs = 100)) { progress.add(it) }.install() }
        assertEquals(FwInstalled(Fw.SLOT_B, "new-build", checked = false), out)
        assertEquals(1, dev.count(FwFrame.SWITCH))
        assertTrue(progress.any { it.phase == FwPhase.RESTARTING })
        assertTrue(progress.none { it.phase == FwPhase.CHECKING })
    }

    @Test fun noReadyAfterTheRestartLeavesTheCheckToTheAppLink() {
        // the update link opens after the restart but READY never comes
        val dev = FakeDevice("new-build")
        val inner = dev.connector()
        val conn = FwConnector {
            val t = inner.connectOnce()
            if (!dev.switched) t else object : FwTransport {
                override val input = java.io.InputStream.nullInputStream()
                override val output = java.io.OutputStream.nullOutputStream()
                override fun close() = t.close()
            }
        }
        val out = blocking { FwUpdater(conn, image(), fast.copy(reconnectWaitMs = 1_500, readyWaitMs = 300)).install() }
        assertFalse(out.checked)
    }

    @Test fun linkClosedBeforeTheSwitchAckIsAccepted() {
        val dev = FakeDevice("new-build")
        dev.silentSwitch = true // the device switches and restarts without the ACK getting out
        val img = image()
        val out = blocking { FwUpdater(dev.connector(), img, fast).install() }
        assertEquals("new-build", out.build)
        assertEquals(1, dev.count(FwFrame.SWITCH))
    }

    @Test fun aClosedLinkMidTransferIsLinkLost() {
        val dev = FakeDevice("new-build")
        dev.override = { f, _ -> if (f.type == FwFrame.WRITE && f.off == 0x3000) throw java.io.IOException("drop") else null }
        val e = failure { FwUpdater(dev.connector(), image(), fast).install() }
        assertEquals(FwFailure.LINK_LOST, e.kind)
    }

    @Test fun cancelStopsAndTheCallerCanCloseTheSocket() {
        val dev = FakeDevice("new-build")
        dev.silentFor = FwFrame.ERASE // the device stops answering
        val slow = fast.copy(scale = 1.0)
        runBlocking {
            val job = launch(Dispatchers.Default) { FwUpdater(dev.connector(), image(), slow).install() }
            delay(500)
            assertTrue(job.isActive)
            withTimeout(5_000) { job.cancel(CancellationException("test")); job.join() }
            assertTrue(job.isCancelled)
        }
        assertEquals(1, dev.count(FwFrame.ERASE)) // no retry after the cancel
        assertFalse(dev.switched)
    }

    @Test fun noConnectionAtAll() {
        val e = failure {
            FwUpdater({ throw java.io.IOException("refused") }, image(), fast.copy(connectWaitMs = 300, retryGapMs = 100)).install()
        }
        assertEquals(FwFailure.NO_CONNECTION, e.kind)
        assertTrue(e.message!!.contains("paired"))
    }
}
