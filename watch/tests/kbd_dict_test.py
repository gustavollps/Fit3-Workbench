#!/usr/bin/env python3
"""Normalization and encoding rules of watch/make_kbd_dict.py (docs/kbd-dictionary.md).

    python3 -I tests/kbd_dict_test.py
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import make_kbd_dict as m  # noqa: E402

fails = 0


def check(cond, what):
    global fails
    if not cond:
        print("FAIL:", what)
        fails += 1


def norm(word, want):
    got = m.normalize(word)
    check(got == want, "normalize(%r) = %r, want %r" % (word, got, want))


# 2009 agreement
for old, new in [("idéia", "ideia"), ("européias", "europeias"), ("jóia", "joia"), ("heróico", "heroico"),
                 ("apóio", "apoio"), ("Coréia", "Coreia"), ("asteróide", "asteroide"),
                 ("freqüência", "frequência"), ("cinqüenta", "cinquenta"), ("Lingüinha", "Linguinha"),
                 ("vôo", "voo"), ("enjôos", "enjoos"), ("vêem", "veem"), ("dêem", "deem"),
                 ("pára", "para"), ("pêlo", "pelo"), ("pólos", "polos"), ("pêra", "pera"),
                 ("feiúra", "feiura"), ("baiúca", "baiuca"), ("argúi", "argui"), ("averigúe", "averigue")]:
    norm(old, (new, None))
# unchanged: oxytones, paroxytones ending in r, proparoxytones, words the rules must not touch
for same in ["papéis", "heróis", "constrói", "Niterói", "destróier", "géiser", "Piauí", "tuiuiú",
             "maiúscula", "saída", "juízo", "têm", "vêm", "pôr", "pôde", "Pára", "não", "coração", "à"]:
    norm(same, (same, None))
# drops
norm("Müller", (None, "foreign_letter"))
norm("señor", (None, "foreign_letter"))
norm("pietà", ("pietà", None))
norm("crème", (None, "foreign_letter"))
norm("MP3", (None, "digit"))
norm("a" * 31, (None, "too_long"))
norm("a" * 30, ("a" * 30, None))

# case classes and patches (pos, mark)
check(m.case_class("casa") == (0, 0, []), "lowercase")
check(m.case_class("Brasil") == (1, 0, []), "NAME")
check(m.case_class("ONU") == (0, 1, []), "CAPS")
check(m.case_class("A") == (1, 0, []), "one uppercase letter is NAME")
check(m.case_class("iPhone") == (0, 0, [1]), "mixed case")
check(m.case_class("McDonald") == (1, 0, [2]), "NAME plus mixed")
check(m.patches("não") == [(1, 4)], "tilde")
check(m.patches("coração") == [(4, 5), (5, 4)], "cedilla and tilde")
check(m.patches("Ásia") == [(0, 1)], "accented capital is NAME + acute")
check(m.patches("iPhone") == [(1, 7)], "uppercase patch")
check(m.fold("açúcar") == "acucar", "fold")

# the hand lists load and are valid 2009 lowercase spellings (read_chat exits otherwise)
chat = m.read_chat()
check(chat.get("não") == 0 and chat.get("kkk") == 1, "chat groups")

# English rules: a-z only, spelling kept, apostrophe and hyphen words dropped
m.set_lang("en")
norm("hello", ("hello", None))
norm("iPhone", ("iPhone", None))
norm("NASA", ("NASA", None))
norm("don't", (None, "apostrophe"))
norm("world\u2019s", (None, "apostrophe"))
norm("e-mail", (None, "punctuation"))
norm("café", (None, "foreign_letter"))
norm("idéia", (None, "foreign_letter"))
norm("MP3", (None, "digit"))
norm("a" * 31, (None, "too_long"))
chat = m.read_chat()
check(chat.get("ok") == 0 and chat.get("lol") == 1, "en chat groups")
m.set_lang("ptbr")

# entry encoding: shared prefix, SINGLE, LONG
w = lambda form, f=100: {"form": form, "f": f, "off": False, "key": m.fold(form.lower())}
enc = m.encode_main([w("casa"), w("cama")])
check(enc == bytes([0x02, 12 << 3, 0, 18, 0x11, 12 << 3, 12]), "main entries %r" % enc)
enc = m.encode_main([w("é", 200)])
check(enc == bytes([0x00, (25 << 3) | 4, 1 | (1 << 2), (0 << 3) | 1]), "single-letter entry %r" % enc)
long_word = "a" + "b" * 17 + "c"
enc = m.encode_main([w(long_word)])
check(enc[0] == 0x01 and enc[2] == 0x20 and len(enc) == 3 + 17, "LONG entry")

if fails:
    print("kbd_dict_test.py: %d failures" % fails)
    sys.exit(1)
print("kbd_dict_test.py: ok")
