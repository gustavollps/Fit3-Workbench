package dev.fit3.home

import dev.fit3.home.map.*

/** The route the band now shows for a map (by CRC): the position feed reports progress along it from then on. [version] changes with every route. */
class FoundRoute(val mapCrc: Long, val route: List<LatLon>, val version: Long)

/** The map a request names, as the phone knows it (from the map library, by CRC). */
class KnownMap(val origin: LatLon, val route: List<LatLon>?, val scaleM: Int = 1)

/** Writes the overlay on the band and returns what the band holds afterwards (a read-back); throws when the link or the write fails. */
fun interface OverlayStore { fun writeAndRead(bytes: ByteArray): ByteArray? }

/**
 * Turns an admitted request into an outcome, in this order (each failure is its own code and leaves the band's overlay untouched):
 * expired (older than 15 s) > map unknown (the CRC is not a map the phone holds) > no start (no fresh fix, no route start) > routing (the routers in
 * order: only a service failure falls through to the next, "no route" is final; the last failure's class is reported) > overlay too far/long or empty >
 * overlay write failed > read-back differs > OK. Pure: every dependency is injected.
 */
class RouteFinder(
    private val findMap: (Long) -> KnownMap?,
    private val start: () -> LatLon?,
    private val routers: List<(LatLon, LatLon, TravelMode) -> List<LatLon>>,
    private val store: OverlayStore,
    private val fresh: () -> Boolean,
    private val onFound: (Long, List<LatLon>) -> Unit = { _, _ -> },
) {
    fun run(req: RouteRequest, seq: Int): RouteOutcome {
        if (!fresh()) return RouteOutcome.EXPIRED
        val map = findMap(req.mapCrc) ?: return RouteOutcome.UNKNOWN_MAP
        val from = start() ?: map.route?.firstOrNull() ?: return RouteOutcome.NO_START
        val units = MapUnits(map.origin, map.scaleM)
        val to = units.toLatLon(req.x, req.y)
        var failure = RouteOutcome.BAD_ANSWER
        var line: List<LatLon>? = null
        for (router in routers) {
            if (!fresh()) return RouteOutcome.EXPIRED
            try { line = router(from, to, req.mode); break }
            catch (e: RouteException) {
                failure = when (e.kind) {
                    RouteException.Kind.NO_ROUTE -> return RouteOutcome.NO_ROUTE
                    RouteException.Kind.NET -> RouteOutcome.NET
                    RouteException.Kind.REFUSED -> RouteOutcome.REFUSED
                    RouteException.Kind.BAD_ANSWER -> RouteOutcome.BAD_ANSWER
                }
            } catch (e: Exception) { failure = RouteOutcome.BAD_ANSWER }
        }
        if (line == null) return failure
        val built = RouteOverlay.build(units, line, req.mapCrc, seq)
        val ok = when (built) {
            RouteOverlay.Built.Empty -> return RouteOutcome.NO_ROUTE
            RouteOverlay.Built.TooFar -> return RouteOutcome.TOO_FAR
            is RouteOverlay.Built.Ok -> built
        }
        val back = try { store.writeAndRead(ok.bytes) } catch (e: Exception) { return RouteOutcome.WRITE_FAIL }
        if (back == null || !back.contentEquals(ok.bytes)) return RouteOutcome.VERIFY_FAIL
        onFound(req.mapCrc, line)
        return RouteOutcome.OK
    }
}
