#!/usr/bin/env python3
"""Render an approximation from the emulator's live LVGL objects, not its framebuffer.

RGB565 styles and indexed image data come from emulated RAM. The substitute font
and fit-to-width labels are presentation choices, not a hardware screenshot.
"""
from PIL import Image, ImageDraw, ImageFont

FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'

def rgb565(n):
    return ((n >> 11 & 31) * 255 // 31, (n >> 5 & 63) * 255 // 63, (n & 31) * 255 // 31)

def save_preview(s, root, path, children, classes):
    e = s.e
    frame = Image.new('RGBA', (256, 402), (0, 0, 0, 255))
    def prop(obj, n): return e.call(0x2c27a5ec, obj, 0, n)
    def render(obj, clip):
        if e.u32(obj + 0x24) & 1: return
        coords = tuple(e.i32(obj + 0x14 + i * 4) for i in range(4))
        x1, y1, x2, y2 = coords
        c = (max(clip[0], x1), max(clip[1], y1), min(clip[2], x2), min(clip[3], y2))
        if c[0] > c[2] or c[1] > c[3]: return
        overlay = Image.new('RGBA', frame.size)
        draw = ImageDraw.Draw(overlay)
        opacity, radius = prop(obj, 33), prop(obj, 11)
        if opacity:
            draw.rounded_rectangle(coords, radius=max(0, min(radius, (x2-x1+1)//2, (y2-y1+1)//2)), fill=(*rgb565(prop(obj, 32)), min(opacity,255)))
        kind = e.u32(obj)
        if kind == classes['label_class']:
            value = e.cstr(e.call(classes['label_get_text'], obj), 4096).encode('latin1').decode('utf-8', 'replace')
            if value:
                font_ptr = prop(obj, 87)
                line_height = e.u16(font_ptr + 8)
                size = max(8, min(line_height, 40))
                font = ImageFont.truetype(FONT, size)
                width = x2-x1+1
                while size > 8 and draw.textlength(value, font=font) > width:
                    size -= 1
                    font = ImageFont.truetype(FONT, size)
                alignment = prop(obj, 91)
                tw = draw.textlength(value, font=font)
                x = x1 + ((width-tw)/2 if alignment == 2 else width-tw if alignment == 3 else 0)
                bbox = draw.textbbox((0, 0), value, font=font)
                y = y1 + ((y2-y1+1)-(bbox[3]-bbox[1]))/2 - bbox[1]
                draw.text((x,y), value, font=font, fill=(*rgb565(prop(obj,85)),255))
        elif kind == classes['img_class']:
            desc = e.u32(obj + 0x2c)
            header, size, data = e.u32(desc), e.u32(desc+4), e.u32(desc+8)
            w, h, cf = (header >> 10) & 0x7ff, (header >> 21) & 0x7ff, header & 31
            if cf != 9 or size < 64 + (w*h+1)//2:
                raise ValueError(f'Unsupported image descriptor {cf}, {w}x{h}, {size}')
            raw = e.read(data, size)
            palette = [tuple(raw[i+2:i+3] + raw[i+1:i+2] + raw[i:i+1] + raw[i+3:i+4]) for i in range(0,64,4)]
            icon = Image.new('RGBA',(w,h)); pixels = icon.load()
            for y in range(h):
                for x in range(w):
                    b = raw[64 + (y*w+x)//2]
                    pixels[x,y] = palette[(b >> 4) if (y*w+x)%2 == 0 else (b & 15)]
            overlay.alpha_composite(icon, (x1,y1))
        mask = Image.new('L', frame.size)
        ImageDraw.Draw(mask).rectangle(c, fill=255)
        overlay.putalpha(Image.composite(overlay.getchannel('A'), Image.new('L', frame.size), mask))
        frame.alpha_composite(overlay)
        for child in children(e, obj): render(child, c)
    render(root, (0,0,255,401))
    frame.convert('RGB').save(path)
