package dev.fit3.home

data class Command(val type: Int, val device: Int, val value: Int, val request: Int)
data class Reply(val command: Command, val state: Int, val status: Int, val source: String? = null)
object Protocol {
    const val SET = 1
    const val GET = 2
    const val TRIGGER = 3
    const val ACCEPTED = 5
    /** Interim, only in the band's status file: the phone has the command, the outcome follows (watch/control.h HC_PHONE). */
    const val PHONE = 7
    fun validate(c: Command) {
        require(c.type == SET || c.type == GET || c.type == TRIGGER)
        require(c.device in 1..24 && c.value in 0..1 && c.request in 1..65535)
        require(c.type == SET || c.value == 0)
        require(c.device <= 7 || c.type == TRIGGER) // 8 = ALL OFF, trigger only
    }
    fun decode(bytes: ByteArray): Command {
        require(bytes.size == 6 && bytes[0].toInt() == 1)
        fun u(i: Int) = bytes[i].toInt() and 255
        return Command(u(1), u(2), u(3), u(4) or (u(5) shl 8)).also(::validate)
    }
    fun encode(c: Command): ByteArray {
        validate(c)
        return byteArrayOf(1, c.type.toByte(), c.device.toByte(), c.value.toByte(), c.request.toByte(), (c.request shr 8).toByte())
    }
    fun encodeReply(r: Reply): ByteArray {
        validate(r.command)
        require(r.status in 0..5 && r.state in listOf(0, 1, 255))
        require(r.command.type != TRIGGER || r.status != 0)
        require(r.status != ACCEPTED || r.command.type == TRIGGER)
        require(r.status != 0 || r.state != 255)
        require(r.status == 0 || r.state == 255)
        val c = r.command
        return byteArrayOf(1, (c.type or 128).toByte(), c.device.toByte(), r.state.toByte(), c.request.toByte(), (c.request shr 8).toByte(), r.status.toByte(), 0)
    }
}
/** Attach only to a verified authenticated watch channel. A six-byte frame authenticates nobody. */
interface WatchTransport { val available: Boolean; fun send(frame: ByteArray) }
class UnavailableWatchTransport : WatchTransport {
    override val available = false
    override fun send(frame: ByteArray): Nothing = error("Native Fit3 transport has not been verified")
}
/** Session-bound duplicate cache: disconnect must discard this instance. Not authentication/replay security. */
class CommandProcessor(private val backend: (Command) -> Reply) {
    private val replies = LinkedHashMap<Int, Pair<Command, Reply>>()
    private var highestRequest = 0
    @Synchronized fun handle(c: Command): Reply {
        Protocol.validate(c)
        replies[c.request]?.let { require(it.first == c) { "Conflicting request ID" }; return it.second }
        require(c.request > highestRequest) { "Old request ID; establish a new authenticated session before rollover" }
        highestRequest = c.request
        val result = backend(c)
        require(result.command == c)
        replies[c.request] = c to result
        if (replies.size > 128) replies.remove(replies.keys.first())
        return result
    }
}
