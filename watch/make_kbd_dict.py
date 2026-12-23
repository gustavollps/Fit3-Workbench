#!/usr/bin/env python3
"""Build a reply keyboard dictionary, pt-BR or English (docs/kbd-dictionary.md). The binary format is owned by
watch/kbd_dict.h; this builder reads KD_MAGIC, KD_VERSION, KD_MAX_BYTES, KD_PAIRS_MAX and the layout
constants from that header so the two cannot drift.

Inputs (all in the repository): the AOSP LatinIME word list of the language (watch/third_party/aosp-ptbr/,
watch/third_party/aosp-en/), the hand-written chat list and next-word pairs (watch/kbd_dict/<lang>_*.txt).
Output is deterministic: same inputs, same bytes.

    python3 -I watch/make_kbd_dict.py                       # writes build/kbd_ptbr.dic, prints a summary
    python3 -I watch/make_kbd_dict.py --lang en             # writes build/kbd_en.dic
    python3 -I watch/make_kbd_dict.py --report EVAL.txt     # also prints token coverage against a
                                                            # "word count" list (evaluation only, never shipped)
"""
import argparse
import gzip
import re
import struct
import sys
import unicodedata
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
HEADER = HERE / "kbd_dict.h"
# Per-language inputs and rules. pt-BR: a-z plus accents, 2009 spelling reform. en: a-z only, no reform;
# words with an apostrophe (don't, world's) are dropped because the format has no apostrophe.
LANGS = {
    "ptbr": {"aosp": HERE / "third_party" / "aosp-ptbr" / "pt_BR_wordlist.combined.gz",
             "chat": HERE / "kbd_dict" / "ptbr_chat.txt", "pairs": HERE / "kbd_dict" / "ptbr_pairs.txt",
             "out": ROOT / "build" / "kbd_ptbr.dic", "reform": True},
    "en": {"aosp": HERE / "third_party" / "aosp-en" / "en_US_wordlist.combined.gz",
           "chat": HERE / "kbd_dict" / "en_chat.txt", "pairs": HERE / "kbd_dict" / "en_pairs.txt",
           "out": ROOT / "build" / "kbd_en.dic", "reform": False},
}
LANG = "ptbr"
AOSP = CHAT = PAIRS = OUT = None


def set_lang(name):
    """Select the language whose inputs and rules the functions below use."""
    global LANG, AOSP, CHAT, PAIRS, OUT
    L = LANGS[name]
    LANG, AOSP, CHAT, PAIRS, OUT = name, L["aosp"], L["chat"], L["pairs"], L["out"]


set_lang("ptbr")

# Ranking. A chat-list word in group g gets frequency max(aosp_f, GROUP_FLOOR[g]) (AOSP f is 0..255).
GROUP_FLOOR = {0: 200, 1: 170, 2: 140, 3: 110}
# All-caps forms (abbreviations such as CA, DOI, SOS) rank this much below their AOSP frequency, so that
# a lowercase word with the same folded key (cá, dói, sós) comes first.
CAPS_PENALTY = 16
# Common-tier target: the size of ask-ai's English common tier (words with f >= 72 in its make_words.py
# output: 40,837 of 159,026, measured 2026-12-21 by re-running its tier logic on its inputs).
COMMON_TARGET = 40837
T9_COUNT = 30000          # top words by frequency in the T9 section

ACCENTED = "áàâãçéêíóôõú"
ASCII = set("abcdefghijklmnopqrstuvwxyz")
LETTERS = ASCII | set(ACCENTED)
FOLD = dict(zip("áàâãçéêíóôõú", "aaaaceeiooou"))
FOLD_TABLE = str.maketrans(FOLD)
MARK = {"á": 1, "é": 1, "í": 1, "ó": 1, "ú": 1, "à": 2, "â": 3, "ê": 3, "ô": 3, "ã": 4, "õ": 4, "ç": 5}
MARK_UPPER = 7
VOWELS = set("aeiouáàâãéêíóôõú")
T9_KEYS = ["", "", "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz"]
T9_DIGIT = {c: d for d, ks in enumerate(T9_KEYS) for c in ks}
T9_SEL = {c: ks.index(c) for ks in T9_KEYS for c in ks}

# Pre-2009 differential accents that the 2009 agreement abolished (lowercase forms only).
DIFFERENTIAL = {"pára": "para", "páras": "paras", "pêlo": "pelo", "pêlos": "pelos", "pêra": "pera",
                "pêras": "peras", "pólo": "polo", "pólos": "polos", "pôlo": "polo", "pôlos": "polos",
                "péla": "pela", "pélas": "pelas", "pélo": "pelo", "côa": "coa", "côas": "coas"}


def header_consts():
    text = HEADER.read_text(encoding="utf-8")
    want = ["KD_MAGIC", "KD_VERSION", "KD_MAX_BYTES", "KD_PAIRS_MAX", "KD_HEADER_BYTES", "KD_BUCKETS",
            "KD_T9_BUCKETS", "KD_MAX_LEN", "KD_MAX_PATCHES", "KD_PAIR_FOLLOWERS"]
    out = {}
    for name in want:
        m = re.search(r"#define\s+%s\s+\(?([0-9a-fA-Fx]+)u?(?:\s*\*\s*([0-9]+)u?)?(?:\s*\*\s*([0-9]+)u?)?\)?" % name, text)
        if not m:
            sys.exit("kbd_dict.h: missing %s" % name)
        v = int(m[1], 0)
        for extra in (m[2], m[3]):
            if extra:
                v *= int(extra)
        out[name] = v
    return out


C = header_consts()


def fold(s):
    return s.translate(FOLD_TABLE)


def vowel_runs(s):
    runs, prev = 0, False
    for c in s:
        v = c in VOWELS
        if v and not prev:
            runs += 1
        prev = v
    return runs


def reform_2009(w, lower_class):
    """Apply the 2009 spelling rules to lowercase string w. Returns the new string or None to drop."""
    # Trema: Portuguese ü only occurs as gü/qü before e/i; any other ü is a foreign name.
    if "ü" in w:
        if not all(i > 0 and w[i - 1] in "gq" and i + 1 < len(w) and w[i + 1] in "eiéêí"
                   for i, c in enumerate(w) if c == "ü"):
            return None
        w = w.replace("ü", "u")
    # Open diphthongs éi/ói lose the accent in paroxytones (ideia, joia, heroico); oxytones keep it
    # (papéis, heróis, constrói) and so do paroxytones ending in r/l/n/x/ps (destróier, géiser).
    if not re.search(r"(?:[rlnx]|ps)$", w):
        out = list(w)
        for m in re.finditer(r"[éó]i", w):
            if vowel_runs(w[m.end():]) == 1:
                out[m.start()] = fold(w[m.start()])
        w = "".join(out)
    # Diphthong + í/ú in paroxytones loses the accent (feiura, baiuca); oxytones (Piauí, tuiuiú) and
    # proparoxytones (maiúscula) keep it.
    out = list(w)
    for m in re.finditer(r"(?<![gq])[aeo][iu]([íú])", w):
        if vowel_runs(w[m.end():]) == 1:
            out[m.start(1)] = fold(m[1])
    w = "".join(out)
    w = re.sub(r"([gq])ú([ei])", r"\1u\2", w)        # argúi -> argui, averigúe -> averigue
    w = w.replace("ôo", "oo")                         # vôo -> voo, enjôo -> enjoo
    w = re.sub(r"êem$", "eem", w)                     # vêem -> veem, lêem -> leem
    if lower_class:
        w = DIFFERENTIAL.get(w, w)
    return w


def normalize(word):
    """Return (form, None) with the 2009 spelling (pt-BR) and the original case pattern, or (None, reason)."""
    w = unicodedata.normalize("NFC", word)
    if any(c.isdigit() for c in w):
        return None, "digit"
    if not LANGS[LANG]["reform"]:
        return normalize_en(w)
    low = w.lower()
    if len(low) != len(w):
        return None, "foreign_letter"
    is_lower = low == w
    new = reform_2009(low, is_lower)
    if new is None:
        return None, "foreign_letter"
    if any(c not in LETTERS for c in new):
        return None, "foreign_letter"
    if len(new) > C["KD_MAX_LEN"]:
        return None, "too_long"
    form = "".join(n.upper() if o.isupper() else n for o, n in zip(w, new))
    if len(patches(form)) > C["KD_MAX_PATCHES"]:
        return None, "too_many_marks"
    return form, None


def normalize_en(w):
    """English: letters a-z in any case, nothing else; the spelling is kept as is."""
    if "'" in w or "\u2019" in w:
        return None, "apostrophe"
    if any(not c.isalpha() for c in w):
        return None, "punctuation"        # hyphen (e-mail, full-time), period, $
    if any(c not in ASCII for c in w.lower()):
        return None, "foreign_letter"
    if len(w) > C["KD_MAX_LEN"]:
        return None, "too_long"
    if len(patches(w)) > C["KD_MAX_PATCHES"]:
        return None, "too_many_marks"
    return w, None


def case_class(form):
    """(NAME, CAPS) flags plus the positions that still need an uppercase patch."""
    if form.islower():
        return 0, 0, []
    ups = [i for i, c in enumerate(form) if c.isupper()]
    if len(form) >= 2 and len(ups) == len(form):
        return 0, 1, []
    if ups and ups[0] == 0:
        return 1, 0, ups[1:]
    return 0, 0, ups


def patches(form):
    _, _, upper = case_class(form)
    p = [(i, MARK[c]) for i, c in enumerate(form.lower()) if c in MARK]
    p += [(i, MARK_UPPER) for i in upper]
    return sorted(p)


def read_aosp():
    lines = gzip.open(AOSP, "rt", encoding="utf-8").read().splitlines()
    out = []
    for line in lines[1:]:
        if not line.startswith(" word="):
            continue                      # shortcut lines and the header
        fields = dict(kv.split("=", 1) for kv in line.strip().split(","))
        out.append((fields["word"], int(fields["f"]), fields.get("not_a_word") == "true",
                    fields.get("possibly_offensive") == "true"))
    return out


def read_chat():
    groups, g = {}, None
    for line in CHAT.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        if line.startswith("="):
            g = int(line[1:])
            continue
        for w in line.split():
            w = unicodedata.normalize("NFC", w)
            form, why = normalize(w)
            if form != w or w != w.lower():
                sys.exit("%s: %r is not a valid lowercase spelling (%s)" % (CHAT.name, w, why or form))
            groups[w] = min(groups.get(w, g), g)
    return groups


def build_words():
    """Merged entries {lower_spelling: dict(form, f, off, key, chat)} plus drop statistics."""
    drops, rewrites, raw = {}, 0, read_aosp()
    cand = {}
    for word, f, naw, off in raw:
        if naw:
            drops["not_a_word"] = drops.get("not_a_word", 0) + 1
            continue
        form, why = normalize(word)
        if form is None:
            drops[why] = drops.get(why, 0) + 1
            continue
        if form != unicodedata.normalize("NFC", word):
            rewrites += 1
        cand.setdefault(form.lower(), []).append((form, f, off))
    merged_dups = sum(len(v) - 1 for v in cand.values())
    chat = read_chat()
    added = 0
    for w, g in chat.items():
        if w not in cand:
            added += 1
        cand.setdefault(w, []).append((w, GROUP_FLOOR[g], False))
    words = {}
    for low, forms in cand.items():
        f = max(x[1] for x in forms)
        lows = [x for x in forms if x[0] == low]
        pick = lows[0][0] if lows else sorted(forms, key=lambda x: (-x[1], x[0]))[0][0]
        if case_class(pick)[1]:
            f = max(0, f - CAPS_PENALTY)
        words[low] = {"form": pick, "f": f, "off": any(x[2] for x in forms),
                      "key": fold(low), "chat": chat.get(low)}
    stats = {"aosp_words": len(raw), "drops": drops, "rewritten": rewrites, "merged": merged_dups,
             "chat_words": len(chat), "chat_added": added}
    return words, stats


def common_threshold(words):
    count = {}
    for w in words.values():
        count[w["f"]] = count.get(w["f"], 0) + 1
    best, n = None, 0
    for t in sorted(count, reverse=True):
        n += count[t]
        if best is None or abs(n - COMMON_TARGET) < abs(best[1] - COMMON_TARGET):
            best = (t, n)
    return best[0]


def rank(f):
    return min(31, f >> 3)


def entry_tail(w):
    """b1, optional ext byte bits (without SINGLE/LONG), patch bytes."""
    name, caps, _ = case_class(w["form"])
    p = patches(w["form"])
    b1 = (rank(w["f"]) << 3) | name | (caps << 1)
    ext = (int(w["off"]) << 1) | (len(p) << 2)
    return b1, ext, bytes((pos << 3) | m for pos, m in p)


def encode_main(entries):
    """entries: list of word dicts of one tier and one bucket, already sorted. Returns bytes."""
    out, prev = bytearray(), []
    for w in entries:
        key = w["key"]
        single = len(key) == 1
        mid = [] if single else [ord(c) - 97 for c in key[1:-1]]
        shared = 0
        while shared < min(len(mid), len(prev), 15) and mid[shared] == prev[shared]:
            shared += 1
        new = len(mid) - shared
        b1, ext, pb = entry_tail(w)
        ext |= int(single) | (int(new >= 16) << 5)
        if ext:
            b1 |= 4
        out += bytes([(shared << 4) | (new & 15), b1])
        if ext:
            out.append(ext)
        out += bytes(mid[shared:]) + pb
        prev = mid
    return out


def bucket_of(key):
    return (ord(key[0]) - 97) * 26 + (ord(key[-1]) - 97)


def t9_bucket(digits):
    return (digits[0] - 2) * 9 + (0 if len(digits) == 1 else digits[1] - 1)


def encode_t9(entries):
    out, prev = bytearray(), []
    for w in entries:
        key = w["key"]
        dg = [T9_DIGIT[c] for c in key]
        shared = 0
        while shared < min(len(dg), len(prev), 15) and dg[shared] == prev[shared]:
            shared += 1
        new = dg[shared:]
        b1, ext, pb = entry_tail(w)
        ext |= int(len(new) >= 16) << 5
        if ext:
            b1 |= 4
        out += bytes([(shared << 4) | (len(new) & 15), b1])
        if ext:
            out.append(ext)
        for i in range(0, len(new), 2):
            out.append(new[i] | ((new[i + 1] if i + 1 < len(new) else 0) << 4))
        sel = [T9_SEL[c] for c in key]
        for i in range(0, len(sel), 4):
            out.append(sum(s << (2 * j) for j, s in enumerate(sel[i:i + 4])))
        out += pb
        prev = dg
    return out


def read_pairs(words):
    recs = {}
    for n, line in enumerate(PAIRS.read_text(encoding="utf-8").splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        prev, _, rest = line.partition(":")
        prev = fold(unicodedata.normalize("NFC", prev.strip()).lower())
        if not re.fullmatch(r"[a-z]{1,%d}" % C["KD_MAX_LEN"], prev):
            sys.exit("%s:%d: bad previous word %r" % (PAIRS.name, n, prev))
        lst = recs.setdefault(prev, [])
        for f in rest.split():
            f = unicodedata.normalize("NFC", f).lower()
            if f not in words:
                sys.exit("%s:%d: follower %r is not in the dictionary" % (PAIRS.name, n, f))
            if f not in lst and len(lst) < C["KD_PAIR_FOLLOWERS"]:
                lst.append(f)
    out = bytearray()
    for prev in sorted(recs):
        out += bytes([len(prev)]) + prev.encode("ascii") + bytes([len(recs[prev])])
        for f in recs[prev]:
            w = words[f]
            name, caps, _ = case_class(w["form"])
            p = patches(w["form"])
            out += bytes([len(w["key"]), name | (caps << 1) | (len(p) << 2)]) + w["key"].encode("ascii")
            out += bytes((pos << 3) | m for pos, m in p)
    if len(out) > C["KD_PAIRS_MAX"]:
        sys.exit("pairs section %d bytes > KD_PAIRS_MAX" % len(out))
    return bytes(out), len(recs)


def pad4(b):
    b += bytes(-len(b) % 4)


def build():
    words, stats = build_words()
    thr = common_threshold(words)
    order = lambda w: ([ord(c) for c in w["key"][1:-1]], len(w["key"]), -w["f"], w["form"])
    tiers = [[[] for _ in range(C["KD_BUCKETS"])] for _ in range(2)]
    for w in words.values():
        tiers[0 if w["f"] >= thr else 1][bucket_of(w["key"])].append(w)
    nb = C["KD_BUCKETS"]
    out = bytearray(C["KD_HEADER_BYTES"])
    idx_off = len(out)
    out += bytes(2 * (nb + 1) * 4)
    offs = []
    for t in range(2):
        for b in range(nb):
            offs.append(len(out))
            out += encode_main(sorted(tiers[t][b], key=order))
        offs.append(len(out))
    struct.pack_into("<%dI" % len(offs), out, idx_off, *offs)
    words_end = len(out)
    pad4(out)
    t9_words = sorted(words.values(), key=lambda w: (-w["f"], w["form"]))[:T9_COUNT]
    t9b = [[] for _ in range(C["KD_T9_BUCKETS"])]
    for w in t9_words:
        t9b[t9_bucket([T9_DIGIT[c] for c in w["key"]])].append(w)
    t9_off = len(out)
    out += bytes((C["KD_T9_BUCKETS"] + 1) * 4)
    t9o = []
    for b in range(C["KD_T9_BUCKETS"]):
        t9o.append(len(out))
        out += encode_t9(sorted(t9b[b], key=lambda w: ([T9_DIGIT[c] for c in w["key"]], -w["f"], w["key"], w["form"])))
    t9o.append(len(out))
    struct.pack_into("<%dI" % len(t9o), out, t9_off, *t9o)
    t9_end = len(out)
    pad4(out)
    pairs, npairs = read_pairs(words)
    pairs_off = len(out)
    out += pairs
    pad4(out)
    if len(out) > C["KD_MAX_BYTES"]:
        sys.exit("dictionary is %d bytes > KD_MAX_BYTES %d" % (len(out), C["KD_MAX_BYTES"]))
    ncommon = sum(len(b) for b in tiers[0])
    hdr = [C["KD_MAGIC"], C["KD_VERSION"], len(out), 0, len(words), ncommon, idx_off, t9_off, len(t9_words),
           pairs_off, len(pairs), npairs, thr, 0, 0, 0]
    struct.pack_into("<16I", out, 0, *hdr)
    struct.pack_into("<I", out, 12, zlib.crc32(bytes(out[16:])) & 0xFFFFFFFF)
    sizes = {"header": 64, "word_index": 2 * (nb + 1) * 4, "common": offs[nb] - offs[0],
             "rare": offs[2 * nb + 1] - offs[nb + 1], "t9": t9_end - t9_off, "pairs": len(pairs),
             "padding": len(out) - 64 - 2 * (nb + 1) * 4 - (words_end - idx_off - 2 * (nb + 1) * 4)
             - (t9_end - t9_off) - len(pairs)}
    return bytes(out), words, stats, {"threshold": thr, "common": ncommon, "rare": len(words) - ncommon,
                                      "t9": len(t9_words), "pairs": npairs, "sizes": sizes}


def report(eval_path, words, info):
    """Token coverage of a "word count" list, weighted by count. Evaluation only."""
    lows = set(words)
    by_key = {}
    for w in words.values():
        by_key.setdefault(w["key"], []).append(w)
    for v in by_key.values():
        v.sort(key=lambda w: (-rank(w["f"]), -w["f"], w["form"]))
    t9 = set(w["form"].lower() for w in sorted(words.values(), key=lambda w: (-w["f"], w["form"]))[:info["t9"]])
    common = set(k for k, w in words.items() if w["f"] >= info["threshold"])
    tot = exact = norm = folded = top1 = t9hit = comhit = 0
    unrep = 0
    for line in Path(eval_path).read_text(encoding="utf-8", errors="replace").splitlines():
        parts = line.split()
        if len(parts) != 2 or not parts[1].isdigit():
            continue
        tok, n = unicodedata.normalize("NFC", parts[0].lower()), int(parts[1])
        tot += n
        if tok in lows:
            exact += n
        form, _ = normalize(tok)
        if form is None:
            unrep += n
            continue
        if form in lows:
            norm += n
            t9hit += n * (form in t9)
            comhit += n * (form in common)
        if fold(form) in by_key:
            folded += n
            top1 += n * (by_key[fold(form)][0]["form"].lower() == form)
    pct = lambda x: "%.2f%%" % (100.0 * x / tot if tot else 0)
    print("coverage of %s (%d tokens):" % (Path(eval_path).name, tot))
    print("  exact spelling in dictionary          %s" % pct(exact))
    print("  after 2009 normalization of the token %s" % pct(norm))
    print("  folded key in dictionary              %s" % pct(folded))
    print("  folded key -> first variant is right  %s" % pct(top1))
    print("  in common tier                        %s" % pct(comhit))
    print("  in T9 section                         %s" % pct(t9hit))
    print("  token not representable (a-z+accents) %s" % pct(unrep))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lang", choices=sorted(LANGS), default="ptbr")
    ap.add_argument("--out", help="output path (default build/kbd_ptbr.dic or build/kbd_en.dic)")
    ap.add_argument("--report", metavar="EVAL", help="'word count' list for a coverage report (not shipped)")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()
    set_lang(a.lang)
    a.out = a.out or str(OUT)
    data, words, stats, info = build()
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out).write_bytes(data)
    if a.quiet and not a.report:
        return
    print("wrote %s: %d bytes (cap %d), CRC-32 %08x" % (a.out, len(data), C["KD_MAX_BYTES"],
                                                       struct.unpack_from("<I", data, 12)[0]))
    print("AOSP words %d; dropped %s; rewritten to 2009 spelling %d; merged duplicates %d; chat list %d (added %d)"
          % (stats["aosp_words"], dict(sorted(stats["drops"].items())), stats["rewritten"], stats["merged"],
             stats["chat_words"], stats["chat_added"]))
    print("words %d: common %d (f >= %d), rare %d; T9 %d; pair records %d"
          % (len(words), info["common"], info["threshold"], info["rare"], info["t9"], info["pairs"]))
    print("sections (bytes): %s" % info["sizes"])
    top = sorted(words.values(), key=lambda w: (-w["f"], w["form"]))[:20]
    print("top 20: %s" % " ".join("%s(%d)" % (w["form"], w["f"]) for w in top))
    if a.report:
        report(a.report, words, info)


if __name__ == "__main__":
    main()
