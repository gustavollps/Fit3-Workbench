package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * What the phone tells the band's Map app while it waits for a GPS fix: [PATH], exactly 12 bytes, little endian:
 * "GPS1", u32 sequence (bumped on every write, so a heartbeat is a new record), u8 state (3 = stopped: the answer to "GPS OFF"), u8 reason, u16 zero. Band side: watch/mapgps.h.
 * It is written inside the position feed's band session (no new channel); the position file itself stays untouched.
 */
data class GpsStatus(val seq: Int, val state: State, val reason: Reason) {
    enum class State(val code: Int) { IDLE(0), ACQUIRING(1), UNAVAILABLE(2), STOPPED(3) }
    enum class Reason(val code: Int) { NONE(0), PERMISSION(1), LOCATION_OFF(2), TIMEOUT(3), PROVIDER(4), NO_ROUTE(5), START_REQUIRED(6), PERMISSIONS(7) }

    fun encode(): ByteArray =
        ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN).put(MAGIC).putInt(seq).put(state.code.toByte()).put(reason.code.toByte()).putShort(0).array()

    companion object {
        // One process-wide counter prevents a one-off error and a newly started feed sharing a sequence.
        private val sequence = java.util.concurrent.atomic.AtomicInteger(System.currentTimeMillis().toInt())
        fun nextSequence(): Int = sequence.incrementAndGet()
        const val PATH = "${dev.fit3.home.MapSlots.DIR}/mapgps.bin"
        const val SIZE = 12
        /** The feed waits this long for a first usable fix before reporting "GPS unavailable (timeout)". A cold start outdoors takes 30 to 60 s, assisted starts a few seconds; indoors a fix may never come. It keeps listening after the timeout: a fix still clears the message. */
        const val FIX_TIMEOUT_MS = 90_000L
        /** While not IDLE the status is rewritten this often (a heartbeat), so the band can tell a live status from a file left by an old session. */
        const val HEARTBEAT_MS = 2_000L
        private val MAGIC = "GPS1".toByteArray(Charsets.ISO_8859_1)

        fun decode(data: ByteArray): GpsStatus? {
            if (data.size != SIZE || !data.copyOf(4).contentEquals(MAGIC)) return null
            val b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN); b.position(4)
            val seq = b.getInt(); val s = b.get().toInt(); val r = b.get().toInt()
            val state = State.values().firstOrNull { it.code == s } ?: return null
            val reason = Reason.values().firstOrNull { it.code == r } ?: return null
            return GpsStatus(seq, state, reason)
        }

        /**
         * Report unavailable permissions/providers even if a recent fix remains on screen. Otherwise a current fix means IDLE;
         * no usable fix after [timeoutMs] means timeout (or [Reason.PERMISSIONS] when another blocking permission, such as background location, is missing: the likely cause), and before then still ACQUIRING.
         */
        fun evaluate(permission: Boolean, providerExists: Boolean, providerEnabled: Boolean, hasFix: Boolean, elapsedMs: Long, timeoutMs: Long = FIX_TIMEOUT_MS,
                     otherPermissionsMissing: Boolean = false): Pair<State, Reason> = when {
            !permission -> State.UNAVAILABLE to Reason.PERMISSION
            !providerExists -> State.UNAVAILABLE to Reason.PROVIDER
            !providerEnabled -> State.UNAVAILABLE to Reason.LOCATION_OFF
            hasFix -> State.IDLE to Reason.NONE
            elapsedMs >= timeoutMs -> State.UNAVAILABLE to if (otherPermissionsMissing) Reason.PERMISSIONS else Reason.TIMEOUT
            else -> State.ACQUIRING to Reason.NONE
        }
    }
}
