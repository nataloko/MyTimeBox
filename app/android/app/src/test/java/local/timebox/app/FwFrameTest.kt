package local.timebox.app

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** The expected bytes come from tools/update.py's encode_frame (run with python3 on the frame function). */
class FwFrameTest {
    private fun hex(s: String) = ByteArray(s.length / 2) { s.substring(it * 2, it * 2 + 2).toInt(16).toByte() }

    @Test fun framesMatchUpdatePy() {
        assertArrayEquals(hex("544258460100010000000000000000000000000051b1d0e7"), FwFrame.encode(FwFrame.PING, 1))
        assertArrayEquals(hex("5442584602000200000001000000010000000000e398e796"),
            FwFrame.encode(FwFrame.ERASE, 2, 0x10000, 0x10000))
        assertArrayEquals(hex("54425846040034120000000000f00d0000000000087c47be"),
            FwFrame.encode(FwFrame.CRC, 0x1234, 0, 0xDF000))
        assertArrayEquals(hex("544258460600ffff000000000000000000000000a5cc4085"), FwFrame.encode(FwFrame.ABORT, 0xFFFF))
        assertArrayEquals(hex("54425846070005000000000000000000efbeaddeade8f396"),
            FwFrame.encode(FwFrame.SWITCH, 5, arg = 0xDEADBEEFL))
        assertArrayEquals(
            hex("54425846030007000020000008000000000000000102030405060708bd47d356"),
            FwFrame.encode(FwFrame.WRITE, 7, 0x2000, 8, payload = ByteArray(8) { (it + 1).toByte() }))
    }

    @Test fun replyLines() {
        assertEquals(listOf("@@ACK", "0007", "us=1200"), parseFwReply("@@ACK 0007 us=1200"))
        assertEquals(listOf("@@CRC", "0007", "cbf43926"), parseFwReply("@@CRC 0007 cbf43926\r"))
        assertEquals(listOf("@@NAK", "0007", "verify", "off=1000"), parseFwReply("@@NAK 0007 verify off=1000"))
        assertNull(parseFwReply("@@READY v2 slot=1"))
        assertNull(parseFwReply("@@ACK"))
        assertNull(parseFwReply("some log line"))
    }

    @Test fun readyLine() {
        val r = parseFwReady("@@READY v2 slot=009e0000 running=007a0000 size=000df000 page=4096 build=platform-v1-273-g37815cc-dirty")
        assertEquals("v2", r["version"])
        assertEquals("009e0000", r["slot"])
        assertEquals("007a0000", r["running"])
        assertEquals("000df000", r["size"])
        assertEquals("4096", r["page"])
        assertEquals("platform-v1-273-g37815cc-dirty", r["build"])
    }

    @Test fun refusalTexts() {
        assertEquals("The device is still checking its last update. Try again in a minute.", refusalText("trial", ""))
        assertTrue(refusalText("weird", "x=1").contains("weird x=1"))
        for (r in listOf("trial", "noslot", "table", "maint", "image", "nocrc", "badcrc", "weird")) {
            val t = refusalText(r, "")
            assertTrue(t, !t.contains(" - ") && !t.contains("unit"))
        }
    }
}
