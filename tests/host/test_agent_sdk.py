import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class AgentSdkTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('cfw_sdk', ROOT / 'sdk/cfw.py')
        self.sdk = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.sdk)

    def kit(self, path):
        (path / 'templates/graphical').mkdir(parents=True)
        (path / 'templates/graphical/plugin.ini').write_text('[plugin]\nid=@PLUGIN_ID@\nname=@PLUGIN_NAME@\nversion=1.0.0\nmin_framework=3\ntype=native\nlib=module.so\n')
        for name in ('app.c','app.h','adapter.c','renderer.c','recovery.c','transport.h'):
            (path / 'templates/graphical' / name).write_text('/* @PLUGIN_ID@ */')
        files = {p.relative_to(path).as_posix(): self.sdk.sha(p) for p in path.rglob('*') if p.is_file()}
        (path / 'sdk.json').write_text(json.dumps({'framework_abi': 8, 'files': files}))

    def test_inventory_exact_and_lock(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); kit = root / 'kit'; kit.mkdir(); self.kit(kit)
            self.sdk.new_project(kit, root / 'project space', 'demo', 'Demo')
            self.sdk.validate_project(kit, root / 'project space')
            (kit / 'unexpected').write_text('x')
            with self.assertRaises(ValueError): self.sdk.integrity(kit)

    def test_no_overwrite_and_unsafe_id(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); self.kit(root)
            with self.assertRaises(ValueError): self.sdk.new_project(root, root / 'x', '../x', 'Demo')
            with self.assertRaises(ValueError): self.sdk.new_project(root, root, 'demo', 'Demo')

    def test_name_limit_matches_framework_utf8_bytes(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);self.kit(root)
            for name in ('x'*32,'ñ'*16):
                with self.assertRaises(ValueError):
                    self.sdk.new_project(root,root/'too-long','demo',name)

    def test_edited_metadata_matches_framework_contract(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);kit=root/'kit';kit.mkdir();self.kit(kit)
            project=root/'project';self.sdk.new_project(kit,project,'demo','Demo')
            original=(project/'plugin.ini').read_text()
            (project/'plugin.ini').write_text(original.replace('min_framework=3','min_framework=4'))
            self.assertEqual(self.sdk.validate_project(kit,project),'demo')
            (project/'plugin.ini').write_text(original+'menu=VehicleInformation\n')
            self.assertEqual(self.sdk.validate_project(kit,project),'demo')
            for old,new in (('name=Demo','name='+'x'*32),('version=1.0.0','version=bad/value'),
                            ('min_framework=3','min_framework=2'),
                            ('min_framework=3','min_framework=3\nmenu=Garage')):
                (project/'plugin.ini').write_text(original.replace(old,new))
                with self.assertRaisesRegex(ValueError,'metadata'):self.sdk.validate_project(kit,project)

    def test_provenance_detects_source_change(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); (root / 'app.c').write_text('one')
            before = self.sdk.source_hashes(root)
            (root / 'app.c').write_text('two')
            self.assertNotEqual(before, self.sdk.source_hashes(root))


class IsolatedAppTests(unittest.TestCase):
    setUp = AgentSdkTests.setUp

    def kit(self, path):
        folder = path / 'templates/app'; folder.mkdir(parents=True)
        for name in ('app.c', 'plugin.ini'):
            (folder / name).write_bytes((ROOT / 'sdk/templates/app' / name).read_bytes())
        files = {p.relative_to(path).as_posix(): self.sdk.sha(p) for p in path.rglob('*') if p.is_file()}
        (path / 'sdk.json').write_text(json.dumps({'framework_abi': 8, 'files': files}))

    def test_new_project_and_metadata(self):
        with tempfile.TemporaryDirectory() as td:
            kit = Path(td) / 'kit'; kit.mkdir(); self.kit(kit); project = Path(td) / 'p'
            self.sdk.new_project(kit, project, 'demo', 'Demo', 'app')
            self.assertEqual(self.sdk.validate_project(kit, project), 'demo')
            self.assertTrue(self.sdk.is_app(project))
            self.assertNotIn('@PLUGIN', (project / 'app.c').read_text() + (project / 'plugin.ini').read_text())
            ini = (project / 'plugin.ini').read_text()
            (project / 'plugin.ini').write_text(ini.replace('min_framework=5', 'min_framework=8'))
            self.assertEqual(self.sdk.validate_project(kit, project), 'demo')
            for bad in ('4', '9', '08', ''):
                (project / 'plugin.ini').write_text(ini.replace('min_framework=5', 'min_framework=' + bad))
                with self.assertRaisesRegex(ValueError, 'min_framework=5 to 8'): self.sdk.validate_project(kit, project)

    def test_library_checked_against_the_services(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); (root / 'lib/app').mkdir(parents=True)
            (root / 'lib/app/symbols.txt').write_text('cfw_log 5\nmemcpy 5\ncfw_lock 7\ncfw_sound_want 8\n')
            for exported, undefined, needed, sysv, error in (
                    ({'cfw_app_query'}, {'cfw_log'}, [], True, None),
                    ({'cfw_app_query'}, {'cfw_log', 'cfw_lock'}, [], True, None),
                    ({'cfw_app_query'}, {'cfw_lock', 'cfw_sound_want'}, [], True, r'min_framework=7, but the app needs 8: cfw_sound_want \(8\)$'),
                    ({'cfw_app_query'}, {'cfw_log', 'fork'}, [], True, 'fork'),
                    ({'cfw_app_query', 'other'}, set(), [], True, 'export only'),
                    ({'cfw_app_query'}, set(), ['libc.so.6'], True, 'need no library'),
                    ({'cfw_app_query'}, set(), [], False, 'app.so')):
                self.sdk.app_symbols = lambda _: (exported, undefined, needed, sysv)
                if error is None: self.sdk.check_app(root, root / 'app.so', 7)
                else:
                    with self.assertRaisesRegex(ValueError, error): self.sdk.check_app(root, root / 'app.so', 7)


class AgentSdkValidationTests(unittest.TestCase):
    setUp = AgentSdkTests.setUp
    kit = AgentSdkTests.kit
    def test_inventory_modified_file(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);self.kit(root)
            (root/'templates/graphical/app.c').write_text('altered')
            with self.assertRaisesRegex(ValueError,'integrity'):self.sdk.integrity(root)

    def test_inventory_missing_file(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);self.kit(root)
            (root/'templates/graphical/app.c').unlink()
            with self.assertRaisesRegex(ValueError,'inventory'):self.sdk.integrity(root)

    def test_lock_full_manifest_change(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);kit=root/'kit';kit.mkdir();self.kit(kit)
            project=root/'project';self.sdk.new_project(kit,project,'demo','Demo')
            manifest=kit/'sdk.json';data=json.loads(manifest.read_text());data['version']='different'
            manifest.write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError,'lock mismatch'):self.sdk.validate_project(kit,project)

    def test_injection_names_rejected_without_creating_output(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);self.kit(root)
            for i,name in enumerate(('A\nB','A"B','A\\B','A;B','A#B','[plugin]','x'*61)):
                project=root/str(i)
                with self.assertRaises(ValueError):self.sdk.new_project(root,project,'demo',name)
                self.assertFalse(project.exists())

    def test_stale_source_and_binary_package_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);kit=root/'kit';kit.mkdir();self.kit(kit)
            project=root/'project';self.sdk.new_project(kit,project,'demo','Demo')
            out=project/'build/sh4';out.mkdir(parents=True)
            binaries={n:'binary '+n for n in ('module.so','renderer','recovery')}
            for n,data in binaries.items():(out/n).write_text(data)
            proof={'sdk_sha256':self.sdk.sha(kit/'sdk.json'),'sources':self.sdk.source_hashes(project),'binaries':{n:self.sdk.sha(out/n) for n in binaries}}
            self.sdk.write_json(out/'provenance.json',proof)
            (out/'renderer').write_text('altered')
            # Ignore ELF shape here: this regression targets provenance before packaging.
            self.sdk.elf_check=lambda *a:[]
            with self.assertRaisesRegex(ValueError,'Altered binary'):self.sdk.package(kit,project)
            (project/'app.c').write_text('changed')
            with self.assertRaisesRegex(ValueError,'Stale source'):self.sdk.package(kit,project)

    def test_png_contains_actual_pixels(self):
        import struct
        import zlib
        with tempfile.TemporaryDirectory() as td:
            path=Path(td)/'frame.png'
            self.sdk.png(path,2,1,b'\xff\0\0\0\xff\0')
            data=path.read_bytes();self.assertEqual(data[:8],b'\x89PNG\r\n\x1a\n')
            offset=8;raw=b''
            while offset<len(data):
                size=struct.unpack_from('>I',data,offset)[0];kind=data[offset+4:offset+8]
                if kind==b'IDAT':raw+=data[offset+8:offset+8+size]
                offset+=size+12
            self.assertEqual(zlib.decompress(raw),b'\0\xff\0\0\0\xff\0')

if __name__ == '__main__': unittest.main()
