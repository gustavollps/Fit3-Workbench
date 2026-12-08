package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

/** All identifiers and keys here are fake. */
class FakeTuya {
    data class Call(val method: String, val path: String, val headers: Map<String, String>, val body: String)
    val calls = mutableListOf<Call>()
    var now = 0L
    val tokens = TokenCache()
    var tokenCount = 0
    /** Cloud-reported switch states by device/entity id; null = indefinite (missing status row). */
    val state = mutableMapOf<String, Boolean?>()
    val online = mutableMapOf<String, Boolean>()
    val enabled = mutableMapOf<String, Boolean>()
    /** Scene id -> actions JSON as the cloud returns it. */
    val actions = mutableMapOf<String, String>()
    var failPost: String? = null
    var throwOn: ((Call) -> Exception?)? = null
    var ignoreCommands = false

    companion object {
        fun sceneActions(entity: String) = """[{"entity_id":"$entity","action_executor":"dpIssue","executor_property":{"switch_1":"toggle"},"entity_name":"Luz çã"}]"""
        val config: CloudConfig = run {
            val scenes = CloudConfig.SCENE_KEYS.mapIndexed { i, key -> key to CloudScene("home1", "scene$i", TuyaCloud.actionHash(PyJson.parse(sceneActions("ent$i"))), "Fake $key") }.toMap()
            CloudConfig("us", "fakeAccessId0123456789", "fakeSecretABCDEFfakeSecretABCDEF", scenes)
        }
    }

    init {
        CloudConfig.SCENE_KEYS.indices.forEach { i -> enabled["scene$i"] = true; actions["scene$i"] = sceneActions("ent$i"); state["ent$i"] = false }
    }

    private fun ok(result: String) = """{"success":true,"t":1,"result":$result}"""

    val exchange = TuyaExchange { method, path, headers, body, remaining ->
        assertTrue(remaining > 0)
        val call = Call(method, path, headers, String(body, Charsets.UTF_8))
        calls.add(call)
        throwOn?.invoke(call)?.let { throw it }
        if (method == "POST" && failPost != null) return@TuyaExchange failPost!!
        val device = Regex("/v1.0/iot-03/devices/([^/]+)(/status|/commands)?").matchEntire(path)
        when {
            path == "/v1.0/token?grant_type=1" -> { tokenCount++; ok("""{"access_token":"tok$tokenCount","expire_time":7200,"refresh_token":"r","uid":"u"}""") }
            method == "GET" && path == "/v1.1/homes/home1/scenes" ->
                ok(enabled.keys.sorted().joinToString(",", "[", "]") { """{"id":"$it","name":"n","enabled":${enabled[it]},"actions":${actions[it]}}""" })
            method == "POST" && path.matches(Regex("/v1.0/homes/home1/scenes/scene\\d/trigger")) -> {
                assertEquals("{}", call.body)
                val entity = Regex("\"entity_id\":\"([^\"]+)\"").find(actions[path.split('/')[5]]!!)!!.groupValues[1]
                if (!ignoreCommands) state[entity] = !(state[entity] ?: false)
                ok("true")
            }
            device != null && method == "GET" && device.groupValues[2] == "/status" -> {
                val value = state[device.groupValues[1]]
                ok(if (value == null) """[{"code":"countdown_1","value":0}]""" else """[{"code":"switch_1","value":$value},{"code":"countdown_1","value":0}]""")
            }
            else -> """{"success":false,"code":1108,"msg":"uri path invalid"}"""
        }
    }

    fun cloud() = TuyaCloud(config, exchange, tokens, { now }, { 1700000000123L }, { now += it * 1_000_000 })
    fun backend() = Backend(Settings(config)) { cloud() }
    fun posts() = calls.filter { it.method == "POST" }
}

class TuyaCloudTest {
    @Test fun extraSlotFiresOnlyItsAssignedGuardedScene() {
        val fake = FakeTuya()
        val extra = CloudConfig(FakeTuya.config.region, FakeTuya.config.accessId, FakeTuya.config.accessSecret,
            mapOf("HOME_09" to FakeTuya.config.scenes.getValue("KITCHEN_LIGHTS")))
        val cloud = TuyaCloud(extra, fake.exchange, fake.tokens, { fake.now }, { 1700000000123L }, { fake.now += it * 1_000_000 })
        cloud.trigger("HOME_09")
        assertEquals(1, fake.posts().size)
        assertTrue(fake.posts().single().path.endsWith("/scene0/trigger"))
        assertThrows(IllegalArgumentException::class.java) { cloud.trigger("HOME_10") }
        assertEquals(1, fake.posts().size)
    }

    @Test fun discoveryIsReadOnlyAndCapturesEnabledSceneGuard() {
        val fake = FakeTuya()
        fake.enabled["scene1"] = false
        val scenes = fake.cloud().discover("home1")
        assertEquals(6, scenes.size)
        assertFalse(scenes.any { it.sceneId == "scene1" })
        assertEquals(TuyaCloud.actionHash(PyJson.parse(fake.actions.getValue("scene0"))), scenes.first { it.sceneId == "scene0" }.actionsSha256)
        assertTrue(fake.posts().isEmpty())
        assertThrows(IllegalArgumentException::class.java) { fake.cloud().discover("../bad") }
    }

    @Test fun signatureMatchesGatewayAlgorithmVectors() {
        // Expected request signatures for these fake keys at t=1700000000123.
        val id = "fakeAccessId0123456789"; val secret = "fakeSecretABCDEFfakeSecretABCDEF"
        assertEquals("B00A1C0CCDF109AAC1DB68236E3E91C05FF9B4DE5746CC9D97D950C411ABEF58", TuyaCloud.sign(id, secret, "", "1700000000123", "GET", "/v1.0/token?grant_type=1", ByteArray(0)))
        assertEquals("F2498D1FF5C138E379FEC6901E60635E4EE79F675695D18D6DF0A8D1451B6811", TuyaCloud.sign(id, secret, "fake-token-xyz", "1700000000123", "POST", "/v1.0/homes/123/scenes/abc/trigger", "{}".toByteArray()))
        assertEquals("8B65D0BD2E408B48918764D1A461F3F36A8E0DAFA3C2493F4FEBD5B0377C45E8", TuyaCloud.sign(id, secret, "fake-token-xyz", "1700000000123", "POST", "/v1.0/iot-03/devices/dev1/commands", """{"commands":[{"code":"switch_1","value":false}]}""".toByteArray()))
    }

    @Test fun requestHeadersMatchGateway() {
        val fake = FakeTuya()
        assertEquals(Protocol.ACCEPTED, fake.backend().execute(Command(Protocol.TRIGGER, 1, 0, 1)).status)
        val token = fake.calls.first()
        assertEquals(mapOf("client_id" to "fakeAccessId0123456789", "t" to "1700000000123", "sign_method" to "HMAC-SHA256",
            "sign" to "B00A1C0CCDF109AAC1DB68236E3E91C05FF9B4DE5746CC9D97D950C411ABEF58"), token.headers)
        val post = fake.posts().single()
        assertEquals("tok1", post.headers["access_token"])
        assertEquals("application/json", post.headers["Content-Type"])
        assertEquals(TuyaCloud.sign(FakeTuya.config.accessId, FakeTuya.config.accessSecret, "tok1", "1700000000123", "POST", post.path, "{}".toByteArray()), post.headers["sign"])
        assertFalse(fake.calls.filter { it.method == "GET" }.any { it.headers.containsKey("Content-Type") })
    }

    @Test fun actionHashMatchesPythonJsonDumps() {
        // Raw cloud text: unsorted keys, raw UTF-8, escapes, duplicate key, Python int/float formatting edge cases. "~u" stands for a JSON backslash-u escape.
        val raw = """[{"executor_property":{"switch_1":"toggle"},"entity_id":"e1","action_executor":"dpIssue","entity_name":"Luz Cozinha ção 😀 \"q\" \\ \/\t~u007f~uD83D~uDE00","n":[1,-0,2.5,1E-5,1e16,1e15,0.0001,-0.0,123456789012345678901234567890,1.5E2,0.1,100.0,1.7976931348623157e308,5e-324],"z":null,"b":true,"é":1,"Z":2,"a":false,"a":true, "~uE000":1, "😀":2}]""".replace("~u", "\\u")
        val canonical = """[{"Z":2,"a":true,"action_executor":"dpIssue","b":true,"entity_id":"e1","entity_name":"Luz Cozinha ~u00e7~u00e3o ~ud83d~ude00 \"q\" \\ /\t~u007f~ud83d~ude00","executor_property":{"switch_1":"toggle"},"n":[1,0,2.5,1e-05,1e+16,1000000000000000.0,0.0001,-0.0,123456789012345678901234567890,150.0,0.1,100.0,1.7976931348623157e+308,5e-324],"z":null,"~u00e9":1,"~ue000":1,"~ud83d~ude00":2}]""".replace("~u", "\\u")
        assertEquals(canonical, PyJson.dumps(PyJson.parse(raw)))
        // Canonical action hashes for the parsed JSON and null.
        assertEquals("62baec1b72ec1506393d94817036fc849d9a55af13e5d2e09bd883a4189afaf4", TuyaCloud.actionHash(PyJson.parse(raw)))
        assertEquals("74234e98afe7498fb5daf1f36ac2d78acc339464f950703b8c019892f982b90b", TuyaCloud.actionHash(null))
        listOf("[1,]", "{\"a\":1", "NaN", "[01]", "\"\u0001\"", "[1e400]", "1 2").forEach { bad ->
            assertThrows(bad, IllegalArgumentException::class.java) { PyJson.parse(bad) }
        }
    }

    @Test fun sceneTriggerSendsOneGuardedPost() {
        val fake = FakeTuya()
        val reply = fake.backend().execute(Command(Protocol.TRIGGER, 3, 0, 7))
        assertEquals(Reply(Command(3, 3, 0, 7), 255, Protocol.ACCEPTED, "scene"), reply)
        // Slot 3 (CLIMB) -> BUG_TRAP, the third scene in the allowlist.
        assertEquals(listOf("GET /v1.0/token?grant_type=1", "GET /v1.1/homes/home1/scenes", "POST /v1.0/homes/home1/scenes/scene2/trigger"), fake.calls.map { it.method + " " + it.path })
    }

    @Test fun sceneGuardRejectsDisabledChangedMissingOrDuplicateScenes() {
        val cases: List<(FakeTuya) -> Unit> = listOf(
            { it.enabled["scene0"] = false },
            { it.actions["scene0"] = FakeTuya.sceneActions("other_device") },
            { it.actions["scene0"] = it.actions["scene0"]!!.replace("toggle", "on") },
            { it.enabled.remove("scene0") },
        )
        cases.forEachIndexed { index, mutate ->
            val fake = FakeTuya().also(mutate)
            val reply = fake.backend().execute(Command(Protocol.TRIGGER, 1, 0, 1))
            assertEquals("case $index", 3, reply.status)
            assertTrue("case $index", fake.posts().isEmpty())
        }
        // Two rows carrying the same scene id are ambiguous: no POST.
        val dup = FakeTuya()
        val exchange = TuyaExchange { m, p, h, b, r ->
            val text = dup.exchange.request(m, p, h, b, r)
            if (p.endsWith("/scenes")) text.replace("\"id\":\"scene1\"", "\"id\":\"scene0\"") else text
        }
        val reply = Backend(Settings(FakeTuya.config)) { TuyaCloud(FakeTuya.config, exchange, dup.tokens, { 0L }, { 1L }, {}) }.execute(Command(3, 1, 0, 1))
        assertEquals(3, reply.status)
        assertTrue(dup.posts().isEmpty())
    }

    @Test fun officeAndBedroomAreGuardedScenesNeverRawDeviceCommands() {
        // Slots 6-7 (OFFICE, BED) fire their own toggle scenes after the same guard as slots 1-5.
        for ((slot, scene) in listOf(6 to "scene5", 7 to "scene6")) {
            val fake = FakeTuya()
            assertEquals(Reply(Command(3, slot, 0, 1), 255, Protocol.ACCEPTED, "scene"), fake.backend().execute(Command(3, slot, 0, 1)))
            assertEquals(listOf("GET /v1.0/token?grant_type=1", "GET /v1.1/homes/home1/scenes", "POST /v1.0/homes/home1/scenes/$scene/trigger"), fake.calls.map { it.method + " " + it.path })
        }
        // A changed office scene is refused before any POST.
        val changed = FakeTuya().apply { actions["scene5"] = FakeTuya.sceneActions("other_device") }
        assertEquals(3, changed.backend().execute(Command(3, 6, 0, 1)).status)
        assertTrue(changed.posts().isEmpty())
    }

    @Test fun allOffAbortsOnIndefiniteStateWithoutAnyChange() {
        val fake = FakeTuya().apply { state["ent2"] = true; state["ent5"] = true; state["ent4"] = null }
        assertEquals(3, fake.backend().execute(Command(3, 8, 0, 1)).status)
        assertTrue(fake.posts().isEmpty())
        // A scene that is not a single switch_1 toggle also aborts before any change.
        val odd = FakeTuya().apply { state["ent5"] = true; actions["scene1"] = actions["scene1"]!!.replace("]", ",{\"entity_id\":\"x\",\"executor_property\":{\"switch_1\":\"toggle\"}}]") }
        val config = CloudConfig(FakeTuya.config.region, FakeTuya.config.accessId, FakeTuya.config.accessSecret,
            FakeTuya.config.scenes + ("LIVING_ROOM_LIGHTS" to CloudScene("home1", "scene1", TuyaCloud.actionHash(PyJson.parse(odd.actions["scene1"]!!)), "x")))
        assertEquals(3, Backend(Settings(config)) { TuyaCloud(config, odd.exchange, odd.tokens, { 0L }, { 1L }, {}) }.execute(Command(3, 8, 0, 1)).status)
        assertTrue(odd.posts().isEmpty())
        // Two scenes toggling the same light would cancel out: abort before any change.
        val twin = FakeTuya().apply { state["ent5"] = true; actions["scene6"] = FakeTuya.sceneActions("ent5") }
        val twinConfig = CloudConfig(FakeTuya.config.region, FakeTuya.config.accessId, FakeTuya.config.accessSecret,
            FakeTuya.config.scenes + ("BEDROOM_LIGHTS" to CloudScene("home1", "scene6", TuyaCloud.actionHash(PyJson.parse(twin.actions["scene6"]!!)), "x")))
        assertEquals(3, Backend(Settings(twinConfig)) { TuyaCloud(twinConfig, twin.exchange, twin.tokens, { 0L }, { 1L }, {}) }.execute(Command(3, 8, 0, 1)).status)
        assertTrue(twin.posts().isEmpty())
    }

    @Test fun allOffTurnsOffOnlyLightsReportedOn() {
        val fake = FakeTuya().apply { state["ent2"] = true; state["ent5"] = true }
        assertEquals(Reply(Command(3, 8, 0, 1), 255, Protocol.ACCEPTED, "all_off"), fake.backend().execute(Command(3, 8, 0, 1)))
        assertEquals(listOf("POST /v1.0/homes/home1/scenes/scene2/trigger {}", "POST /v1.0/homes/home1/scenes/scene5/trigger {}"),
            fake.posts().map { "${it.method} ${it.path} ${it.body}" })
        assertTrue(fake.state.values.all { it == false })
        // Nothing on: no command, still accepted; repeating is harmless.
        val idle = FakeTuya()
        assertEquals(Protocol.ACCEPTED, idle.backend().execute(Command(3, 8, 0, 1)).status)
        assertTrue(idle.posts().isEmpty())
        // Readback never settles: fails after four reads, still one command per ON light.
        val stuck = FakeTuya().apply { state["ent6"] = true; ignoreCommands = true }
        assertEquals(3, stuck.backend().execute(Command(3, 8, 0, 1)).status)
        assertEquals(1, stuck.posts().size)
        assertEquals(3_000_000_000L, stuck.now)
    }

    @Test fun timeoutIsStatusFourOtherErrorsAreThree() {
        val timeout = FakeTuya().apply { throwOn = { if (it.method == "POST") java.net.SocketTimeoutException("read") else null } }
        assertEquals(Reply(Command(3, 1, 0, 1), 255, 4), timeout.backend().execute(Command(3, 1, 0, 1)))
        assertEquals(1, timeout.posts().size)
        val broken = FakeTuya().apply { throwOn = { java.io.IOException("reset") } }
        assertEquals(Reply(Command(3, 1, 0, 1), 255, 3), broken.backend().execute(Command(3, 1, 0, 1)))
        assertEquals(1, broken.calls.size)
        // Deadline: the clock passing the 12 s budget before the POST refuses to send it.
        val slow = FakeTuya()
        slow.throwOn = { if (it.path.endsWith("/scenes")) { slow.now += 13_000_000_000L }; null }
        assertEquals(4, slow.backend().execute(Command(3, 1, 0, 1)).status)
        assertTrue(slow.posts().isEmpty())
        val junk = FakeTuya().apply { failPost = "<html>proxy</html>" }
        assertEquals(3, junk.backend().execute(Command(3, 6, 0, 1)).status)
    }

    @Test fun rejectedPostIsNeverRetriedAndOnlyDropsTheToken() {
        val fake = FakeTuya().apply { failPost = """{"success":false,"code":1010,"msg":"token invalid"}""" }
        for (slot in listOf(1, 6, 8)) {
            if (slot == 8) fake.state["ent6"] = true
            val before = fake.posts().size
            assertEquals(3, fake.backend().execute(Command(3, slot, 0, 1)).status)
            assertEquals("slot $slot", before + 1, fake.posts().size)
        }
        // Each failed command invalidated the token, so each later command authenticated again.
        assertEquals(3, fake.tokenCount)
    }

    @Test fun tokenIsCachedUntilShortlyBeforeExpiry() {
        val fake = FakeTuya()
        fake.backend().execute(Command(3, 1, 0, 1))
        fake.backend().execute(Command(3, 2, 0, 2))
        assertEquals(1, fake.tokenCount)
        fake.now += 7141L * 1_000_000_000
        fake.backend().execute(Command(3, 2, 0, 3))
        assertEquals(2, fake.tokenCount)
    }

    @Test fun cloudCheckIsReadOnly() {
        val fake = FakeTuya().apply { state["ent5"] = true }
        val items = fake.backend().checkCloud()
        assertEquals(CloudConfig.SCENE_KEYS, items.map { it.key })
        assertTrue(items.all { it.ok })
        assertTrue(fake.calls.all { it.method == "GET" })
        val bad = FakeTuya().apply { enabled["scene3"] = false; enabled["scene5"] = false }
        assertEquals(listOf("PORCH_LIGHTS", "OFFICE_LIGHTS"), bad.backend().checkCloud().filter { !it.ok }.map { it.key })
        assertTrue(bad.calls.all { it.method == "GET" })
        val noAuth = FakeTuya().apply { throwOn = { java.io.IOException() } }
        assertFalse(noAuth.backend().checkCloud().single().ok)
    }

    @Test fun nonTriggerCommandsFailClosedWithoutNetwork() {
        val fake = FakeTuya()
        assertEquals(3, fake.backend().execute(Command(Protocol.SET, 6, 1, 1)).status)
        assertEquals(3, fake.backend().execute(Command(Protocol.GET, 6, 0, 1)).status)
        assertTrue(fake.calls.isEmpty())
    }

    @Test fun quoteAndFloatReprMatchPython() {
        assertEquals("abc_-.~%2F%20%C3%A7", TuyaCloud.quote("abc_-.~/ ç"))
        mapOf(1.0 to "1.0", 0.1 to "0.1", 1e-4 to "0.0001", 1e-5 to "1e-05", 1e16 to "1e+16", 123.456 to "123.456", -2.5e-7 to "-2.5e-07", 1.5e300 to "1.5e+300").forEach { (value, text) ->
            assertEquals(text, PyJson.floatRepr(value))
        }
    }
}
