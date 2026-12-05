package local.timebox.app

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build
import android.os.Handler
import android.os.Looper
import java.util.UUID

val TIMEBOX_SERVICE_UUID: UUID = UUID.fromString("9464d100-3fef-428c-ba6d-bc2a21fc4aeb")
private val COMMAND_UUID: UUID = UUID.fromString("9464d101-3fef-428c-ba6d-bc2a21fc4aeb")
private val REPLY_UUID: UUID = UUID.fromString("9464d102-3fef-428c-ba6d-bc2a21fc4aeb")
private val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

private const val BOND_TIMEOUT_MS = 40_000L
private const val STEP_TIMEOUT_MS = 15_000L

enum class LinkState { IDLE, BONDING, CONNECTING, READY, DISCONNECTED }

interface LinkListener {
    fun onState(state: LinkState, message: String)
    fun onReply(reply: Reply)
}

/**
 * The BLE link to the speaker. Everything is reported on the main thread.
 * Flow: bond (if needed, with the activity in front), connect GATT, request MTU 517,
 * discover services, enable reply notifications, then commands (one GATT operation at a time).
 */
@SuppressLint("MissingPermission")
class BleLink(private val context: Context, private val listener: LinkListener) {
    private val main = Handler(Looper.getMainLooper())
    private val adapter: BluetoothAdapter? = context.getSystemService(BluetoothManager::class.java).adapter
    private val lines = LineBuffer()
    private val queue = ArrayDeque<String>()
    private var writing = false
    private var gatt: BluetoothGatt? = null
    private var command: BluetoothGattCharacteristic? = null
    private var device: BluetoothDevice? = null
    private var receiverOn = false
    private var generation = 0
    var state = LinkState.IDLE
        private set
    var mtu = 23
        private set

    private val bondReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java) ?: return
            if (d.address != device?.address) return
            val now = i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR)
            when {
                now == BluetoothDevice.BOND_BONDED && state == LinkState.BONDING -> {
                    main.removeCallbacks(bondTimeout)
                    connectGatt()
                }
                now == BluetoothDevice.BOND_NONE && state == LinkState.BONDING -> {
                    main.removeCallbacks(bondTimeout)
                    fail(
                        "Pairing was refused or did not finish. Android removes the speaker's pairing from " +
                            "the phone when a request goes unanswered, so music pairing may be gone too. " +
                            "Put the speaker in pairing mode (hold the clock key 6 s) and try again.",
                    )
                }
                now == BluetoothDevice.BOND_NONE && state == LinkState.READY -> {
                    teardown()
                    set(LinkState.DISCONNECTED, "The pairing with the speaker was removed on the phone.")
                }
            }
        }
    }

    private val bondTimeout = Runnable {
        if (state == LinkState.BONDING) {
            fail(
                "No answer to the pairing request within 40 s. An unanswered request removes the speaker's " +
                    "pairing on the phone. Put the speaker in pairing mode (hold the clock key 6 s) and try again.",
            )
        }
    }

    private val stepTimeout = Runnable {
        if (state == LinkState.CONNECTING) fail("The speaker did not answer while setting up the link.")
    }

    fun isBonded(address: String): Boolean =
        adapter?.getRemoteDevice(address)?.bondState == BluetoothDevice.BOND_BONDED

    /** Call with the activity in front: a missing bond starts the system pairing dialog. */
    fun connect(address: String) {
        teardown()
        val a = adapter
        if (a == null || !a.isEnabled) {
            set(LinkState.DISCONNECTED, "Bluetooth is off.")
            return
        }
        val d = try {
            a.getRemoteDevice(address)
        } catch (e: IllegalArgumentException) {
            set(LinkState.DISCONNECTED, "Bad device address.")
            return
        }
        device = d
        generation++
        if (!receiverOn) {
            context.registerReceiver(bondReceiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED))
            receiverOn = true
        }
        if (d.bondState == BluetoothDevice.BOND_BONDED) {
            connectGatt()
        } else {
            set(
                LinkState.BONDING,
                "Accept the pairing request; keep 'contacts access' off; the speaker must be in pairing " +
                    "mode (hold the clock key 6 s).",
            )
            main.postDelayed(bondTimeout, BOND_TIMEOUT_MS)
            if (d.bondState != BluetoothDevice.BOND_BONDING && !d.createBond()) {
                main.removeCallbacks(bondTimeout)
                fail("Android did not start pairing.")
            }
        }
    }

    fun disconnect(message: String = "Disconnected.") {
        teardown()
        set(LinkState.DISCONNECTED, message)
    }

    fun release() {
        teardown()
        if (receiverOn) {
            try { context.unregisterReceiver(bondReceiver) } catch (_: IllegalArgumentException) {}
            receiverOn = false
        }
    }

    /** Nothing being written or waiting: a line sent now leaves at once. */
    fun isIdle(): Boolean = state == LinkState.READY && !writing && queue.isEmpty()

    /** Queue one command line (no newline). */
    fun send(line: String) {
        if (state != LinkState.READY) return
        queue.addLast(line)
        pump()
    }

    private fun connectGatt() {
        val d = device ?: return
        set(LinkState.CONNECTING, "Connecting...")
        main.removeCallbacks(stepTimeout)
        main.postDelayed(stepTimeout, STEP_TIMEOUT_MS)
        gatt = d.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
    }

    private fun set(s: LinkState, message: String) {
        state = s
        listener.onState(s, message)
    }

    private fun fail(message: String) {
        teardown()
        set(LinkState.DISCONNECTED, message)
    }

    private fun teardown() {
        main.removeCallbacks(bondTimeout)
        main.removeCallbacks(stepTimeout)
        generation++
        gatt?.let {
            try { it.disconnect() } catch (_: Exception) {}
            it.close()
        }
        gatt = null
        command = null
        queue.clear()
        writing = false
        lines.clear()
        mtu = 23
    }

    private fun pump() {
        if (writing || state != LinkState.READY) return
        val line = queue.removeFirstOrNull() ?: return
        val g = gatt ?: return
        val c = command ?: return
        val bytes = (line + "\n").toByteArray(Charsets.UTF_8)
        writing = true
        val ok = if (Build.VERSION.SDK_INT >= 33) {
            g.writeCharacteristic(c, bytes, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) ==
                BluetoothGatt.GATT_SUCCESS
        } else {
            @Suppress("DEPRECATION")
            run {
                c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                c.value = bytes
                g.writeCharacteristic(c)
            }
        }
        if (!ok) {
            writing = false
            fail("Could not write to the speaker.")
        }
    }

    private fun handleChunk(bytes: ByteArray) {
        for (l in lines.feed(String(bytes, Charsets.UTF_8))) {
            Protocol.parseReply(l)?.let { listener.onReply(it) }
        }
    }

    private val callback = object : BluetoothGattCallback() {
        private fun post(gen: Int = generation, block: () -> Unit) {
            main.post { if (gen == generation) block() }
        }

        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            val gen = generation
            post(gen) {
                if (newState == BluetoothProfile.STATE_CONNECTED) {
                    if (!g.requestMtu(517)) g.discoverServices()
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                    val wasReady = state == LinkState.READY
                    teardown()
                    set(
                        LinkState.DISCONNECTED,
                        if (wasReady) "Connection to the speaker lost." else "Could not connect (status $status).",
                    )
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            post {
                if (status == BluetoothGatt.GATT_SUCCESS) this@BleLink.mtu = mtu
                g.discoverServices()
            }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            post {
                val service = g.getService(TIMEBOX_SERVICE_UUID)
                val cmd = service?.getCharacteristic(COMMAND_UUID)
                val reply = service?.getCharacteristic(REPLY_UUID)
                if (status != BluetoothGatt.GATT_SUCCESS || cmd == null || reply == null) {
                    fail("The speaker does not offer the app service.")
                    return@post
                }
                command = cmd
                g.setCharacteristicNotification(reply, true)
                val cccd = reply.getDescriptor(CCCD_UUID)
                if (cccd == null) {
                    fail("The reply characteristic has no notification switch.")
                    return@post
                }
                val ok = if (Build.VERSION.SDK_INT >= 33) {
                    g.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) ==
                        BluetoothGatt.GATT_SUCCESS
                } else {
                    @Suppress("DEPRECATION")
                    run {
                        cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                        g.writeDescriptor(cccd)
                    }
                }
                if (!ok) fail("Could not enable replies.")
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            post {
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    main.removeCallbacks(stepTimeout)
                    set(LinkState.READY, "Connected (MTU $mtu).")
                } else {
                    fail(authMessage(status, "enable replies"))
                }
            }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            post {
                writing = false
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    listener.onReply(Reply("ERR", emptyMap(), listOf(authMessage(status, "send a command")), ""))
                    queue.clear()
                } else {
                    pump()
                }
            }
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            post { handleChunk(value) }
        }

        @Deprecated("Used before Android 13")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            @Suppress("DEPRECATION")
            val v = c.value ?: return
            post { handleChunk(v) }
        }
    }

    private fun authMessage(status: Int, what: String): String =
        if (status == 5 || status == 15) {
            "The speaker refused to $what because the link is not encrypted (status $status). " +
                "Forget the speaker in the phone's Bluetooth settings, put it in pairing mode and pair again."
        } else {
            "Could not $what (status $status)."
        }
}
