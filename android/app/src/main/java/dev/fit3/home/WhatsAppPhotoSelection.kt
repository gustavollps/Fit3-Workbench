package dev.fit3.home

/** Selection is deliberately independent of file dates: an image must belong to an active message. */
internal object WhatsAppPhotoSelection {
    data class Candidate<T>(val packageName: String, val summary: Boolean, val mime: String?, val isContentUri: Boolean, val time: Long, val uri: T?, val notificationKey: String? = null, val titles: List<String> = emptyList(), val text: String? = null)
    private fun <T> valid(it: Candidate<T>) =
        (it.packageName in setOf("com.whatsapp", "com.whatsapp.w4b")) && !it.summary && it.mime?.startsWith("image/") == true && it.isContentUri && it.uri != null
    fun <T> latest(candidates: Sequence<Candidate<T>>): T? = candidates
        .filter { valid(it) }
        .maxByOrNull { it.time }?.uri

    // An album can contain multiple entries at the same time in one notification. MessagingStyle
    // entries are ordered, so the last valid image is the latest in that notification. Never
    // merge entries from different notifications (or entries without a notification identity).
    private fun <T> sameNotificationLatest(entries: List<Candidate<T>>): T? {
        if (entries.size == 1) return entries.single().takeIf { valid(it) }?.uri
        val key = entries.firstOrNull()?.notificationKey?.takeIf { it.isNotEmpty() } ?: return null
        if (entries.any { it.notificationKey != key || !valid(it) }) return null
        return entries.last().uri
    }

    /** Timestamp alone is a heuristic, not a globally unique message ID. */
    fun <T> uniqueAtTime(candidates: Sequence<Candidate<T>>, messageTime: Long): T? {
        if (messageTime <= 0L) return null
        val only = candidates.filter { it.packageName in setOf("com.whatsapp", "com.whatsapp.w4b") && !it.summary && it.time == messageTime }
            .toList()
        return sameNotificationLatest(only)
    }

    /** FNV-1a of the original UTF-8 field, matching the band's bounded raw record. */
    fun fingerprint(value: String): Long {
        var hash = 2166136261L
        for (b in value.toByteArray(Charsets.UTF_8)) hash = ((hash xor (b.toInt() and 255).toLong()) * 16777619L) and 0xffffffffL
        return hash
    }

    /** Hash at most 40 Unicode code points of a caption, matching the band record. */
    fun textFingerprint(value: String): Long {
        val end = value.offsetByCodePoints(0, minOf(40, value.codePointCount(0, value.length)))
        return fingerprint(value.substring(0, end))
    }

    /** Prefer corroborating fields when they distinguish candidates. A unique timestamp retains the established behavior. */
    fun <T> atTimeWithHints(candidates: Sequence<Candidate<T>>, time: Long, titleHash: Long, textHash: Long): T? {
        if (time <= 0) return null
        val same = candidates.filter { it.packageName in setOf("com.whatsapp", "com.whatsapp.w4b") && !it.summary && it.time == time }.toList()
        if (same.size == 1) return sameNotificationLatest(same)
        if (same.isEmpty()) return null
        if (same.first().notificationKey != null && same.all { it.notificationKey == same.first().notificationKey })
            return sameNotificationLatest(same)
        // A title or caption can be transformed by the watch bridge. Use matches only as hints,
        // and do not choose arbitrarily if the best score is tied.
        fun score(c: Candidate<T>): Int = (if (c.titles.any { fingerprint(it) == titleHash }) 1 else 0) +
            (if (c.text?.let { textFingerprint(it) == textHash } == true) 1 else 0)
        val max = same.maxOf { score(it) }
        if (max == 0) return null
        return sameNotificationLatest(same.filter { score(it) == max })
    }

    /** Require both Android's notification key and message timestamp; never guess on ambiguity. */
    fun <T> exact(candidates: Sequence<Candidate<T>>, notificationKey: String, messageTime: Long): T? {
        if (notificationKey.isEmpty()) return null
        val matches = candidates.filter { valid(it) && it.notificationKey == notificationKey && it.time == messageTime }
            .mapNotNull { it.uri }.distinct().take(2).toList()
        return matches.singleOrNull()
    }
}
