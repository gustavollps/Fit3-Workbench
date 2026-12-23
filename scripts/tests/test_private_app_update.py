import base64
import hashlib
import json
from pathlib import Path
import runpy
import struct
import tempfile
import unittest
import zipfile
import zlib
from unittest import mock
import sys

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
m = runpy.run_path(str(SCRIPTS / 'update-band-app'))
band = runpy.run_path(str(SCRIPTS / 'band-install'))


def app(name='Photo'):
    # Minimum valid F3X with a 24-byte aligned image and empty relocation table.
    data = bytearray(64 + 64 * 32 + 64 + 24)
    data[:4] = b'F3X1'
    struct.pack_into('<HHIIII', data, 4, 1, 0, zlib.crc32(b'R390XXU0AZA3'), 24, 0, 0)
    data[28:28 + len(name)] = name.encode('ascii')
    struct.pack_into('<I', data, 24, zlib.crc32(data[64:]))
    return bytes(data)


class PrivateUpdateTests(unittest.TestCase):
    def setUp(self):
        self.entry = {'file': 'photo_app.f3x', 'name': 'Photo', 'kind': 'app', 'sha256': 'a' * 64}
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.apk = Path(self.temp.name) / 'installed.apk'

    def write_apk(self, marker=True, entries=None):
        with zipfile.ZipFile(self.apk, 'w') as z:
            if marker:
                z.writestr(m['MARKER'], m['MARKER_BYTES'])
            z.writestr(m['INDEX'], json.dumps({'apps': entries if entries is not None else [self.entry]}))

    def test_only_supported_installed_catalog_is_accepted(self):
        self.write_apk()
        self.assertEqual(self.entry, m['catalog_entry'](self.apk, 'photo_app.f3x'))
        for filename in ('../photo_app.f3x', 'other.f3x'):
            with self.assertRaises(ValueError): m['catalog_entry'](self.apk, filename)
        self.write_apk(marker=False)
        with self.assertRaisesRegex(ValueError, 'lacks private-update'): m['catalog_entry'](self.apk, 'photo_app.f3x')
        self.write_apk(entries=[self.entry, self.entry])
        with self.assertRaisesRegex(ValueError, 'duplicated'): m['catalog_entry'](self.apk, 'photo_app.f3x')

    def test_envelope_is_bound_to_base_and_validates_f3x(self):
        data = app()
        raw, digest = m['envelope'](self.entry, data)
        obj = json.loads(raw)
        self.assertEqual(self.entry['sha256'], obj['base_sha256'])
        self.assertEqual(hashlib.sha256(data).hexdigest(), digest)
        self.assertEqual(data, base64.b64decode(obj['data']))
        for bad in (app('Map'), b'F3X1' + bytes(100), bytes(65537)):
            with self.assertRaises(ValueError): m['envelope'](self.entry, bad)

    def test_envelope_stamps_a_registered_build_and_keeps_an_unknown_builds_header(self):
        f3x_version = m['f3x_version']
        data = app()
        registry = {'Photo': [{'version': '1.7', 'sha256': f3x_version.content_sha(data)}]}
        raw, digest = m['envelope'](self.entry, data, registry)
        obj = json.loads(raw); sent = base64.b64decode(obj['data'])
        self.assertEqual('1.7', obj['version']); self.assertEqual('1.7', f3x_version.read(sent))
        self.assertEqual(hashlib.sha256(sent).hexdigest(), digest)
        again = json.loads(m['envelope'](self.entry, sent, registry)[0])  # a stage file is already stamped: same version, same bytes
        self.assertEqual(('1.7', obj['data']), (again['version'], again['data']))
        other = f3x_version.stamp(app(), '9.9')
        obj = json.loads(m['envelope'](self.entry, other, {})[0])
        self.assertEqual('9.9', obj['version']); self.assertEqual(other, base64.b64decode(obj['data']))
        self.assertEqual('', json.loads(m['envelope'](self.entry, app(), {})[0])['version'])

    def test_publish_pushes_and_publishes_atomically_then_checks_readback(self):
        class FakeAdb:
            def __init__(self): self.calls = []
            def run(self, *args):
                self.calls.append(args)
                return b'envelope' if args[:1] == ('exec-out',) else b''
        adb = FakeAdb()
        m['publish'](adb, 'photo_app.f3x', b'envelope', 'a' * 64, lambda name, digest: self.assertEqual((name, digest), ('photo_app.f3x', 'a' * 64)))
        self.assertEqual('push', adb.calls[0][0])
        self.assertIn('mv -f', adb.calls[1][1])
        self.assertIn('run-as', adb.calls[1][1])
        self.assertIn('< /data/local/tmp/', adb.calls[1][1])
        self.assertEqual('exec-out', adb.calls[2][0])
        self.assertEqual(('shell', 'rm', '-f'), adb.calls[3][:3])

    def test_mismatch_is_an_error(self):
        class BadAdb:
            def run(self, *args): return b'wrong' if args[0] == 'exec-out' else b''
        with self.assertRaisesRegex(RuntimeError, 'read-back differs'):
            m['publish'](BadAdb(), 'photo_app.f3x', b'envelope', 'a' * 64, lambda *args: None)

    def test_private_install_passes_digest_without_sending_local_data(self):
        main = band['main']
        sent = []
        def send(adb, action, extras, data, foreground):
            sent.append((action, extras, data)); return 'task'
        with mock.patch.dict(main.__globals__, {'send': send, 'wait': lambda *a: 0, 'end_session': lambda *a: None}):
            self.assertEqual(0, main(['--background', 'install-private', 'photo_app.f3x', 'a' * 64]))
        self.assertEqual([('INSTALL_PRIVATE', ['--es', 'path', 'photo_app.f3x', '--es', 'sha256', 'a' * 64], None)], sent)
        with self.assertRaises(SystemExit):
            main(['--background', 'install-private', '../bad.f3x', 'a' * 64])


if __name__ == '__main__': unittest.main()
