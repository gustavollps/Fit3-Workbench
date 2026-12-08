package dev.fit3.home

import java.math.BigDecimal
import java.math.BigInteger
import java.math.MathContext
import java.math.RoundingMode

/** A JSON number kept as its source token, so it can be re-serialized exactly like Python's json module. */
class JsonNumber(val raw: String) {
    val isInteger get() = raw.none { it == '.' || it == 'e' || it == 'E' }
    override fun equals(other: Any?) = other is JsonNumber && PyJson.number(this) == PyJson.number(other)
    override fun hashCode() = PyJson.number(this).hashCode()
    override fun toString() = raw
}

/**
 * Minimal strict JSON reader/writer that mirrors CPython's `json.loads` and
 * `json.dumps(x, sort_keys=True, separators=(",", ":"))` (ensure_ascii, last duplicate key wins, Python
 * int/float repr). The Tuya scene guard hashes this canonical representation byte for byte.
 * Values: Map<String, Any?> (LinkedHashMap), List<Any?>, String, Boolean, JsonNumber, null.
 */
object PyJson {
    fun parse(text: String): Any? = Parser(text).run {
        skip(); val value = value(0); skip()
        require(pos == text.length) { "Trailing JSON data" }
        value
    }

    fun dumps(value: Any?): String = StringBuilder().also { write(it, value) }.toString()

    /** Canonical Python repr of a JSON number token (int for integer tokens, float repr otherwise). */
    fun number(n: JsonNumber): String {
        if (n.isInteger) return BigInteger(n.raw).toString()
        val value = n.raw.toDouble()
        require(!value.isInfinite() && !value.isNaN()) { "Non-finite JSON number" }
        return floatRepr(value)
    }

    /** Python repr(float): shortest round-trip digits; fixed notation when -4 < exponent10 <= 16. */
    fun floatRepr(value: Double): String {
        if (value == 0.0) return if (1.0 / value < 0) "-0.0" else "0.0"
        val sign = if (value < 0) "-" else ""
        val exact = BigDecimal(Math.abs(value))
        var digits = ""
        var decpt = 0
        for (precision in 1..17) {
            val rounded = exact.round(MathContext(precision, RoundingMode.HALF_EVEN))
            if (rounded.toDouble() == Math.abs(value)) {
                val stripped = rounded.stripTrailingZeros()
                digits = stripped.unscaledValue().toString()
                decpt = digits.length - stripped.scale()
                break
            }
        }
        check(digits.isNotEmpty())
        return sign + if (decpt > -4 && decpt <= 16) {
            when {
                decpt <= 0 -> "0." + "0".repeat(-decpt) + digits
                decpt >= digits.length -> digits + "0".repeat(decpt - digits.length) + ".0"
                else -> digits.substring(0, decpt) + "." + digits.substring(decpt)
            }
        } else {
            val exponent = decpt - 1
            val mantissa = if (digits.length == 1) digits else digits[0] + "." + digits.substring(1)
            mantissa + "e" + (if (exponent < 0) "-" else "+") + Math.abs(exponent).toString().padStart(2, '0')
        }
    }

    private fun compareCodePoints(a: String, b: String): Int {
        var i = 0; var j = 0
        while (i < a.length && j < b.length) {
            val x = a.codePointAt(i); val y = b.codePointAt(j)
            if (x != y) return x.compareTo(y)
            i += Character.charCount(x); j += Character.charCount(y)
        }
        return (a.length - i).compareTo(b.length - j)
    }

    private fun write(out: StringBuilder, value: Any?) {
        when (value) {
            null -> out.append("null")
            true -> out.append("true")
            false -> out.append("false")
            is String -> string(out, value)
            is JsonNumber -> out.append(number(value))
            is Int, is Long -> out.append(value.toString())
            is Map<*, *> -> {
                out.append('{')
                value.entries.map { (it.key as String) to it.value }.sortedWith { a, b -> compareCodePoints(a.first, b.first) }
                    .forEachIndexed { index, (key, item) -> if (index > 0) out.append(','); string(out, key); out.append(':'); write(out, item) }
                out.append('}')
            }
            is List<*> -> { out.append('['); value.forEachIndexed { index, item -> if (index > 0) out.append(','); write(out, item) }; out.append(']') }
            else -> throw IllegalArgumentException("Unsupported JSON value")
        }
    }

    private fun string(out: StringBuilder, text: String) {
        out.append('"')
        for (c in text) {
            when (c) {
                '"' -> out.append("\\\"")
                '\\' -> out.append("\\\\")
                '\n' -> out.append("\\n")
                '\r' -> out.append("\\r")
                '\t' -> out.append("\\t")
                '\b' -> out.append("\\b")
                '\u000c' -> out.append("\\f")
                else -> if (c in ' '..'~') out.append(c) else out.append("\\u").append(Integer.toHexString(c.code).padStart(4, '0'))
            }
        }
        out.append('"')
    }

    private class Parser(val text: String) {
        var pos = 0
        fun skip() { while (pos < text.length && text[pos] in " \t\n\r") pos++ }
        fun value(depth: Int): Any? {
            require(depth < 64 && pos < text.length) { "Invalid JSON" }
            return when (val c = text[pos]) {
                '{' -> obj(depth)
                '[' -> array(depth)
                '"' -> string()
                't' -> literal("true", true)
                'f' -> literal("false", false)
                'n' -> literal("null", null)
                else -> if (c == '-' || c in '0'..'9') number() else throw IllegalArgumentException("Invalid JSON")
            }
        }
        fun literal(word: String, value: Any?): Any? {
            require(text.startsWith(word, pos)) { "Invalid JSON literal" }
            pos += word.length
            return value
        }
        fun obj(depth: Int): Map<String, Any?> {
            pos++
            val result = LinkedHashMap<String, Any?>()
            skip()
            if (pos < text.length && text[pos] == '}') { pos++; return result }
            while (true) {
                skip()
                require(pos < text.length && text[pos] == '"') { "Invalid JSON object key" }
                val key = string()
                skip(); expect(':'); skip()
                result.remove(key) // Python keeps the last duplicate, at its last position (irrelevant once sorted).
                result[key] = value(depth + 1)
                skip()
                require(pos < text.length) { "Unterminated JSON object" }
                if (text[pos] == ',') { pos++; continue }
                expect('}'); return result
            }
        }
        fun array(depth: Int): List<Any?> {
            pos++
            val result = ArrayList<Any?>()
            skip()
            if (pos < text.length && text[pos] == ']') { pos++; return result }
            while (true) {
                skip(); result.add(value(depth + 1)); skip()
                require(pos < text.length) { "Unterminated JSON array" }
                if (text[pos] == ',') { pos++; continue }
                expect(']'); return result
            }
        }
        fun expect(c: Char) { require(pos < text.length && text[pos] == c) { "Invalid JSON" }; pos++ }
        fun number(): JsonNumber {
            val match = NUMBER.find(text, pos)
            require(match != null && match.range.first == pos) { "Invalid JSON number" }
            pos = match.range.last + 1
            return JsonNumber(match.value).also { number(it) }
        }
        fun string(): String {
            pos++
            val out = StringBuilder()
            while (true) {
                require(pos < text.length) { "Unterminated JSON string" }
                val c = text[pos++]
                when {
                    c == '"' -> return out.toString()
                    c == '\\' -> {
                        require(pos < text.length) { "Invalid JSON escape" }
                        when (val e = text[pos++]) {
                            '"', '\\', '/' -> out.append(e)
                            'b' -> out.append('\b'); 'f' -> out.append('\u000c'); 'n' -> out.append('\n')
                            'r' -> out.append('\r'); 't' -> out.append('\t')
                            'u' -> {
                                require(pos + 4 <= text.length) { "Invalid JSON escape" }
                                val hex = text.substring(pos, pos + 4)
                                require(hex.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }) { "Invalid JSON escape" }
                                out.append(hex.toInt(16).toChar()); pos += 4
                            }
                            else -> throw IllegalArgumentException("Invalid JSON escape")
                        }
                    }
                    c < ' ' -> throw IllegalArgumentException("Control character in JSON string")
                    else -> out.append(c)
                }
            }
        }
        companion object { val NUMBER = Regex("-?(?:0|[1-9][0-9]*)(?:\\.[0-9]+)?(?:[eE][-+]?[0-9]+)?") }
    }
}
