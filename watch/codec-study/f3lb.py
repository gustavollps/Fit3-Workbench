"""F3LB: the library file format of the band (docs/band-storage.md, "Libraries and services"): a 64-byte header and a payload.
For a code library the payload is a relocatable image followed by its relocation list, the same two parts as an .f3x (without the icon):
the image is linked at F3X_LINK_BASE (0x40000000), the list is the delta varints of word offsets / 4 of the words that hold addresses inside the image
(the loader adds the image's real address minus the link base to each). Pure Python, standard library only (the host side of the format).
Header, little endian:  0 magic "F3LB" | 4 u16 header version (1) | 6 u16 ABI | 8 id[16] ASCII NUL padded | 24 u32 payload size | 28 u32 CRC-32 of the payload
  32 u32 image size | 36 u32 app_off (offset of the plugin's anchor struct in the image) | 40 u32 reloc list size | 44..59 zero | 60 u32 CRC-32 of bytes 0..59
Payload = image (image size bytes) + relocation list (reloc list size bytes); payload size = image size + reloc list size."""
import struct, zlib

MAGIC = b"F3LB"; HEADER_VERSION = 1; HEADER_SIZE = 64; LINK_BASE = 0x40000000
_FMT = struct.Struct("<4sHH16sIIIII16s")      # up to byte 60 (the header CRC follows)
assert _FMT.size == 60


class Error(Exception): pass


def varints(offsets):
    """word offsets (bytes, multiples of 4, ascending) -> delta varints in words (same encoding as the .f3x relocation list)"""
    out = bytearray(); prev = 0
    for o in offsets:
        if o % 4 or o < prev: raise Error("relocation offsets must be ascending multiples of 4")
        v = (o - prev) // 4; prev = o
        while True:
            b = v & 0x7f; v >>= 7
            out.append(b | (0x80 if v else 0))
            if not v: break
    return bytes(out)


def unvarints(data):
    out = []; pos = i = 0
    while i < len(data):
        v = sh = 0
        while True:
            if i >= len(data) or sh > 28: raise Error("damaged relocation list")
            b = data[i]; i += 1; v |= (b & 0x7f) << sh; sh += 7
            if not b & 0x80: break
        pos += v * 4; out.append(pos)
    return out


def pack(lib_id, abi, image, app_off, reloc_offsets, max_file=256 * 1024):
    """-> the bytes of the library file"""
    ident = lib_id.encode("ascii")
    if not 1 <= len(ident) <= 16 or not all(33 <= c < 127 for c in ident): raise Error("the id must be 1 to 16 printable ASCII characters")
    if len(image) % 4 or len(image) < 16: raise Error("the image size must be a multiple of 4 and at least 16")
    if app_off % 4 or app_off >= len(image): raise Error("app_off must be a word offset inside the image")
    rel = varints(reloc_offsets); payload = image + rel
    if any(o + 4 > len(image) for o in reloc_offsets): raise Error("a relocation points outside the image")
    if HEADER_SIZE + len(payload) > max_file: raise Error("the file would be %d bytes, over the %d byte limit" % (HEADER_SIZE + len(payload), max_file))
    head = _FMT.pack(MAGIC, HEADER_VERSION, abi, ident.ljust(16, b"\0"), len(payload), zlib.crc32(payload) & 0xffffffff, len(image), app_off, len(rel), bytes(16))
    return head + struct.pack("<I", zlib.crc32(head) & 0xffffffff) + payload


def parse(data, expect_id=None, expect_abi=None, max_file=256 * 1024):
    """-> dict(id, abi, image, app_off, relocs); raises Error unless the file is a valid F3LB (the same checks the band loader makes)"""
    if len(data) < HEADER_SIZE: raise Error("too short")
    if len(data) > max_file: raise Error("over the %d byte limit" % max_file)
    if data[:4] != MAGIC: raise Error("not an F3LB file")
    if zlib.crc32(data[:60]) & 0xffffffff != struct.unpack_from("<I", data, 60)[0]: raise Error("header CRC mismatch")
    magic, ver, abi, ident, psize, pcrc, isize, aoff, rlen, resv = _FMT.unpack_from(data)
    if ver != HEADER_VERSION: raise Error("header version %d, need %d" % (ver, HEADER_VERSION))
    if any(resv): raise Error("reserved bytes are not zero")
    if expect_abi is not None and abi != expect_abi: raise Error("ABI %d, need %d" % (abi, expect_abi))
    ident = ident.rstrip(b"\0").decode("ascii")
    if expect_id is not None and ident != expect_id: raise Error("library id %r, need %r" % (ident, expect_id))
    if psize != isize + rlen or len(data) != HEADER_SIZE + psize: raise Error("the sizes in the header do not match the file length")
    if isize % 4 or isize < 16 or aoff % 4 or aoff >= isize: raise Error("image size or app_off out of range")
    payload = data[HEADER_SIZE:]
    if zlib.crc32(payload) & 0xffffffff != pcrc: raise Error("payload CRC mismatch")
    relocs = unvarints(payload[isize:])
    if any(o + 4 > isize for o in relocs): raise Error("a relocation points outside the image")
    return dict(id=ident, abi=abi, image=payload[:isize], app_off=aoff, relocs=relocs)


if __name__ == "__main__":
    import sys
    for p in sys.argv[1:]:
        d = parse(open(p, "rb").read()); print("%s: id %s, ABI %d, image %d bytes, %d relocations, anchor at +%#x" % (p, d["id"], d["abi"], len(d["image"]), len(d["relocs"]), d["app_off"]))
