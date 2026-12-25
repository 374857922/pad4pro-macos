# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the LAN release server over loopback with a synthetic release."""
import http.server
from pathlib import Path
import runpy
import tempfile
import threading
import unittest
from unittest import mock
import urllib.error
import urllib.request

LAN = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/serve-release'))


class Release(unittest.TestCase):
    def test_only_versioned_assets_and_valid_ranges(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'private').write_bytes(b'secret')
            for name in [*LAN['PRE']['ARCHIVE_NAMES'].values(), 'installer.img']:
                (root / name).write_bytes(b'abcdef')
            with self.assertRaises(ValueError):
                LAN['assets'](root, None)
            with mock.patch.dict(LAN['PRE'], verify_clean_prebuilt=lambda _: {'version': 'test'}):
                files = LAN['assets'](root, None)
            with http.server.ThreadingHTTPServer(('127.0.0.1', 0), LAN['Asset']) as server:
                server.assets = files
                thread = threading.Thread(target=server.serve_forever)
                thread.start()
                try:
                    base = f'http://127.0.0.1:{server.server_port}/vtest/'
                    get = urllib.request.build_opener(urllib.request.ProxyHandler({})).open
                    for span, status, expected in [('', 200, b'abcdef'), ('bytes=2-', 206, b'cdef'), ('bytes=1-2', 206, b'bc')]:
                        with get(urllib.request.Request(base + 'installer.img', headers={'Range': span} if span else {})) as r:
                            self.assertEqual((r.status, r.read()), (status, expected))
                            if span == 'bytes=2-':
                                self.assertEqual(r.headers['Content-Range'], 'bytes 2-5/6')
                    for name, code in [('installer.img', 416), ('private', 404), ('../private', 404), ('', 404)]:
                        with self.assertRaises(urllib.error.HTTPError) as err:
                            get(urllib.request.Request(base + name, headers={'Range': 'bytes=6-'}))
                        self.assertEqual(err.exception.code, code)
                        err.exception.close()
                finally:
                    server.shutdown()
                    thread.join()


if __name__ == '__main__':
    unittest.main()
