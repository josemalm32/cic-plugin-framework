"""The agent kit protects docs/tools as well as native headers and libraries."""
from pathlib import Path
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))


class ExportTests(unittest.TestCase):
    def test_changed_agent_instructions_are_rejected(self):
        import export_sdk
        with tempfile.TemporaryDirectory() as t:
            sdk=Path(t);(sdk/'AGENTS.md').write_bytes(b'instructions')
            export_sdk.write_manifest(sdk,'0.8','revision',False,8)
            self.assertEqual(export_sdk.verify(sdk)['framework_version'],'0.8')
            (sdk/'AGENTS.md').write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError,'hash'):
                export_sdk.verify(sdk)

    def test_untracked_sdk_tool_is_rejected(self):
        import export_sdk
        with tempfile.TemporaryDirectory() as t:
            sdk=Path(t);(sdk/'AGENTS.md').write_bytes(b'instructions')
            export_sdk.write_manifest(sdk,'0.8','revision',False,8)
            (sdk/'extra.py').write_bytes(b'print(1)')
            with self.assertRaisesRegex(ValueError,'inventory'):
                export_sdk.verify(sdk)


if __name__=='__main__':unittest.main()
