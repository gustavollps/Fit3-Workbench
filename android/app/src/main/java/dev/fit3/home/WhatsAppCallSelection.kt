package dev.fit3.home

/** Android-free reading of a call notification of WhatsApp or the phone app: is it an incoming call, and who is calling. */
object WhatsAppCallSelection {
    private val APP_NAMES = listOf("WhatsApp", "WhatsApp Business")
    /** Apps that post the phone's own call notification; the default phone app is added by [WhatsAppPhotos]. */
    private val PHONE_APPS = setOf("com.samsung.android.incallui", "com.samsung.android.dialer", "com.google.android.dialer", "com.android.incallui", "com.android.dialer")
    /** Titles of a phone call notification that name nobody (English only). */
    private val PHONE_LABELS = listOf("Incoming call", "Incoming voice call", "Incoming video call", "Phone", "Call", "Unknown")
    /** UTF-8 cap of the name: what the band takes ([CallName.path]), also used for the posted notice. */
    const val NAME_MAX_BYTES = 59
    /** `android.app.Notification.CATEGORY_CALL`, repeated so this file needs no Android classes. */
    private const val CATEGORY_CALL = "call"
    /** `Notification.CallStyle.CALL_TYPE_INCOMING`; 2 is ongoing, 3 screening. */
    private const val CALL_TYPE_INCOMING = 1

    /** [callType] is the `android.callType` extra, null when absent. Group summaries are deliberately not an input: WhatsApp's call notice is one. */
    data class Input(
        val packageName: String, val key: String, val category: String?, val callType: Int?, val hasFullScreenIntent: Boolean,
        val personName: String? = null, val title: String? = null, val peopleName: String? = null,
        /** A call of the phone app, not WhatsApp: the band shows it on another kind of page ([CallName.path]). */
        val phone: Boolean = false,
        /** The name the contacts give for a phone call's number ([PhoneCalls]). */
        val contactName: String? = null,
    )

    fun isWhatsApp(packageName: String): Boolean = packageName == "com.whatsapp" || packageName == "com.whatsapp.w4b"

    fun isPhone(packageName: String): Boolean = packageName in PHONE_APPS

    fun isIncoming(i: Input): Boolean = (i.phone || isWhatsApp(i.packageName)) && i.key.isNotEmpty() &&
        (if (i.callType != null) i.callType == CALL_TYPE_INCOMING else i.category == CATEGORY_CALL && i.hasFullScreenIntent)

    /** The caller's name: call person, then title, then the first listed person, then the contact of the number. Null when none is usable. */
    fun callerName(i: Input): String? = names(i).firstNotNullOfOrNull { it }

    /** The usable names in order of preference: person, title, people, contacts; null where there is none. */
    internal fun names(i: Input): List<String?> = listOf(i.personName, i.title, i.peopleName, i.contactName).map { raw ->
        clean(raw)?.takeUnless { name -> i.phone && PHONE_LABELS.any { it.equals(name, ignoreCase = true) } }
    }

    /** One line, no control or bidirectional-formatting characters, at most [NAME_MAX_BYTES]; null when blank or only the app's name. */
    fun clean(raw: String?): String? {
        if (raw == null) return null
        val out = StringBuilder()
        var space = false
        var i = 0
        while (i < raw.length) {
            val cp = raw.codePointAt(i)
            i += Character.charCount(cp)
            if (Character.isWhitespace(cp) || Character.isSpaceChar(cp)) { space = out.isNotEmpty(); continue }
            // Lone surrogates are dropped too. The zero-width joiner stays: emoji sequences need it.
            if (Character.isISOControl(cp) || isBidiControl(cp) || cp in 0xD800..0xDFFF) continue
            if (space) { out.append(' '); space = false }
            out.appendCodePoint(cp)
        }
        val name = out.toString()
        if (name.isEmpty() || APP_NAMES.any { it.equals(name, ignoreCase = true) }) return null
        return cap(name)
    }

    private fun isBidiControl(cp: Int) = cp == 0x061C || cp == 0x200E || cp == 0x200F || cp in 0x202A..0x202E || cp in 0x2066..0x2069

    /** At most [NAME_MAX_BYTES] of UTF-8, cut only between code points. */
    internal fun cap(name: String): String {
        var bytes = 0
        var end = 0
        while (end < name.length) {
            val cp = name.codePointAt(end)
            val n = when { cp < 0x80 -> 1; cp < 0x800 -> 2; cp < 0x10000 -> 3; else -> 4 }
            if (bytes + n > NAME_MAX_BYTES) break
            bytes += n
            end += Character.charCount(cp)
        }
        return name.substring(0, end).trimEnd()
    }
}
