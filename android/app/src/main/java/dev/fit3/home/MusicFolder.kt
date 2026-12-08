package dev.fit3.home

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.OpenableColumns

/** What the Add MP3 picker hands to the import queue: a document and the name to show for it. */
internal object MusicFolder {
    private const val MAX_DEPTH = 8

    fun isMp3(name: String, mime: String?) = name.endsWith(".mp3", ignoreCase = true) || mime == "audio/mpeg"

    /** Every MP3 under the chosen folder, subfolders included, sorted by file name. Blocking: run off the UI thread. */
    fun mp3s(context: Context, tree: Uri): List<Pair<Uri, String>> {
        val out = ArrayList<Pair<Uri, String>>()
        fun walk(docId: String, depth: Int) {
            val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId)
            val dirs = ArrayList<String>()
            context.contentResolver.query(children, arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE), null, null, null)?.use { c ->
                while (c.moveToNext()) {
                    val id = c.getString(0); val name = c.getString(1) ?: continue; val mime = c.getString(2)
                    if (mime == DocumentsContract.Document.MIME_TYPE_DIR) dirs += id
                    else if (isMp3(name, mime)) out += DocumentsContract.buildDocumentUriUsingTree(tree, id) to name
                }
            }
            if (depth < MAX_DEPTH) dirs.forEach { walk(it, depth + 1) }
        }
        walk(DocumentsContract.getTreeDocumentId(tree), 0)
        return out.sortedBy { it.second.lowercase() }
    }

    fun displayName(context: Context, uri: Uri): String =
        runCatching { context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null } }.getOrNull()
            ?: uri.lastPathSegment ?: "track"
}
