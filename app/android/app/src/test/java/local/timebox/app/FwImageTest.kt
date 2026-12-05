package local.timebox.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class FwImageTest {
    private fun image(id: String, size: Int = 0x5000, fill: (Int) -> Int = { 0xFF }): ByteArray {
        val b = ByteArray(size) { fill(it).toByte() }
        val head = (Fw.HEADER + id).toByteArray(Charsets.US_ASCII)
        head.copyInto(b)
        b[head.size] = 0
        return b
    }

    @Test fun sizes() {
        assertEquals(0xDF000, Fw.SLOT_SIZE)
        assertEquals(223, Fw.SECTORS)
    }

    @Test fun parsesIdPadsAndFindsBlankSectors() {
        val raw = image("platform-v1-273-g37815cc", 0x2800) { if (it >= 0x1000) 0x5A else 0xFF }
        val img = FwImage.parse(raw)
        assertEquals("platform-v1-273-g37815cc", img.buildId)
        assertEquals(Fw.SLOT_SIZE, img.padded.size)
        assertTrue(img.padded.drop(0x2800).all { it == 0xFF.toByte() })
        // sector 0 holds the header, sectors 1 and 2 the pattern; the tail is blank
        assertEquals(listOf(0, 0x1000, 0x2000), img.notBlank)
    }

    @Test fun crcIsOfThePaddedImage() {
        val raw = image("x")
        val img = FwImage.parse(raw)
        val padded = raw + ByteArray(Fw.SLOT_SIZE - raw.size) { 0xFF.toByte() }
        assertEquals(Fw.crc32(padded), img.crc)
        assertEquals(0xCBF43926L, Fw.crc32("123456789".toByteArray()))
        assertEquals(Fw.crc32(padded, 0x1000, 0x1000), img.crcOf(0x1000, 0x1000))
    }

    @Test fun refusesTooBig() {
        val e = assertThrows(FwImageException::class.java) { FwImage.parse(image("x", Fw.SLOT_SIZE + 1)) }
        assertTrue(e.message!!.contains("at most"))
        FwImage.parse(image("x", Fw.SLOT_SIZE)) // exactly a slot is fine
    }

    @Test fun refusesAWrongHeader() {
        assertThrows(FwImageException::class.java) { FwImage.parse(ByteArray(100)) }
        assertThrows(FwImageException::class.java) { FwImage.parse(ByteArray(0)) }
        val shifted = ByteArray(0x100) + image("x")
        assertThrows(FwImageException::class.java) { FwImage.parse(shifted) }
    }

    @Test fun refusesAHeaderWithoutBuildEnd() {
        val raw = (Fw.HEADER + "abc").toByteArray()
        assertThrows(FwImageException::class.java) { FwImage.parse(raw) }
    }

    @Test fun anImageOfOnlyTheHeaderHasOneSectorToWrite() {
        val img = FwImage.parse(image("a", 0x40))
        assertEquals(listOf(0), img.notBlank)
        assertFalse(img.notBlank.isEmpty())
    }
}
