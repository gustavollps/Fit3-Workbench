package dev.fit3.home

import android.Manifest
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.provider.ContactsContract
import android.telephony.TelephonyManager

/**
 * Normal phone calls for the caller name: Android's call-state broadcast gives the number, the contacts give the name. Samsung's call notification
 * cannot be used: it draws the name in its own layout, outside the fields a listener can read (docs/android.md "Caller name").
 * Number and name stay in memory: never logged or stored.
 */
object PhoneCalls {
    /** The state permission delivers the broadcast, the call log one adds the number to it, contacts turn it into a name. */
    val PERMISSIONS = listOf(Manifest.permission.READ_PHONE_STATE, Manifest.permission.READ_CALL_LOG, Manifest.permission.READ_CONTACTS)
    /** The one phone call the broadcast describes, as a key beside the notification keys. */
    const val KEY = "phone-state"

    sealed class Event {
        data class Ringing(val number: String) : Event()
        object Ended : Event()
        object Ignore : Event()
    }

    /**
     * Pure. Ringing without a number is ignored: Android sends every state twice, once without it, and a hidden number or an app's own call has none.
     * Answered counts as ended: the band's ringing page is gone.
     */
    fun event(state: String?, number: String?): Event = when (state) {
        "RINGING" -> if (number != null && number.any { it.isDigit() } && number.none { it.isLetter() || it == '@' }) Event.Ringing(number) else Event.Ignore
        "OFFHOOK", "IDLE" -> Event.Ended
        else -> Event.Ignore
    }

    /** The call as the shared rules see it; [name] null for a number that is not in the contacts (the band then keeps showing the number). */
    fun input(name: String?) = WhatsAppCallSelection.Input("android", KEY, "call", 1, false, phone = true, contactName = name)

    fun wanted(context: Context) = CallNameLink.enabled(context) || CallNotice.enabled(context)
    fun allowed(context: Context) = PERMISSIONS.all { context.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    fun handle(context: Context, event: Event) {
        when (event) {
            Event.Ignore -> return
            Event.Ended -> { CallCapture.shared.ended(KEY); CallNameLink.onRemoved(context, KEY); CallNotice.onRemoved(context, KEY) }
            is Event.Ringing -> {
                val call = input(contactName(context, event.number))
                CallCapture.shared.seen(call, System.currentTimeMillis())
                CallNameLink.onSource(context, KEY, call)     // first: the band's call page is waiting
                CallNotice.onSource(context, KEY, call)
            }
        }
    }

    /** Digits compared from the end when the exact lookup finds nothing. The phone app's own lookup of the test call carried an 8 too (docs/android.md). */
    internal const val TAIL = 8

    /**
     * Pure. The one name among [contacts] (number to name) whose number ends like [number]: at least [TAIL] equal digits, the longest match wins.
     * Null when different names match equally well: no name is better than a wrong one.
     */
    fun byLastDigits(number: String, contacts: List<Pair<String?, String?>>): String? {
        val digits = number.filter { it in '0'..'9' }
        val scored = contacts.mapNotNull { (n, name) ->
            val same = n.orEmpty().filter { it in '0'..'9' }.commonSuffixWith(digits).length
            if (same >= TAIL && !name.isNullOrBlank()) same to name else null
        }
        val best = scored.maxOfOrNull { it.first } ?: return null
        return scored.filter { it.first == best }.map { it.second }.distinct().singleOrNull()
    }

    /** Android's lookup first; it misses a contact saved with another prefix (country, trunk 0, area code) than the network sends, so then the last digits. */
    private fun contactName(context: Context, number: String): String? {
        var how = "none"
        val name = runCatching {
            exact(context, number)?.also { how = "exact" } ?: byLastDigits(number, endingLike(context, number))?.also { how = "last digits" }
        }.onFailure { how = "failed (${it.javaClass.simpleName})" }.getOrNull()
        android.util.Log.i("CallName", "phone call ringing, contact match: $how")     // never the number or the name
        return name
    }

    private fun exact(context: Context, number: String): String? =
        context.contentResolver.query(Uri.withAppendedPath(ContactsContract.PhoneLookup.CONTENT_FILTER_URI, Uri.encode(number)),
            arrayOf(ContactsContract.PhoneLookup.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null }

    /** Saved numbers whose last digits are those of [number], whatever separators they were typed with. */
    private fun endingLike(context: Context, number: String): List<Pair<String?, String?>> {
        val tail = number.filter { it in '0'..'9' }.takeLast(TAIL)
        if (tail.length < TAIL) return emptyList()
        val phone = ContactsContract.CommonDataKinds.Phone.CONTENT_URI
        val columns = arrayOf(ContactsContract.CommonDataKinds.Phone.NUMBER, ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME)
        val found = ArrayList<Pair<String?, String?>>()
        context.contentResolver.query(phone, columns, "${columns[0]} LIKE ?", arrayOf(tail.toList().joinToString("%", "%")), null)
            ?.use { while (it.moveToNext()) found += it.getString(0) to it.getString(1) }
        return found
    }
}

class PhoneCallReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != TelephonyManager.ACTION_PHONE_STATE_CHANGED || !PhoneCalls.wanted(context) || !PhoneCalls.allowed(context)) return
        @Suppress("DEPRECATION")
        val event = PhoneCalls.event(intent.getStringExtra(TelephonyManager.EXTRA_STATE), intent.getStringExtra(TelephonyManager.EXTRA_INCOMING_NUMBER))
        if (event == PhoneCalls.Event.Ignore) return
        val app = context.applicationContext
        val pending = goAsync()
        // One thread, in order: a slow contacts lookup must not put a call back after its end.
        worker.execute { try { runCatching { PhoneCalls.handle(app, event) } } finally { pending.finish() } }
    }
    private companion object { val worker = java.util.concurrent.Executors.newSingleThreadExecutor { Thread(it, "phone-call").apply { isDaemon = true } } }
}
