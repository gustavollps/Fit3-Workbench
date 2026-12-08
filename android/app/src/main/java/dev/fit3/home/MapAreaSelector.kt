package dev.fit3.home

import android.app.Activity
import android.app.AlertDialog
import android.location.Geocoder
import android.os.Build
import android.view.ViewGroup
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.LinearLayout
import android.widget.EditText
import android.widget.Button
import android.widget.TextView
import dev.fit3.home.map.LatLon
import dev.fit3.home.map.MapBounds
import org.json.JSONArray
import java.util.Locale

/** A small online map for choosing two opposite corners. Only visible tiles are requested. */
object MapAreaSelector {
    fun show(act: Activity, initial: LatLon?, selected: (MapBounds) -> Unit) {
        val d = act.resources.displayMetrics.density
        fun dp(n: Int) = (n * d + .5f).toInt()
        val panel = LinearLayout(act).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(12), dp(8), dp(12), 0) }
        val search = EditText(act).apply { hint = "Search for a place"; isSingleLine = true }
        val find = Button(act).apply { text = "Find" }
        val row = LinearLayout(act).apply { addView(search, LinearLayout.LayoutParams(0, -2, 1f)); addView(find) }
        val hint = TextView(act).apply { text = "Move or search for a place, then tap two opposite corners. Tap again to start over." }
        val map = WebView(act).apply {
            settings.javaScriptEnabled = true
            settings.allowFileAccess = false; settings.allowContentAccess = false
            settings.cacheMode = WebSettings.LOAD_DEFAULT
            settings.userAgentString = settings.userAgentString + " Fit3HomeControl/1.0"
            webViewClient = object : WebViewClient() {
                @Suppress("DEPRECATION") override fun shouldOverrideUrlLoading(view: WebView?, url: String?) = true
            }
        }
        panel.addView(row); panel.addView(hint)
        panel.addView(map, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(360)))
        val attribution = TextView(act).apply { text = "© OpenStreetMap contributors · openstreetmap.org/copyright"; textSize = 11f }
        panel.addView(attribution)
        val dialog = AlertDialog.Builder(act).setTitle("Select map area").setView(panel).setNegativeButton("Cancel", null).setPositiveButton("Download", null).create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                map.evaluateJavascript("JSON.stringify(selection())") { answer ->
                    try {
                        val decoded = org.json.JSONTokener(answer).nextValue() as String
                        val a = JSONArray(decoded)
                        if (a.length() != 4) throw IllegalArgumentException()
                        selected(MapBounds(a.getDouble(0), a.getDouble(1), a.getDouble(2), a.getDouble(3)))
                        dialog.dismiss()
                    } catch (e: Exception) { hint.text = e.message?.takeIf { it.isNotBlank() } ?: "Tap two opposite corners first." }
                }
            }
        }
        find.setOnClickListener {
            val query = search.text.toString().trim()
            if (query.isNotEmpty()) {
                hint.text = "Searching…"
                Thread {
                    @Suppress("DEPRECATION")
                    val result = runCatching { Geocoder(act, Locale.getDefault()).getFromLocationName(query, 1)?.firstOrNull() }.getOrNull()
                    act.runOnUiThread {
                        if (!dialog.isShowing) return@runOnUiThread
                        if (result == null) hint.text = "Place not found. Try a different name or move the map."
                        else { map.evaluateJavascript("go(${result.latitude},${result.longitude})", null); hint.text = "Tap two opposite corners. Tap again to start over." }
                    }
                }.start()
            }
        }
        dialog.setOnDismissListener { map.destroy() }
        val lat = initial?.lat ?: 0.0; val lon = initial?.lon ?: 0.0
        map.loadDataWithBaseURL("https://localhost/", html(lat, lon, if (initial == null) 2 else 13), "text/html", "UTF-8", null)
        dialog.show()
    }

    private fun html(lat: Double, lon: Double, zoom: Int) = """
<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no"><style>
html,body,#map{margin:0;width:100%;height:100%;overflow:hidden;touch-action:none;background:#ddd} #map{position:relative}.tile{position:absolute;width:256px;height:256px}.sel{position:absolute;border:2px solid #f60;background:#ff660033;pointer-events:none}.corner{position:absolute;width:12px;height:12px;background:#f60;border-radius:50%;pointer-events:none}.buttons{position:absolute;right:8px;top:8px;display:flex;flex-direction:column;gap:5px}.buttons button{width:40px;height:40px;font-size:24px;background:white;border:1px solid #555}
</style></head><body><div id="map"><div id="tiles"></div><div id="selection"></div><div class="buttons"><button onclick="change(1)">+</button><button onclick="change(-1)">−</button></div></div><script>
let z=$zoom, lat=$lat, lon=$lon, corners=[], down=null, moved=false, images={};
const root=document.getElementById('map'), tiles=document.getElementById('tiles'), selectionDiv=document.getElementById('selection');
function world(){return 256*Math.pow(2,z)}
function project(a,b){let n=world(), s=Math.sin(Math.max(-85.0511,Math.min(85.0511,a))*Math.PI/180);return [(b+180)/360*n,(0.5-Math.log((1+s)/(1-s))/(4*Math.PI))*n]}
function inverse(x,y){let n=world();return [180/Math.PI*Math.atan(Math.sinh(Math.PI*(1-2*y/n))),x/n*360-180]}
function screen(a,b){let p=project(a,b),c=project(lat,lon);return [p[0]-c[0]+root.clientWidth/2,p[1]-c[1]+root.clientHeight/2]}
function redraw(){let w=root.clientWidth,h=root.clientHeight,c=project(lat,lon),left=c[0]-w/2,top=c[1]-h/2, n=Math.pow(2,z), visible={};
 for(let y=Math.floor(top/256);y<=Math.floor((top+h)/256);y++) for(let x=Math.floor(left/256);x<=Math.floor((left+w)/256);x++){if(y<0||y>=n||x<0||x>=n)continue;let key=z+'/'+x+'/'+y, im=images[key];visible[key]=true;if(!im){im=document.createElement('img');im.className='tile';im.src='https://tile.openstreetmap.org/'+key+'.png';tiles.appendChild(im);images[key]=im} im.style.left=(x*256-left)+'px';im.style.top=(y*256-top)+'px'} for(let key in images)if(!visible[key]){images[key].remove();delete images[key]}
 selectionDiv.innerHTML=''; let p=corners.map(q=>screen(q[0],q[1])); if(p.length===2){let r=document.createElement('div');r.className='sel';r.style.left=Math.min(p[0][0],p[1][0])+'px';r.style.top=Math.min(p[0][1],p[1][1])+'px';r.style.width=Math.abs(p[0][0]-p[1][0])+'px';r.style.height=Math.abs(p[0][1]-p[1][1])+'px';selectionDiv.appendChild(r)} for(let a of p){let m=document.createElement('div');m.className='corner';m.style.left=(a[0]-6)+'px';m.style.top=(a[1]-6)+'px';selectionDiv.appendChild(m)}}
function change(delta){z=Math.max(2,Math.min(18,z+delta));redraw()} function go(a,b){lat=a;lon=b;z=13;corners=[];redraw()}
function selection(){if(corners.length!==2)return [];return [Math.min(corners[0][0],corners[1][0]),Math.min(corners[0][1],corners[1][1]),Math.max(corners[0][0],corners[1][0]),Math.max(corners[0][1],corners[1][1])]}
root.addEventListener('pointerdown',e=>{if(e.target.tagName==='BUTTON')return;down=[e.clientX,e.clientY,...project(lat,lon)];moved=false;root.setPointerCapture(e.pointerId)});
root.addEventListener('pointermove',e=>{if(!down)return;let dx=e.clientX-down[0],dy=e.clientY-down[1];if(Math.abs(dx)+Math.abs(dy)>5)moved=true;if(moved){let p=inverse(down[2]-dx,down[3]-dy);lat=Math.max(-85,Math.min(85,p[0]));lon=Math.max(-180,Math.min(180,p[1]));redraw()}});
root.addEventListener('pointerup',e=>{if(!down)return;if(!moved){let c=project(lat,lon),p=inverse(c[0]+e.clientX-root.clientWidth/2,c[1]+e.clientY-root.clientHeight/2);if(corners.length===2)corners=[];corners.push(p);redraw()}down=null});window.addEventListener('resize',redraw);redraw();
</script></body></html>
"""
}
