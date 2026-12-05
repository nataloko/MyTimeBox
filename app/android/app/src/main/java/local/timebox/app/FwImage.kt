package local.timebox.app

import java.util.zip.CRC32

/** Sizes and addresses of the device's update protocol v2 (plan 25; the same numbers as tools/update.py). */
object Fw {
    const val SLOT_SIZE = 0xDF000
    const val SECTOR = 4096
    const val BLOCK = 65536
    const val SECTORS = SLOT_SIZE / SECTOR // 223
    const val SLOT_A = 0x7A0000
    const val SLOT_B = 0x9E0000
    const val HEADER = "TIMEBOX custom PROG "

    fun crc32(data: ByteArray, off: Int = 0, len: Int = data.size - off): Long =
        CRC32().also { it.update(data, off, len) }.value

    fun slotName(addr: Int): String = when (addr) { SLOT_A -> "A"; SLOT_B -> "B"; else -> "?" }
}

/** An image that cannot be installed; [message] is for the screen. */
class FwImageException(message: String) : Exception(message)

/**
 * A firmware image as the device takes it: at most [Fw.SLOT_SIZE] bytes that start with the
 * `TIMEBOX custom PROG ` header, padded with 0xFF to a whole slot. Pure Kotlin.
 */
class FwImage private constructor(val buildId: String, val padded: ByteArray, val length: Int) {
    /** CRC32 of the padded image: what the whole slot must read as, and what SWITCH carries. */
    val crc: Long by lazy { Fw.crc32(padded) }

    /** The offsets of the sectors that are not all 0xFF (the only ones written). */
    val notBlank: List<Int> by lazy {
        (0 until Fw.SLOT_SIZE step Fw.SECTOR).filter { o -> (o until o + Fw.SECTOR).any { padded[it] != 0xFF.toByte() } }
    }

    fun crcOf(off: Int, len: Int): Long = Fw.crc32(padded, off, len)

    companion object {
        fun parse(bytes: ByteArray): FwImage {
            if (bytes.size > Fw.SLOT_SIZE) {
                throw FwImageException("This file is ${bytes.size} bytes. A device holds at most ${Fw.SLOT_SIZE}.")
            }
            val header = Fw.HEADER.toByteArray(Charsets.US_ASCII)
            if (bytes.size < header.size || !header.indices.all { bytes[it] == header[it] }) {
                throw FwImageException("This file is not a TimeBox firmware image.")
            }
            val end = (header.size until bytes.size).firstOrNull { bytes[it] == 0.toByte() }
                ?: throw FwImageException("This file is not a TimeBox firmware image (no build name).")
            val id = String(bytes, header.size, end - header.size, Charsets.US_ASCII)
            val padded = ByteArray(Fw.SLOT_SIZE) { 0xFF.toByte() }
            bytes.copyInto(padded)
            return FwImage(id, padded, bytes.size)
        }
    }
}
