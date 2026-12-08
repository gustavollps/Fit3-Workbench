import runpy
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SCRIPTS = Path(__file__).resolve().parents[1]
band = runpy.run_path(str(SCRIPTS / 'band-install'))
check_push, PUSH_TARGETS, main = band['check_push'], band['PUSH_TARGETS'], band['main']


class PushTests(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory(); self.addCleanup(self.t.cleanup)

    def file(self, data, name='x.bin'):
        p = Path(self.t.name) / name; p.write_bytes(data); return str(p)

    def test_table_is_fixed(self):
        self.assertEqual({'opuscodec': ('/user/opuscodec.f3x', 262144), 'opusclip': ('/user/opusclip.f3oc', 262144), 'musictest': ('/user/music000.f3sb', 2097152)}, PUSH_TARGETS)
        for path, _ in PUSH_TARGETS.values():
            self.assertTrue(path.startswith('/user/') and not path.startswith('/user/hub/'))

    def test_rejects_unknown_name_missing_empty_oversize(self):
        with self.assertRaises(SystemExit): check_push('tiles', self.file(b'1'))
        with self.assertRaises(SystemExit): check_push('/user/tiles.cfg', self.file(b'1'))
        with self.assertRaises(SystemExit): check_push('opusclip', str(Path(self.t.name) / 'none'))
        with self.assertRaises(SystemExit): check_push('opusclip', self.file(b''))
        with self.assertRaises(SystemExit): check_push('opusclip', self.file(b'x' * (256 * 1024 + 1)))

    def test_accepts_limits(self):
        self.assertEqual(256 * 1024, len(check_push('opusclip', self.file(b'x' * (256 * 1024)))))
        self.assertEqual(4, len(check_push('opuscodec', self.file(b'abcd'))))

    def test_cli_refuses_other_names_before_touching_adb(self):
        with mock.patch('subprocess.run') as run, self.assertRaises(SystemExit):
            main(['push', 'tiles', self.file(b'1')])
        run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
