package dev.fit3.home.map

import org.w3c.dom.Element
import org.xml.sax.InputSource
import java.io.StringReader
import javax.xml.parsers.DocumentBuilderFactory

class GpxException(message: String, cause: Throwable? = null) : Exception(message, cause)

object GpxRoute {
    /** Parse GPX 1.0/1.1 text. Uses trk/trkseg/trkpt, else rte/rtept. Waypoints (wpt) are ignored. */
    fun parse(text: String): List<LatLon> {
        val doc = try {
            val f = DocumentBuilderFactory.newInstance()
            f.isNamespaceAware = false
            try { f.setFeature("http://apache.org/xml/features/disallow-doctype-decl", true) } catch (_: Exception) {}
            try { f.isExpandEntityReferences = false } catch (_: Exception) {}
            f.newDocumentBuilder().parse(InputSource(StringReader(text)))
        } catch (e: Exception) {
            throw GpxException("Not a readable GPX file: ${e.message}", e)
        }
        var pts = collect(doc.getElementsByTagName("trkpt"))
        if (pts.isEmpty()) pts = collect(doc.getElementsByTagName("rtept"))
        if (pts.isEmpty()) throw GpxException("GPX contains no track or route points")
        if (pts.size < 2) throw GpxException("GPX route has a single point; at least 2 are needed")
        return pts
    }

    private fun collect(nodes: org.w3c.dom.NodeList): List<LatLon> {
        val out = ArrayList<LatLon>(nodes.length)
        for (i in 0 until nodes.length) {
            val e = nodes.item(i) as? Element ?: continue
            val lat = e.getAttribute("lat").trim().toDoubleOrNull()
            val lon = e.getAttribute("lon").trim().toDoubleOrNull()
            if (lat == null || lon == null || lat !in -90.0..90.0 || lon !in -180.0..180.0) {
                throw GpxException("Invalid point coordinates in GPX (point ${i + 1})")
            }
            out.add(LatLon(lat, lon))
        }
        return out
    }
}
