package local.timebox.app

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothSocket
import android.content.Context
import java.io.IOException
import java.util.UUID
import kotlin.concurrent.thread

/** The device's update service for the app (RFCOMM channel 8, plan 25): an SPP record with this UUID. */
val APP_UPDATE_UUID: UUID = UUID.fromString("b3e56df9-61f8-4b34-87b9-88932955813f")

private const val CONNECT_MS = 10_000L // one attempt, as update.py

/**
 * The classic Bluetooth link for firmware updates: an RFCOMM socket to the bonded device. The secure
 * variant is used: the device accepts the link only encrypted, which the bond gives. No bond, no link.
 */
@SuppressLint("MissingPermission")
class ClassicLink(context: Context) {
    private val adapter: BluetoothAdapter? = context.getSystemService(BluetoothManager::class.java).adapter
    @Volatile private var active: BluetoothSocket? = null

    /**
     * The bonded device with the classic address [bd] (INFO `bd=`), or else the bonded device named [name];
     * null when the phone has no such bond.
     */
    fun findBonded(bd: String?, name: String?): BluetoothDevice? {
        val bonded = try { adapter?.bondedDevices } catch (_: SecurityException) { null } ?: return null
        bd?.let { a -> bonded.firstOrNull { it.address.equals(a, ignoreCase = true) }?.let { return it } }
        if (name.isNullOrBlank()) return null
        return bonded.firstOrNull { it.name == name }
    }

    /** One connection attempt of at most 10 s to [device]. */
    fun connector(device: BluetoothDevice) = FwConnector {
        try { adapter?.cancelDiscovery() } catch (_: SecurityException) {}
        val socket = device.createRfcommSocketToServiceRecord(APP_UPDATE_UUID)
        active = socket
        // connect() has no timeout of its own: closing the socket ends a stuck attempt
        val watchdog = thread(isDaemon = true, name = "classic-connect-timeout") {
            try { Thread.sleep(CONNECT_MS); socket.close() } catch (_: InterruptedException) {}
        }
        try {
            socket.connect()
        } catch (e: IOException) {
            try { socket.close() } catch (_: IOException) {}
            throw e
        } finally {
            watchdog.interrupt()
        }
        object : FwTransport {
            override val input = socket.inputStream
            override val output = socket.outputStream
            override fun close() { try { socket.close() } catch (_: IOException) {} }
        }
    }

    /** Closes the socket in use, also one still connecting: ends a blocked read or connect at once. */
    fun closeActive() {
        try { active?.close() } catch (_: IOException) {}
        active = null
    }
}
