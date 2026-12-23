import runpy
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SCRIPTS = Path(__file__).resolve().parents[1]
# band-install imports its sibling bundle_f3x; run_path does not put the script's folder on the path as running it does.
sys.path.insert(0, str(SCRIPTS))
band = runpy.run_path(str(SCRIPTS / 'band-install'))
check_push, PUSH_TARGETS, main = band['check_push'], band['PUSH_TARGETS'], band['main']


class PushTests(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory(); self.addCleanup(self.t.cleanup)

    def file(self, data, name='x.bin'):
        p = Path(self.t.name) / name; p.write_bytes(data); return str(p)

    def test_table_is_fixed(self):
        self.assertEqual({'opuscodec': ('/user/appdata/music/opuscodec.f3x', 262144), 'kbddict': ('/user/appdata/kbd/ptbr.dic', 1572864), 'kbddict_en': ('/user/appdata/kbd/en.dic', 1572864)}, PUSH_TARGETS)
        for path, _ in PUSH_TARGETS.values():
            self.assertTrue(path.startswith('/user/') and not path.startswith('/user/hub/'))

    def test_kbddict_matches_the_keyboard_header(self):
        import re
        h = (SCRIPTS.parent / 'watch/kbd_dict.h').read_text()
        self.assertEqual(re.search(r'#define KD_PATH "([^"]+)"', h)[1], PUSH_TARGETS['kbddict'][0])
        self.assertEqual(re.search(r'#define KD_PATH_EN "([^"]+)"', h)[1], PUSH_TARGETS['kbddict_en'][0])
        d = (SCRIPTS.parent / 'watch/kbddir.h').read_text()
        self.assertEqual(re.search(r'#define KBD_DIR APPDATA_DIR "([^"]+)"', d)[1], PUSH_TARGETS['kbddict'][0].rsplit('/', 1)[0][len('/user/appdata'):])
        m = re.search(r'#define KD_MAX_BYTES \((\d+)u \* (\d+)u\)', h)
        self.assertEqual(int(m[1]) * int(m[2]), PUSH_TARGETS['kbddict'][1])
        self.assertEqual(int(m[1]) * int(m[2]), PUSH_TARGETS['kbddict_en'][1])

    def test_rejects_unknown_name_missing_empty_oversize(self):
        with self.assertRaises(SystemExit): check_push('tiles', self.file(b'1'))
        with self.assertRaises(SystemExit): check_push('/user/tiles.cfg', self.file(b'1'))
        with self.assertRaises(SystemExit): check_push('opuscodec', str(Path(self.t.name) / 'none'))
        with self.assertRaises(SystemExit): check_push('opuscodec', self.file(b''))
        with self.assertRaises(SystemExit): check_push('opuscodec', self.file(b'x' * (256 * 1024 + 1)))

    def test_accepts_limits(self):
        self.assertEqual(256 * 1024, len(check_push('opuscodec', self.file(b'x' * (256 * 1024)))))
        self.assertEqual(4, len(check_push('opuscodec', self.file(b'abcd'))))

    def test_cli_refuses_other_names_before_touching_adb(self):
        with mock.patch('subprocess.run') as run, self.assertRaises(SystemExit):
            main(['push', 'tiles', self.file(b'1')])
        run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
