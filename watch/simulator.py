#!/usr/bin/env python3
"""Interactive browser front end for the existing Fit3 firmware/LVGL harness.

This models a single Hub app, not a complete band. The browser sends taps to
LVGL objects; hardware and phone services remain the harness's simulations.
"""
import io
import json
import struct
import subprocess
import time
from pathlib import Path
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlsplit

from emu_harness import Harness, children, hub_virtual, make_parser, prepare
from probe_lvgl import A
from rig import Rig
from emu_heap import Heap
import fw_emu
from unicorn.arm_const import UC_ARM_REG_LR

APPS = {
    "sets_timer": "Sets timer",
    "home_controls": "Home controls",
    "level": "Level",
    "todo": "To-do",
    "map_app": "Map",
    "shortcuts": "Shortcuts",
    "photo_app": "Photo",
    "music_app": "Music",
    "whatsapp_viewer": "WhatsApp viewer",
    "space_probe": "Storage manager",
    "counter": "Counter",
    "dice": "Dice",
    "tennis": "Tennis Score",
    "mars": "Mars Production",
}
TOOLKIT_APPS = {"counter", "dice", "tennis", "mars"}

PAGE = b'''<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fit3 simulator</title><style>
body{background:#111827;color:#f3f4f6;font:16px system-ui;text-align:center;margin:2rem auto;max-width:40rem}
h1{font-size:1.4rem} p{color:#b6c1d2} img{display:block;width:min(80vw,320px);height:auto;image-rendering:pixelated;cursor:pointer;touch-action:none;user-select:none;-webkit-user-drag:none;border:8px solid #343e50;border-radius:20px;margin:1rem auto} button{background:#374151;color:white;border:0;border-radius:8px;padding:.7rem 1.4rem;font:inherit;cursor:pointer;margin:.3rem} button:disabled{opacity:.5;cursor:wait} #status{min-height:1.5em} #choices{display:flex;flex-direction:column;max-width:20rem;margin:auto}
</style><h1>Fit3 simulator</h1>
<section id="chooser"><p>Choose an app</p><div id="choices"></div></section>
<section id="viewer" hidden><p id="app"></p><img id="screen" draggable="false" width="256" height="402" alt="Interactive band screen"><button id="back">Back</button><button id="apps">All apps</button><p>Click to tap, hold for a long press, or drag to scroll and pan. Sample data is used; phone and hardware features are limited.</p></section>
<p id="status">Loading...</p><script>
const screen=document.querySelector('#screen'), status=document.querySelector('#status'), chooser=document.querySelector('#chooser'), viewer=document.querySelector('#viewer'), choices=document.querySelector('#choices');
let busy=false, active=false;
function showChooser(){active=false; viewer.hidden=true; chooser.hidden=false; status.textContent='';}
async function refresh(){ if(busy||!active)return; busy=true; try {let r=await fetch('/frame',{cache:'no-store'}); if(!r.ok)throw Error(await r.text()); let b=await r.blob(), old=screen.src; screen.src=URL.createObjectURL(b); if(old.startsWith('blob:'))URL.revokeObjectURL(old); status.textContent=''; }catch(e){status.textContent='Simulator error: '+e.message} finally{busy=false} }
async function action(path,data){while(busy)await new Promise(r=>setTimeout(r,50)); busy=true; try{let r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)}); if(!r.ok)throw Error(await r.text()); return await r.json();}catch(e){status.textContent='Simulator error: '+e.message; return null}finally{busy=false} }
async function launch(id,name){if(busy)return; status.textContent='Starting '+name+'...'; choices.querySelectorAll('button').forEach(b=>b.disabled=true); let result=await action('/launch',{app:id}); choices.querySelectorAll('button').forEach(b=>b.disabled=false); if(result){document.querySelector('#app').textContent=name; chooser.hidden=true; viewer.hidden=false; active=true; await refresh();}}
function point(e){let r=screen.getBoundingClientRect(); return {x:Math.max(0,Math.min(255,Math.floor((e.clientX-r.left-screen.clientLeft)*256/screen.clientWidth))),y:Math.max(0,Math.min(401,Math.floor((e.clientY-r.top-screen.clientTop)*402/screen.clientHeight)))};}
let down=null;
screen.addEventListener('dragstart', e=>e.preventDefault());
screen.addEventListener('contextmenu', e=>e.preventDefault());
screen.addEventListener('pointerdown', e=>{if(down || e.button!==0)return; e.preventDefault(); down={...point(e), time:performance.now(), id:e.pointerId}; screen.setPointerCapture(e.pointerId)});
screen.addEventListener('pointerup',async e=>{if(!down || down.id!==e.pointerId)return; e.preventDefault(); let end=point(e), start=down; down=null; let distance=Math.hypot(end.x-start.x,end.y-start.y), path=distance>10?'/drag':performance.now()-start.time>=500?'/long-press':'/tap'; if(await action(path,path==='/drag'?{x:start.x,y:start.y,x2:end.x,y2:end.y}:{x:start.x,y:start.y}))await refresh()});
screen.addEventListener('pointercancel',()=>{down=null});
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


class SimulatorHarness(Harness):
    def __init__(self, env, virtual, *, app):
        self.app, self.worker = app, None
        self.sem_pending = False
        super().__init__(env, virtual, writable=lambda path: path.startswith('/user/') and not path.startswith('/user/hub/'))
        if app == 'sets_timer':
            self.e.hook(0x2c2bde08, self.thread_new)
            self.e.hook(0x2c2be068, self.thread_delay)
            self.e.hook(0x2c2bd588, lambda em: 2)
            self.e.hook(0x2c2bd648, self.sem_take)
            self.e.hook(0x2c2bd848, self.sem_give)
            self.e.hook(0x2c0c4ff8, lambda em: 0)
            self.e.hook(0x2c224d90, lambda em: 0x2b)

    def install_app_heap(self):
        if self.app != 'sets_timer':
            return super().install_app_heap()
        e = self.e
        e.uc.mem_map(0x3c000000, 0x200000)
        self.app_heap = Heap('app', 0x3c000000, 0x3c200000, write=e.write, read=e.read, fill=0, align=16, on_error=self.lvgl_options['errors'])
        e.hook(0x2c0eb00c, lambda em: self.app_heap.alloc(em.arg(0)))
        e.hook(0x2c0eb018, lambda em: self.app_heap.free(em.arg(0)) or 0)

    def thread_new(self, em):
        self.worker = (em.arg(0), em.arg(1))
        return 1

    def thread_delay(self, em):
        em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return 0

    def sem_give(self, em):
        if self.sem_pending:
            return -3 & 0xffffffff
        self.sem_pending = True
        return 0

    def sem_take(self, em):
        if self.sem_pending:
            self.sem_pending = False
            return 0
        em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return -2 & 0xffffffff

    def file_close(self, em):
        handle = self.fd.get(em.arg(0))
        if handle and handle.writing:
            self.virtual[handle.path] = bytes(self.written[handle.path])
        return super().file_close(em)


class Simulator:
    def __init__(self, args, env, app):
        self.args = args
        extras = [] if app == 'home_controls' or app in TOOLKIT_APPS else [app]
        virtual = hub_virtual(args, *extras)
        if app in TOOLKIT_APPS:
            virtual['/user/hub/a01.f3x'] = (args.out / (app + '.f3x')).read_bytes()
        if app == 'shortcuts':
            for slot, name in enumerate(('todo', 'sets_timer', 'level', 'map_app', 'photo_app', 'music_app', 'whatsapp_viewer'), 2):
                virtual[f'/user/hub/a{slot:02d}.f3x'] = (Path('build/watch') / (name + '.f3x')).read_bytes()
        if app == 'map_app':
            import mapbin
            roads, route, length = mapbin.sample()
            virtual['/user/appdata/map/map.bin'] = mapbin.encode(roads, route, length, 523000000, 134000000, magic=b'MAP2')
        if app == 'music_app':
            def track(title, artist):
                header = bytearray(80)
                header[:8] = b'F3SB' + bytes([1, 0xbd, 35, 0])
                struct.pack_into('<IH', header, 8, 1, 83)
                header[16:16+len(title)] = title.encode()
                header[48:48+len(artist)] = artist.encode()
                return bytes(header) + bytes(83)
            virtual.update({'/user/appdata/music/addr.txt': b'02:00:00:00:00:01',
                            '/user/appdata/music/t000.f3sb': track('Alpha', 'Artist A'),
                            '/user/appdata/music/t001.f3sb': track('Beta', 'Artist B')})
        if app == 'todo':
            virtual['/user/appdata/todo/todo.dat'] = todo_sample()
        self.h = SimulatorHarness(env, virtual, app=app)
        h = self.h
        h.hook_screen_power()
        if app == 'whatsapp_viewer':
            notices = [(1, 11, 'com.whatsapp', 'Alex', 1700000000123), (2, 12, 'com.whatsapp', 'Family', 1700000001456)]
            def put_notice(rec, notice):
                key, seq, pkg, title, timestamp = notice
                h.e.write(rec, bytes([0x20, 1])); h.e.w32(rec + 0x118, key); h.e.w32(rec + 0x124, seq)
                h.e.write(rec + 0x1b0, struct.pack('<Q', timestamp))
                for off, value in ((0x1b8, title), (0x524, pkg)):
                    h.e.write(rec + off, value.encode() + b'\0')
            def list_notice(em):
                h.e.write(em.arg(5), bytes([len(notices)]))
                if em.arg(4) >= len(notices): return 0
                put_notice(em.arg(0), notices[em.arg(4)]); return 1
            def fetch_notice(em):
                group = [n for n in notices if n[0] == em.arg(2)]
                h.e.write(em.arg(4), bytes([len(group)]))
                if em.arg(3) < len(group): put_notice(em.arg(0), group[em.arg(3)])
                return 0
            h.e.hook(0x2c0e6ef4, lambda em: 1)
            h.e.hook(0x2c0ed1f8, fetch_notice)
            h.e.hook(0x2c0eb840, list_notice)
            h.e.hook(0x2c112f58, lambda em: 1)
        self.point = (0, 0)
        h.e.hook(0x2c279310, lambda em: h.e.write(em.arg(1), struct.pack('<ii', *self.point)) or 0)
        if app == 'music_app':
            h.e.hook(0x2c2339e8, lambda em: 0)
        if app == 'home_controls':
            h.hook_notice_transport()
        if app == 'level':
            h.hook_sensor_hub()
            h.e.w32(0x20109f08, 0x80000003)
        e = h.e
        h.boot_fonts()
        hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000)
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
        self.scroll_offsets = {}

    def pump(self):
        now = time.monotonic()
        self.h.tick += int((now - self.last_time) * 1000)
        self.last_time = now
        if self.h.worker:
            self.h.e.call(*self.h.worker, max_insns=10_000_000)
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

    def hit_test(self, x, y):
        e, h = self.h.e, self.h
        self.pump()
        self.point = (x, y)
        e.call(A['update_layout'], self.screen)
        def walk(o):
            if Rig.hidden(h, o):
                return None
            vals = [e.u32(o + 0x14 + 4 * k) for k in range(4)]
            x1, y1, x2, y2 = [v - (1 << 32) if v & 0x80000000 else v for v in vals]
            if not (x1 <= x <= x2 and y1 <= y <= y2):
                return None
            # LVGL paints later siblings on top, even if an earlier control is smaller.
            for child in reversed(children(e, o)):
                target = walk(child)
                if target:
                    return target
            return o if e.u32(o + 0x24) & 2 else None
        target = walk(self.screen)
        if h.app == 'map_app' and (target is None or target == self.screen or not Rig.alltext(h, target)):
            # Map draws its controls into a single image and handles coordinates
            # itself; the image is not always marked clickable by LVGL.
            target = children(e, self.screen)[0]
        return target

    def tap(self, x, y, long_press=False):
        target = self.hit_test(x, y)
        e = self.h.e
        if target:
            e.call(A['event_send'], target, 1, 0, max_insns=400_000_000)
            if long_press:
                e.call(A['event_send'], target, 5, 0, max_insns=400_000_000)
            e.call(A['event_send'], target, 8, 0, max_insns=400_000_000)
            e.call(A['event_send'], target, 7, 0, max_insns=400_000_000)

    def drag(self, x, y, x2, y2):
        e, h = self.h.e, self.h
        target = self.hit_test(x, y)
        if not target:
            return
        # LVGL's input driver is not emulated. Dispatch app pointer events,
        # then use the firmware's scroll function for a scrollable ancestor.
        scrollables = []
        def find(o):
            if Rig.hidden(h, o): return False
            a = [e.i32(o + 0x14 + 4*k) for k in range(4)]
            if not (a[0] <= x <= a[2] and a[1] <= y <= a[3]): return False
            if e.u32(o + 0x24) & (1 << 4): scrollables.append(o)
            for child in reversed(children(e, o)):
                if find(child): return True
            return o == target
        find(self.screen)
        if scrollables and abs(y2-y) > abs(x2-x):
            obj = scrollables[-1]
            current = self.scroll_offsets.get(obj, 0)
            bounds = [e.i32(obj + 0x14 + 4*k) for k in range(4)]
            bottom = max((e.i32(c + 0x20) for c in children(e, obj)), default=bounds[3])
            limit = max(0, current + bottom - bounds[3])
            offset = max(0, min(limit, current + y-y2))
            e.call(0x2c27be64, obj, offset, 0, max_insns=200_000_000)
            self.scroll_offsets[obj] = offset
        else:
            self.point = (x, y)
            e.call(A['event_send'], target, 1, 0, max_insns=400_000_000)
            self.point = (x2, y2)
            e.call(A['event_send'], target, 2, 0, max_insns=400_000_000)
            e.call(A['event_send'], target, 8, 0, max_insns=400_000_000)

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
    env = prepare(args, kind='project-hub')
    for app in sorted(TOOLKIT_APPS):
        subprocess.run(['python3', '-I', 'watch/f3x_builder.py', str(args.toolkit / 'src/watch/apps' / (app + '.c')),
                        str(args.out / (app + '.f3x'))], check=True)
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
                elif self.path in ('/tap', '/long-press'):
                    x, y = int(data['x']), int(data['y'])
                    if not (0 <= x < 256 and 0 <= y < 402): raise ValueError('Tap outside screen')
                    sim.tap(x, y, long_press=self.path == '/long-press')
                elif self.path == '/drag':
                    coords = [int(data[k]) for k in ('x', 'y', 'x2', 'y2')]
                    if not all(0 <= v < limit for v, limit in zip(coords, (256, 402, 256, 402))): raise ValueError('Drag outside screen')
                    sim.drag(*coords)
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
