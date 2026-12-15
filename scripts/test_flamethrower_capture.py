"""Portable capture protocol validation without title data or display tools."""
import json
from pathlib import Path
import tempfile
import threading
import time
import unittest
from flamethrower_capture import completed, request, require_policy


class CaptureTests(unittest.TestCase):
    def test_policy_rejects_off_and_mixed(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            for flags in ('', '-DTB_DEVELOPER_DIAGNOSTICS=0', '-DTB_DEVELOPER_DIAGNOSTICS=1 -DTB_DEVELOPER_DIAGNOSTICS=0'):
                (p/'build.ninja').write_text(flags)
                with self.assertRaises(ValueError):
                    require_policy(p)
            (p/'build.ninja').write_text('-DTB_DEVELOPER_DIAGNOSTICS=1')
            require_policy(p)

    def test_request_rejects_invalid_reused_and_incomplete(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp); (p/'rsx').mkdir()
            (p/'manifest.json').write_text(json.dumps(dict(trace=True)))
            for label in ('../escape', '', 'a'*49, 'white space'):
                with self.assertRaises(ValueError):
                    request(p, label, .01)
            with self.assertRaises(TimeoutError):
                request(p, 'sustained-1', .01)
            self.assertFalse((p/'rsx/request.lock').exists())
            (p/'rsx/sustained-1-000.initial').write_bytes(b'x')
            with self.assertRaises(ValueError):
                request(p, 'sustained-1', .01)
            (p/'rsx/request.lock').write_text('another process')
            with self.assertRaises(FileExistsError):
                request(p, 'release-1', .01)

    def test_completed_request_and_checksums(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp); directory=p/'rsx'; directory.mkdir()
            (p/'manifest.json').write_text(json.dumps(dict(trace=True)))
            def writer():
                while not (directory/'request').exists():
                    time.sleep(.01)
                for n in range(3):
                    for suffix,data in (('.initial',b'state'),('.scope',b'guest-flip'),('.methods',b'\0'*12),('.done',b'complete\n')):
                        (directory/f'burst-{n:03}{suffix}').write_bytes(data)
            worker=threading.Thread(target=writer,daemon=True);worker.start()
            result=request(p,'burst',1)
            worker.join(timeout=1)
            self.assertEqual(len(result['files']),12)
            self.assertEqual(len(result['files']['burst-000.initial']['sha256']),64)
            self.assertTrue((p/'burst.capture.json').exists())

    def test_completion_checks_payloads(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            for n in range(3):
                for suffix, data in (('.done', b'complete\n'), ('.initial', b'state'), ('.scope', b'guest-flip'), ('.methods', b'\0'*12)):
                    (p/f'idle-1-{n:03}{suffix}').write_bytes(data)
            completed(p, 'idle-1')
            (p/'idle-1-002.methods').write_bytes(b'x')
            with self.assertRaises(ValueError):
                completed(p, 'idle-1')
