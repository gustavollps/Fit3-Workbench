#!/usr/bin/env python3
"""Interactive browser front end for the existing Fit3 firmware/LVGL harness.

This models a single Hub app, not a complete band. The browser sends taps to
LVGL objects; hardware and phone services remain the harness's simulations.
"""
import io
import json
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlsplit

from emu_harness import Harness, children, hub_virtual, make_parser, prepare
from probe_lvgl import A
from rig import Rig

APPS = {
    "sets_timer": "Sets timer",
    "home_controls": "Home controls",
    "level": "Level",
    "todo": "To-do",
}

PAGE = b'''<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fit3 simulator</title><style>
body{background:#111827;color:#f3f4f6;font:16px system-ui;text-align:center;margin:2rem auto;max-width:40rem}
h1{font-size:1.4rem} p{color:#b6c1d2} img{display:block;width:min(80vw,320px);height:auto;image-rendering:pixelated;cursor:pointer;touch-action:manipulation;border:8px solid #343e50;border-radius:20px;margin:1rem auto} button{background:#374151;color:white;border:0;border-radius:8px;padding:.7rem 1.4rem;font:inherit;cursor:pointer;margin:.3rem} button:disabled{opacity:.5;cursor:wait} #status{min-height:1.5em} #choices{display:flex;flex-direction:column;max-width:20rem;margin:auto}
</style><h1>Fit3 simulator</h1>
<section id="chooser"><p>Choose an app</p><div id="choices"></div></section>
<section id="viewer" hidden><p id="app"></p><img id="screen" width="256" height="402" alt="Interactive band screen"><button id="back">Back</button><button id="apps">All apps</button><p>Click the band screen to tap. Phone and hardware features are limited.</p></section>
<p id="status">Loading...</p><script>
const screen=document.querySelector('#screen'), status=document.querySelector('#status'), chooser=document.querySelector('#chooser'), viewer=document.querySelector('#viewer'), choices=document.querySelector('#choices');
let busy=false, active=false;
function showChooser(){active=false; viewer.hidden=true; chooser.hidden=false; status.textContent='';}
async function refresh(){ if(busy||!active)return; busy=true; try {let r=await fetch('/frame',{cache:'no-store'}); if(!r.ok)throw Error(await r.text()); let b=await r.blob(), old=screen.src; screen.src=URL.createObjectURL(b); if(old.startsWith('blob:'))URL.revokeObjectURL(old); status.textContent=''; }catch(e){status.textContent='Simulator error: '+e.message} finally{busy=false} }
async function action(path,data){while(busy)await new Promise(r=>setTimeout(r,50)); busy=true; try{let r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)}); if(!r.ok)throw Error(await r.text()); return await r.json();}catch(e){status.textContent='Simulator error: '+e.message; return null}finally{busy=false} }
async function launch(id,name){if(busy)return; status.textContent='Starting '+name+'...'; choices.querySelectorAll('button').forEach(b=>b.disabled=true); let result=await action('/launch',{app:id}); choices.querySelectorAll('button').forEach(b=>b.disabled=false); if(result){document.querySelector('#app').textContent=name; chooser.hidden=true; viewer.hidden=false; active=true; await refresh();}}
screen.addEventListener('click',async e=>{let r=screen.getBoundingClientRect(), x=e.clientX-r.left-screen.clientLeft, y=e.clientY-r.top-screen.clientTop; if(x<0 || y<0 || x>=screen.clientWidth || y>=screen.clientHeight)return; if(await action('/tap',{x:Math.floor(x*256/screen.clientWidth),y:Math.floor(y*402/screen.clientHeight)}))await refresh()});
document.querySelector('#back').onclick=async()=>{let result=await action('/back',{}); if(result?.exited)showChooser(); else if(result)await refresh()};
document.querySelector('#apps').onclick=async()=>{if(await action('/close',{}))showChooser()};
fetch('/info').then(r=>r.json()).then(i=>{for(const [id,name] of Object.entries(i.apps)){let b=document.createElement('button'); b.textContent=name; b.onclick=()=>launch(id,name); choices.append(b)} status.textContent=''; if(i.app)launch(i.app,i.apps[i.app]);}).catch(e=>status.textContent='Simulator error: '+e.message);
setInterval(refresh,1000);
</script></html>'''


def todo_sample():
    import struct
    import zlib
    lists = [("Groceries", [(0, "Milk"), (0, "Coffee"), (1, "Bread")]),
             ("Work", [(0, "Send report")])]
    body = b""
    for name, items in lists:
        n = name.encode()
        body += bytes([len(n)]) + n + bytes([len(items)])
        body += struct.pack('<HH', sum(not done for done, _ in items), sum(done for done, _ in items))
        for done, text in items:
            t = text.encode()
            body += bytes([done, len(t)]) + t
    f = b'TDO2' + struct.pack('<IBBHHH', 1, len(lists), 0, sum(len(items) for _, items in lists), 0, 0) + body
    return f + struct.pack('<I', zlib.crc32(f))


class Simulator:
    def __init__(self, args, env, app):
        self.args = args
        extras = [] if app == 'home_controls' else [app]
        virtual = hub_virtual(args, *extras)
        if app == 'todo':
            virtual['/user/todo.dat'] = todo_sample()
        self.h = Harness(env, virtual, writable=lambda path: path.startswith('/user/') and path not in virtual)
        h = self.h
        h.hook_screen_power()
        if app == 'home_controls':
            h.hook_notice_transport()
        if app == 'level':
            h.hook_sensor_hub()
            h.e.w32(0x20109f08, 0x80000003)
        e = h.e
        h.boot_fonts()
        hub = e.call(0x2c1ecc64, 0, 0)
        e.w32(0x200fbd04, hub)
        e.write(0x200fbcf7, bytes([4]))
        rows = children(e, children(e, hub)[1])
        h.children = lambda o: children(e, o)
        h.labels = lambda o: Rig.labels(h, o)
        h.text = lambda o: Rig.text(h, o)
        names = [Rig.alltext(h, row) for row in rows]
        row = rows[names.index([APPS[app]])]
        e.call(A['event_send'], row, 1, 0)
        e.call(A['event_send'], row, 7, 0)
        if not h.opens or h.opens[-1][:2] != (2, 0x10):
            raise RuntimeError('Hub failed to open app')
        argument = h.opens[-1][2]
        record = 0x200fb4e4 + 0x10 * 0x30
        self.screen = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
        e.w32(record + 0x10, self.screen)
        e.call(e.u32(record + 0x24) & ~1, 0, 0, 0, max_insns=400_000_000)
        h.show(self.screen)
        self.last_time = time.monotonic()

    def pump(self):
        now = time.monotonic()
        self.h.tick += int((now - self.last_time) * 1000)
        self.last_time = now
        self.h.e.call(0x2c28a46c, max_insns=4_000_000_000)

    def frame(self):
        self.pump()
        self.h.e.call(0x2c2782a8, self.screen)
        self.h.e.call(0x2c28a46c, max_insns=4_000_000_000)
        # Screen.png returns a Pillow image after producing the framebuffer.
        image = self.h.png(str(self.args.out / 'simulator-frame.png'), scale=1)
        out = io.BytesIO()
        image.save(out, format='PNG')
        return out.getvalue()

    def tap(self, x, y):
        e, h = self.h.e, self.h
        self.pump()
        e.call(A['update_layout'], self.screen)
        candidates = []
        def walk(o):
            if Rig.hidden(h, o):
                return
            vals = [e.u32(o + 0x14 + 4 * k) for k in range(4)]
            x1, y1, x2, y2 = [v - (1 << 32) if v & 0x80000000 else v for v in vals]
            if not (x1 <= x <= x2 and y1 <= y <= y2):
                return
            cs = children(e, o)
            # Controls in these apps are boxes with labels/icons as children.
            # Choose the smallest such box, avoiding labels themselves.
            if cs and Rig.alltext(h, o):
                candidates.append(((x2-x1+1)*(y2-y1+1), o))
            for c in reversed(cs):
                walk(c)
        walk(self.screen)
        if candidates:
            target = min(candidates)[1]
            e.call(A['event_send'], target, 1, 0, max_insns=400_000_000)
            e.call(A['event_send'], target, 7, 0, max_insns=400_000_000)

    def back(self):
        self.pump()
        count = len(self.h.opens)
        self.h.e.call(A['event_send'], self.screen, 12, 0, max_insns=400_000_000)
        return any(event[0] == 3 for event in self.h.opens[count:])


def main():
    parser = make_parser(__doc__)
    parser.add_argument('--app', choices=APPS, help='open an app immediately instead of the chooser')
    parser.add_argument('--host', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=8765)
    args = parser.parse_args()
    args.out = args.out.resolve()
    env = prepare(args)
    sim = None

    class Handler(BaseHTTPRequestHandler):
        def send(self, status, body, content_type):
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Cache-Control', 'no-store')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            try:
                path = urlsplit(self.path).path
                if path == '/': self.send(200, PAGE, 'text/html; charset=utf-8')
                elif path == '/frame' and sim is not None: self.send(200, sim.frame(), 'image/png')
                elif path == '/info': self.send(200, json.dumps({'apps': APPS, 'app': args.app}).encode(), 'application/json')
                else: self.send(404, b'Not found', 'text/plain')
            except Exception as exc:
                self.send(500, str(exc).encode(), 'text/plain; charset=utf-8')

        def do_POST(self):
            nonlocal sim
            try:
                # Browsers must use same-origin JSON, so another site cannot
                # silently operate a simulator listening on the local PC.
                host = self.headers.get('Host', '')
                hostname = host.rsplit(':', 1)[0].strip('[]').lower()
                if hostname not in ('localhost', '127.0.0.1', '::1'):
                    self.send(403, b'Local access only', 'text/plain'); return
                origin = self.headers.get('Origin')
                if origin and origin != 'http://' + host:
                    self.send(403, b'Origin rejected', 'text/plain'); return
                if self.headers.get_content_type() != 'application/json':
                    self.send(415, b'JSON required', 'text/plain'); return
                size = int(self.headers.get('Content-Length', '0'))
                if size > 1024: raise ValueError('Request too large')
                data = json.loads(self.rfile.read(size) or b'{}')
                result = {}
                if self.path == '/launch':
                    app = data.get('app')
                    if app not in APPS: raise ValueError('Unknown app')
                    sim = None
                    sim = Simulator(args, env, app)
                elif self.path == '/close':
                    sim = None
                elif sim is None:
                    self.send(409, b'Choose an app first', 'text/plain'); return
                elif self.path == '/tap':
                    x, y = int(data['x']), int(data['y'])
                    if not (0 <= x < 256 and 0 <= y < 402): raise ValueError('Tap outside screen')
                    sim.tap(x, y)
                elif self.path == '/back':
                    result['exited'] = sim.back()
                    if result['exited']: sim = None
                else:
                    self.send(404, b'Not found', 'text/plain'); return
                self.send(200, json.dumps(result).encode(), 'application/json')
            except Exception as exc:
                self.send(500, str(exc).encode(), 'text/plain; charset=utf-8')

    server = HTTPServer((args.host, args.port), Handler)
    print(f'Simulator ready at http://{args.host}:{args.port}/', flush=True)
    try: server.serve_forever()
    except KeyboardInterrupt: pass
    finally: server.server_close()


if __name__ == '__main__':
    main()
