from pathlib import Path
import tempfile
import unittest
from runtime_copy import copy_payload


class RuntimeCopyTest(unittest.TestCase):
    def test_identical_payload_preserves_existing_file(self):
        with tempfile.TemporaryDirectory() as directory:
            source, target = Path(directory) / 'source', Path(directory) / 'target'
            source.write_bytes(b'payload')
            self.assertTrue(copy_payload(source, target))
            before = target.stat().st_mtime_ns
            with target.open('rb') as opened:
                self.assertFalse(copy_payload(source, target))
                self.assertEqual(opened.read(), b'payload')
            self.assertEqual(before, target.stat().st_mtime_ns)

    def test_changed_payload_replaces_same_length_file(self):
        with tempfile.TemporaryDirectory() as directory:
            source, target = Path(directory) / 'source', Path(directory) / 'target'
            source.write_bytes(b'new'); target.write_bytes(b'old')
            self.assertTrue(copy_payload(source, target))
            self.assertEqual(target.read_bytes(), b'new')
            self.assertEqual(sorted(p.name for p in Path(directory).iterdir()), ['source', 'target'])


if __name__ == '__main__':
    unittest.main()
