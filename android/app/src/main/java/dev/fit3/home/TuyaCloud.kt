package dev.fit3.home

import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import java.security.MessageDigest
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

class CloudScene(val homeId: String, val sceneId: String, val actionsSha256: String, val name: String) {
    override fun equals(other: Any?) = other is CloudScene && homeId == other.homeId && sceneId == other.sceneId && actionsSha256 == other.actionsSha256 && name == other.name
    override fun hashCode() = listOf(homeId, sceneId, actionsSha256, name).hashCode()
    override fun toString() = "CloudScene(<redacted>)"
}

/**
 * Private Tuya cloud project credentials and the fixed allowlist of seven tap-to-run toggle scenes (slot order).
 * Every control is a guarded scene; the app never sends a raw device command. Never logged or shown: toString is redacted.
 */
class CloudConfig(val region: String, val accessId: String, val accessSecret: String, val scenes: Map<String, CloudScene>) {
    companion object {
        val SCENE_KEYS = listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS")
        val HOSTS = mapOf("us" to "openapi.tuyaus.com", "eu" to "openapi.tuyaeu.com", "cn" to "openapi.tuyacn.com",
            "in" to "openapi.tuyain.com", "us-e" to "openapi-ueaz.tuyaus.com", "eu-w" to "openapi-weaz.tuyaeu.com")
        private val ID = Regex("[A-Za-z0-9_-]{1,128}")
        private val CREDENTIAL = Regex("[A-Za-z0-9_-]{8,128}")
        private val SHA256 = Regex("[0-9a-f]{64}")

        /** Parses the provisioning/storage JSON shape of .cache/tuya-direct/cloud.json (a "devices" field is ignored).
         *  Error messages never echo values. */
        fun fromJson(text: String): CloudConfig {
            val root = PyJson.parse(text) as? Map<*, *> ?: throw IllegalArgumentException("Cloud config must be an object")
            fun str(map: Map<*, *>, name: String) = map[name] as? String ?: throw IllegalArgumentException("Cloud config field $name missing")
            val scenes = root["scenes"] as? Map<*, *> ?: throw IllegalArgumentException("Cloud config scenes missing")
            return CloudConfig(str(root, "region"), str(root, "access_id"), str(root, "access_secret"),
                scenes.entries.associate { (key, value) ->
                    val scene = value as? Map<*, *> ?: throw IllegalArgumentException("Cloud scene entry invalid")
                    (key as String) to CloudScene(str(scene, "home_id"), str(scene, "scene_id"), str(scene, "actions_sha256"), str(scene, "name"))
                }).also { it.validate() }
        }
    }
    val host: String get() = HOSTS[region] ?: throw IllegalArgumentException("Unknown Tuya region")
    fun validate() {
        require(region in HOSTS) { "Unknown Tuya region" }
        require(accessId.matches(CREDENTIAL) && accessSecret.matches(CREDENTIAL)) { "Tuya access ID/secret missing or malformed" }
        require(scenes.keys.all { it in SCENE_KEYS || it.matches(Regex("HOME_(0[9]|1[0-9]|2[0-4])")) }) { "Unknown scene slot" }
        scenes.values.forEach {
            require(it.homeId.matches(ID) && it.sceneId.matches(ID) && it.actionsSha256.matches(SHA256) && it.name.length in 1..200) { "Scene entry malformed" }
        }
    }
    fun toJson(): String = PyJson.dumps(mapOf("region" to region, "access_id" to accessId, "access_secret" to accessSecret,
        "scenes" to scenes.mapValues { (_, s) -> mapOf("home_id" to s.homeId, "scene_id" to s.sceneId, "actions_sha256" to s.actionsSha256, "name" to s.name) }))
    override fun equals(other: Any?) = other is CloudConfig && toJson() == other.toJson()
    override fun hashCode() = toJson().hashCode()
    override fun toString() = "CloudConfig(<redacted>)"
}

/** One HTTPS exchange with the Tuya OpenAPI; returns the response body text. Must never retry. */
fun interface TuyaExchange { fun request(method: String, path: String, headers: Map<String, String>, body: ByteArray, remainingNanos: Long): String }

/** Bounded single-shot HTTPS: platform TLS + hostname verification, no redirects, 64 KiB cap, hard watchdog. */
class HttpsTuyaExchange(private val host: String, private val readTimeoutMillis: Int) : TuyaExchange {
    companion object {
        const val MAX_RESPONSE = 65536
        private val timer = Executors.newSingleThreadScheduledExecutor { work -> Thread(work, "https-deadline").apply { isDaemon = true } }
    }
    override fun request(method: String, path: String, headers: Map<String, String>, body: ByteArray, remainingNanos: Long): String {
        val deadline = System.nanoTime() + remainingNanos
        if (remainingNanos <= 0) throw SocketTimeoutException("Command deadline")
        val connection = URL("https://$host$path").openConnection() as javax.net.ssl.HttpsURLConnection
        val expired = AtomicBoolean(false)
        val watchdog = timer.schedule({ expired.set(true); connection.disconnect() }, remainingNanos, TimeUnit.NANOSECONDS)
        try {
            connection.connectTimeout = 2000
            connection.readTimeout = readTimeoutMillis
            connection.instanceFollowRedirects = false
            connection.useCaches = false
            connection.requestMethod = method
            headers.forEach { (name, value) -> connection.setRequestProperty(name, value) }
            if (method == "POST") {
                connection.doOutput = true
                // Fixed-length streaming bodies are not replayable by the platform HTTP stack.
                connection.setFixedLengthStreamingMode(body.size)
            }
            // DNS/TLS first, then refuse a stale command before any HTTP bytes are written.
            connection.connect()
            if (System.nanoTime() >= deadline) throw SocketTimeoutException("Command expired before dispatch")
            if (method == "POST") connection.outputStream.use { it.write(body) }
            check(connection.responseCode == 200) { "Cloud HTTP status unavailable" }
            return connection.inputStream.use { input ->
                val buffer = java.io.ByteArrayOutputStream()
                val chunk = ByteArray(4096)
                while (true) {
                    if (System.nanoTime() >= deadline) throw SocketTimeoutException("Command deadline")
                    val count = input.read(chunk)
                    if (count < 0) break
                    check(buffer.size() + count <= MAX_RESPONSE) { "Response too large" }
                    buffer.write(chunk, 0, count)
                }
                buffer.toByteArray().toString(Charsets.UTF_8)
            }
        } catch (failure: Exception) {
            if (expired.get() || System.nanoTime() >= deadline) throw SocketTimeoutException("Command deadline")
            throw failure
        } finally { watchdog.cancel(false); connection.disconnect() }
    }
}

/** Process-wide access token cache (memory only). Expiry uses a monotonic clock. */
class TokenCache {
    companion object { val shared = TokenCache() }
    private var owner = ""
    private var token = ""
    private var expires = Long.MIN_VALUE
    @Synchronized fun get(identity: String, now: Long): String? = if (identity == owner && token.isNotEmpty() && now < expires) token else null
    @Synchronized fun put(identity: String, value: String, expiresAt: Long) { owner = identity; token = value; expires = expiresAt }
    @Synchronized fun invalidate() { token = ""; expires = Long.MIN_VALUE }
}

data class CloudCheckItem(val key: String, val ok: Boolean, val detail: String)

/**
 * Direct Tuya scene control. No request is ever retried or replayed:
 * a rejected/uncertain response fails the whole command and only invalidates the cached token.
 */
class TuyaCloud(
    private val config: CloudConfig,
    private val exchange: TuyaExchange,
    private val tokens: TokenCache = TokenCache.shared,
    private val monotonicNanos: () -> Long = { android.os.SystemClock.elapsedRealtimeNanos() },
    private val wallMillis: () -> Long = { System.currentTimeMillis() },
    private val sleeper: (Long) -> Unit = { Thread.sleep(it) },
) {
    companion object {
        const val ALL_OFF = "ALL_OFF"
        const val BUDGET_SECONDS = 12L
        const val ALL_OFF_BUDGET_SECONDS = 35L
        const val SETTLE_MILLIS = 1000L
        private val HEX = "0123456789abcdef".toCharArray()
        fun hex(bytes: ByteArray) = buildString { bytes.forEach { append(HEX[(it.toInt() shr 4) and 15]).append(HEX[it.toInt() and 15]) } }
        fun sha256Hex(bytes: ByteArray) = hex(MessageDigest.getInstance("SHA-256").digest(bytes))
        /** HMAC-SHA256 over access_id + token + t + METHOD\nsha256(body)\n\npath, uppercase hex (gateway _request). */
        fun sign(accessId: String, secret: String, token: String, stamp: String, method: String, path: String, body: ByteArray): String {
            val signing = method + "\n" + sha256Hex(body) + "\n\n" + path
            val mac = Mac.getInstance("HmacSHA256").apply { init(SecretKeySpec(secret.toByteArray(Charsets.UTF_8), "HmacSHA256")) }
            return hex(mac.doFinal((accessId + token + stamp + signing).toByteArray(Charsets.UTF_8))).uppercase()
        }
        /** Same as gateway action_hash: sha256(json.dumps(actions, sort_keys=True, separators=(",", ":"))). */
        fun actionHash(actions: Any?) = sha256Hex(PyJson.dumps(actions).toByteArray(Charsets.UTF_8))
        /** urllib.parse.quote(value, safe=""). */
        fun quote(value: String) = buildString {
            value.toByteArray(Charsets.UTF_8).forEach { byte ->
                val c = byte.toInt() and 255
                if (c in 'A'.code..'Z'.code || c in 'a'.code..'z'.code || c in '0'.code..'9'.code || c in "_.-~".map { it.code }) append(c.toChar())
                else append('%').append(HEX[c shr 4].uppercaseChar()).append(HEX[c and 15].uppercaseChar())
            }
        }
        private fun truthy(value: Any?) = when (value) {
            null, false -> false
            is String -> value.isNotEmpty()
            is JsonNumber -> java.math.BigDecimal(value.raw).signum() != 0
            is Map<*, *> -> value.isNotEmpty()
            is List<*> -> value.isNotEmpty()
            else -> true
        }
    }

    private var deadline = Long.MAX_VALUE
    private var token = ""
    private val identity get() = config.host + "|" + config.accessId

    private fun remaining(): Long = if (deadline == Long.MAX_VALUE) TimeUnit.SECONDS.toNanos(ALL_OFF_BUDGET_SECONDS) else deadline - monotonicNanos()

    private fun request(method: String, path: String, body: ByteArray = ByteArray(0), token: String = ""): Any? {
        val remaining = remaining()
        if (remaining <= 0) throw SocketTimeoutException("Cloud command expired before dispatch")
        val stamp = wallMillis().toString()
        val headers = linkedMapOf("client_id" to config.accessId, "t" to stamp, "sign_method" to "HMAC-SHA256",
            "sign" to sign(config.accessId, config.accessSecret, token, stamp, method, path, body))
        if (token.isNotEmpty()) headers["access_token"] = token
        if (body.isNotEmpty()) headers["Content-Type"] = "application/json"
        val response = runCatching { PyJson.parse(exchange.request(method, path, headers, body, remaining)) }
            .getOrElse { if (it is SocketTimeoutException) { tokens.invalidate(); throw it }; null }
        if (response !is Map<*, *> || response["success"] != true) {
            // Do not refresh-and-replay a rejected or uncertain POST; a later distinct command may authenticate again.
            tokens.invalidate()
            throw IllegalStateException("Cloud request rejected or unknown")
        }
        return response["result"]
    }

    private fun auth() {
        tokens.get(identity, monotonicNanos())?.let { token = it; return }
        val result = request("GET", "/v1.0/token?grant_type=1") as? Map<*, *>
        val value = result?.get("access_token") as? String
        check(!value.isNullOrEmpty()) { "Cloud authentication unavailable" }
        val seconds = when (val expire = if (result!!.containsKey("expire_time")) result["expire_time"] else JsonNumber("0")) {
            is JsonNumber -> java.math.BigDecimal(expire.raw).toLong()
            is String -> expire.trim().toLong()
            is Boolean -> if (expire) 1 else 0
            else -> throw IllegalStateException("Cloud authentication unavailable")
        }
        token = value
        tokens.put(identity, value, monotonicNanos() + TimeUnit.SECONDS.toNanos(maxOf(0, seconds - 60)))
    }

    private fun sceneRow(key: String): Map<*, *> {
        auth()
        val scene = config.scenes[key] ?: throw IllegalStateException("Scene unavailable")
        val rows = request("GET", "/v1.1/homes/${quote(scene.homeId)}/scenes", token = token)
        val matches = (rows as? List<*>)?.filterIsInstance<Map<*, *>>()?.filter { row ->
            (if (truthy(row["id"])) row["id"] else row["scene_id"]) == scene.sceneId
        } ?: emptyList()
        check(matches.size == 1 && matches[0]["enabled"] == true && actionHash(matches[0]["actions"]) == scene.actionsSha256) { "Scene disabled, missing, or changed" }
        return matches[0]
    }

    /** Read-only discovery. The returned action fingerprint is checked again before each command. */
    fun discover(homeId: String): List<CloudScene> {
        require(homeId.matches(Regex("[A-Za-z0-9_-]{1,128}"))) { "Invalid home ID" }
        deadline = monotonicNanos() + TimeUnit.SECONDS.toNanos(ALL_OFF_BUDGET_SECONDS)
        try {
            auth()
            val rows = request("GET", "/v1.1/homes/${quote(homeId)}/scenes", token = token) as? List<*>
                ?: throw IllegalStateException("Scene list unavailable")
            return rows.filterIsInstance<Map<*, *>>().mapNotNull { row ->
                val id = (if (truthy(row["id"])) row["id"] else row["scene_id"]) as? String
                val name = row["name"] as? String
                if (row["enabled"] != true || id == null || !id.matches(Regex("[A-Za-z0-9_-]{1,128}")) || name.isNullOrBlank() || name.length > 200 || row["actions"] !is List<*>) null
                else CloudScene(homeId, id, actionHash(row["actions"]), name)
            }
        } finally { deadline = Long.MAX_VALUE }
    }

    fun checkScene(key: String): String = sceneRow(key).let { config.scenes.getValue(key).name }

    private fun status(path: String, code: String): Boolean {
        val rows = request("GET", "$path/status", token = token)
        val values = (rows as? List<*>)?.filterIsInstance<Map<*, *>>()?.filter { it["code"] == code }?.map { it["value"] } ?: emptyList()
        check(values.size == 1 && values[0] is Boolean) { "Cloud did not report a definite relay state" }
        return values[0] as Boolean
    }

    private fun fireScene(key: String) {
        val scene = config.scenes.getValue(key)
        val result = request("POST", "/v1.0/homes/${quote(scene.homeId)}/scenes/${quote(scene.sceneId)}/trigger", "{}".toByteArray(), token)
        check(result == true) { "Scene acceptance unknown" }
    }

    /** Reads every light first and aborts with no change if any state is indefinite; acts only on lights reported ON. */
    private fun allOff(): Pair<Int, Int> {
        auth()
        data class Light(val key: String, val path: String, val code: String)
        val lights = mutableListOf<Light>()
        check(config.scenes.isNotEmpty()) { "No scenes configured" }
        for (key in config.scenes.keys) {
            val actions = sceneRow(key)["actions"]
            val action = (actions as? List<*>)?.singleOrNull() as? Map<*, *>
            val entity = action?.get("entity_id") as? String
            check(actions is List<*> && actions.size == 1 && action != null && action["executor_property"] == mapOf("switch_1" to "toggle") && !entity.isNullOrEmpty()) { "Scene is not a single switch_1 toggle" }
            lights.add(Light(key, "/v1.0/iot-03/devices/" + quote(entity!!), "switch_1"))
        }
        // Two controls toggling the same light would cancel out: refuse before changing anything.
        check(lights.map { it.path }.toSet().size == lights.size) { "Two scenes toggle the same light" }
        val states = lights.associate { it.key to status(it.path, it.code) }
        val on = lights.filter { states.getValue(it.key) }.map { it.key }
        for (key in on) fireScene(key)
        for (attempt in 0 until 4) {
            if (lights.filter { it.key in on }.none { status(it.path, it.code) }) break
            check(attempt != 3) { "Cloud readback still reports a light on" }
            sleeper(SETTLE_MILLIS)
        }
        return on.size to lights.size - on.size
    }

    fun trigger(key: String) {
        deadline = monotonicNanos() + TimeUnit.SECONDS.toNanos(if (key == ALL_OFF) ALL_OFF_BUDGET_SECONDS else BUDGET_SECONDS)
        try {
            when (key) {
                ALL_OFF -> allOff()
                in config.scenes.keys -> { sceneRow(key); fireScene(key) } // Read-only guard against repurposed scenes.
                else -> throw IllegalArgumentException("Unknown control")
            }
        } finally { deadline = Long.MAX_VALUE }
    }

    /** Read-only: token and the seven scene guards. Never POSTs. */
    fun check(): List<CloudCheckItem> {
        deadline = monotonicNanos() + TimeUnit.SECONDS.toNanos(ALL_OFF_BUDGET_SECONDS)
        try {
            auth()
            return config.scenes.keys.map { key -> runCatching { checkScene(key) }.fold({ CloudCheckItem(key, true, "enabled, actions match") }, { CloudCheckItem(key, false, "scene missing, disabled or changed") }) }
        } finally { deadline = Long.MAX_VALUE }
    }
}
