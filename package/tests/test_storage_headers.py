"""Host-only tests for IOStorageFamily header staging."""
import runpy
import tempfile
import unittest
from pathlib import Path


BUILDER = Path(__file__).resolve().parents[1] / 'build-iceland-source-storage.py'
stage_storage_headers = runpy.run_path(str(BUILDER))['stage_storage_headers']
HEADERS = (
    'IOBlockStorageDevice.h',
    'IOStorageDeviceCharacteristics.h',
    'IOStorageProtocolCharacteristics.h',
)


class StorageHeadersTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.source = Path(tmp.name) / 'IOStorageFamily'
        self.output = Path(tmp.name) / 'include/IOKit/storage'
        self.source.mkdir()
        for name in HEADERS:
            (self.source / name).write_text(name)
        stage_storage_headers(self.source, self.output)

    def snapshot(self):
        return {p.name: p.read_bytes() for p in self.output.iterdir()}

    def test_clean_repeat_and_update(self):
        expected = {name: name.encode() for name in HEADERS}
        self.assertEqual(self.snapshot(), expected)
        stage_storage_headers(self.source, self.output)
        self.assertEqual(self.snapshot(), expected)
        (self.source / HEADERS[0]).write_bytes(b'updated')
        stage_storage_headers(self.source, self.output)
        expected[HEADERS[0]] = b'updated'
        self.assertEqual(self.snapshot(), expected)

    def test_stale_headers_rejected_before_copy(self):
        before = self.snapshot()
        for count in (1, 2):
            with self.subTest(stale_count=count):
                current = self.source.with_name(f'current-{count}')
                current.mkdir()
                for name in HEADERS[:-count]:
                    (current / name).write_bytes(b'changed')
                (current / 'New.h').write_bytes(b'new')
                with self.assertRaises(SystemExit) as error:
                    stage_storage_headers(current, self.output)
                stale = ', '.join(HEADERS[-count:])
                self.assertEqual(str(error.exception), f'Stale storage headers in {self.output}: {stale}')
                self.assertEqual(self.snapshot(), before)
