package local.timebox.app

import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.Channels
import java.nio.channels.Pipe
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

/** A frame as the device receives it. */
class SeenFrame(val type: Int, val seq: Int, val off: Int, val len: Int, val arg: Long, val payload: ByteArray)

private fun InputStream.readFully(n: Int): ByteArray? {
    val b = ByteArray(n)
    var got = 0
    while (got < n) {
        val k = read(b, got, n - got)
        if (k < 0) return null
        got += k
    }
    return b
}

/**
 * A small scripted device for the updater's logic tests: the inactive slot in memory, the frames of the
 * protocol answered by a thread per connection, and hooks for the cases the real simulator cannot make
 * (a verify NAK, stale replies, a lost reply, a reply that never comes).
 */
class FakeDevice(
    private val newBuild: String,
    var inactive: ByteArray = ByteArray(Fw.SLOT_SIZE) { 0xFF.toByte() },
    private val running: Int = Fw.SLOT_A,
    private val oldBuild: String = "old-build",
    var ready: String? = null, // a READY line instead of the right one
) {
    val frames = java.util.Collections.synchronizedList(ArrayList<SeenFrame>())
    val connections = AtomicInteger()
    @Volatile var switched = false
    /** A reply instead of the normal one for a frame; null: normal. Called with the frame and how often this type came before. */
    @Volatile var override: (SeenFrame, Int) -> List<String>? = { _, _ -> null }
    /** Frames of this type are never answered. */
    @Volatile var silentFor: Int? = null
    /** SWITCH is carried out but not acknowledged: the link just closes. */
    @Volatile var silentSwitch = false
    @Volatile var extraLines: List<String> = emptyList()

    private val target get() = if (running == Fw.SLOT_A) Fw.SLOT_B else Fw.SLOT_A

    fun count(type: Int) = frames.count { it.type == type }

    fun connector() = FwConnector { open() }

    private fun open(): FwTransport {
        val toDevice = Pipe.open()
        val fromDevice = Pipe.open()
        val n = connections.incrementAndGet()
        val din = Channels.newInputStream(toDevice.source())
        val dout = Channels.newOutputStream(fromDevice.sink())
        thread(isDaemon = true) { serve(n, din, dout) }
        return object : FwTransport {
            override val input = Channels.newInputStream(fromDevice.source())
            override val output = Channels.newOutputStream(toDevice.sink())
            override fun close() {
                try { toDevice.sink().close() } catch (_: Exception) {}
                try { fromDevice.source().close() } catch (_: Exception) {}
            }
        }
    }

    private fun serve(conn: Int, din: InputStream, dout: java.io.OutputStream) {
        fun say(s: String) { dout.write((s + "\n").toByteArray()); dout.flush() }
        try {
            val after = switched
            val rd = if (after) "slot=%08x running=%08x build=$newBuild".format(running, target)
                else "slot=%08x running=%08x build=$oldBuild".format(target, running)
            say(ready ?: "@@READY v2 $rd size=000df000 page=4096")
            val seenOfType = HashMap<Int, Int>()
            while (true) {
                val h = din.readFully(20) ?: return
                val bb = ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN)
                bb.position(4)
                val type = bb.get().toInt()
                bb.get()
                val seq = bb.short.toInt() and 0xFFFF
                val off = bb.int
                val len = bb.int
                val arg = bb.int.toLong() and 0xFFFFFFFFL
                val payload = if (type == FwFrame.WRITE) din.readFully(len) ?: return else ByteArray(0)
                din.readFully(4) ?: return
                val f = SeenFrame(type, seq, off, len, arg, payload)
                frames.add(f)
                val before = seenOfType.getOrDefault(type, 0)
                seenOfType[type] = before + 1
                if (silentFor == type) continue
                for (l in extraLines) say(l)
                val s = "%04x".format(seq)
                val o = override(f, before)
                if (o != null) { o.forEach { say(it.replace("SEQ", s)) }; continue }
                when (type) {
                    FwFrame.PING -> say("@@ACK $s polls=1")
                    FwFrame.ERASE -> { java.util.Arrays.fill(inactive, off, off + len, 0xFF.toByte()); say("@@ACK $s us=10") }
                    FwFrame.WRITE -> { payload.copyInto(inactive, off); say("@@ACK $s us=10") }
                    FwFrame.CRC -> say("@@CRC $s %08x".format(Fw.crc32(inactive, off, len)))
                    FwFrame.ABORT -> say("@@ACK $s")
                    FwFrame.SWITCH -> {
                        if (arg != Fw.crc32(inactive)) say("@@NAK $s badcrc") else {
                            if (!silentSwitch) say("@@ACK $s")
                            switched = true
                            return
                        }
                    }
                    else -> say("@@NAK $s type")
                }
            }
        } catch (_: java.io.IOException) {
        } finally {
            try { dout.close() } catch (_: Exception) {}
        }
    }
}
