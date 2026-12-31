"""Ejecuta el instalador USB real con rutas falsas (USB, HDD, flash, hbuser) y un
cfwtool compilado en host. mount/df se simulan; sysreboot solo deja constancia."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASH = shutil.which('sh') if os.name != 'nt' else 'C:/Program Files/Git/bin/bash.exe'


def msys(path):
    """Ruta usable dentro de PATH en Git Bash (C:/x -> /c/x; ':' separa PATH)."""
    p = Path(path).as_posix()
    if os.name == 'nt' and len(p) > 1 and p[1] == ':':
        p = '/' + p[0].lower() + p[2:]
    return p


@unittest.skipUnless(BASH and Path(BASH).exists() and shutil.which('gcc'), 'sh o gcc no disponibles')
class InstallerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        (ROOT / 'out/host').mkdir(parents=True, exist_ok=True)
        cls.tool = ROOT / 'out/host' / ('cfwtool-test-%d%s' % (os.getpid(), '.exe' if os.name == 'nt' else ''))
        subprocess.run(['gcc', '-std=c89', '-Wall', '-Werror', str(ROOT / 'src/tools/cfwtool.c'),
                        '-o', str(cls.tool)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tool.unlink()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=ROOT / 'out/host')
        t = Path(self.tmp.name)
        self.t = t
        self.usb, self.hdd, self.efs = t / 'usb', t / 'hdd/cicfw', t / 'efs'
        self.flash = self.efs / 'Hmi/data/ro/Plugins/CFW'
        self.alt = t / 'hbuser/f30/ro/Plugins'
        pay = self.usb / 'CFW'
        pay.mkdir(parents=True)
        for n, data in (('CFW.so', b'so1'), ('CFW.xml', b'<x/>'), ('CFW.manifest', b'<m><id>0</id></m>'),
                        ('runtime.so', b'rt1'), ('libcicfw-gfx.so', b'gfx1'),
                        ('LVGL-LICENCE.txt', b'MIT'), ('cfwdiagd', b'diag1'), ('cicfw-app', b'app1'),
                        ('pkg.sh', b'#!/bin/sh\n')):
            (pay / n).write_bytes(data)
        self.slot_payload()
        slots = (ROOT / 'packaging/hdd/slots.sh').read_text(encoding='utf-8')
        assert 'ROWS=/tmp/cfw_row_' in slots
        (pay / 'slots.sh').write_text(slots.replace('ROWS=/tmp/cfw_row_', 'ROWS="%s/row_"' % t.as_posix()), newline='\n')
        shutil.copyfile(self.tool, pay / 'cfwtool')
        (self.efs / 'Hmi/data/ro/Plugins').mkdir(parents=True)
        self.alt.mkdir(parents=True)
        bin_ = t / 'bin'
        bin_.mkdir()
        (bin_ / 'mount').write_text('#!/bin/sh\necho "mount $*" >> "%s"\n' % (t / 'mount.log').as_posix())
        (bin_ / 'df').write_text('#!/bin/sh\necho "Filesystem 1K-blocks Used Available Use% Mounted"\n'
                                 'for P; do :; done\n'
                                 'case "$P" in *efs*) F=${DF_FREE:-1050};; *) F=${HDD_FREE:-66000};; esac\n'
                                 'echo "/dev/fs0p3 168632 63973 $F 99% $P"\n')
        for n in ('mount', 'df'):
            (bin_ / n).chmod(0o755)
        script = (ROOT / 'packaging/installer/copie_scr.plain.sh').read_text(encoding='utf-8')
        script = script.replace('USB=/fs/usb0', 'USB="%s"' % self.usb.as_posix())
        script = script.replace('DIR=/mnt/hbdebug/cicfw', 'DIR="%s"' % self.hdd.as_posix())
        script = script.replace('EFS=/mnt/EFS_RO', 'EFS="%s"' % self.efs.as_posix())
        script = script.replace('@ABI@', '4')
        script = script.replace('HBUSER=/mnt/hbuser', 'HBUSER="%s/hbuser"' % t.as_posix())
        script = script.replace('HMI=/usr/Hmi/bin/HmiMain', 'HMI="%s/HmiMain"' % t.as_posix())
        script = script.replace('AAPROFILE=/mnt/hbdebug/aap', 'AAPROFILE="%s"' % t.as_posix())
        script = script.replace('MAN=/tmp/cfw_manifest', 'MAN="%s/cfw_manifest"' % t.as_posix())
        script = script.replace('V=/tmp/cfwtool', 'V="%s/cfwtool"' % t.as_posix())
        script = script.replace('WANT="$DIR/.slots"', 'WANT="%s/slots"' % t.as_posix())
        script = script.replace('PROG=/tmp/cfw_progress', 'PROG="%s/progress"' % t.as_posix())
        script = script.replace('SPL=/tmp/cfwsplash', 'SPL="%s/cfwsplash"' % t.as_posix())
        script = script.replace('SPLOWN=/tmp/cfwsplash.owner', 'SPLOWN="%s/splash.owner"' % t.as_posix())
        script = script.replace('PATH=/bin:', 'PATH="%s":/bin:' % msys(bin_), 1)
        script = script.replace('/bin/sync', 'sync')
        script = script.replace('sleep 4', ':').replace('sleep 2', ':')
        self.script = t / 'copie_scr.sh'
        self.script.write_text('rmdir() { return 127; }\n' + script, newline='\n')

    def tearDown(self):
        self.tmp.cleanup()

    def run_installer(self, **env):
        e = dict(os.environ, **env)
        r = subprocess.run([BASH, str(self.script)], env=e, capture_output=True, text=True)
        log = (self.usb / 'CFWINSTALL.TXT').read_text(errors='replace')
        return r.returncode, log

    def test_install_then_up_to_date(self):
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('PLUGIN_INSTALLED', log)
        self.assertIn('INSTALLED_REBOOTING', log)
        self.assertIn('BACKUP_NONE', log)
        self.assertEqual((self.flash / 'CFW.so').read_bytes(), b'so1')
        self.assertEqual((self.hdd / 'runtime.so').read_bytes(), b'rt1')
        self.assertEqual((self.hdd / 'libcicfw-gfx.so').read_bytes(), b'gfx1')
        self.assertEqual((self.hdd / 'cfwdiagd').read_bytes(), b'diag1')
        self.assertEqual((self.hdd / 'cicfw-app').read_bytes(), b'app1')
        self.assertFalse((self.hdd / 'libcicfw-lvgl8.so.1').exists())
        self.assertFalse((self.hdd / 'libcicfw-ui.so.1').exists())
        self.assertTrue((self.hdd / 'data').is_dir())
        self.assertTrue((self.alt / 'CFW/CFW.xml').is_file())
        self.assertFalse((self.alt / 'CFW/CFW.so').exists())
        self.assertFalse(list(self.flash.glob('.CFW.*.new')))
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('PLUGIN_SAME', log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)
        self.assertNotIn('sysreboot', log)

    def test_upgrade_preserves_legacy_ui(self):
        self.hdd.mkdir(parents=True,exist_ok=True)
        for name in ('libcicfw-lvgl8.so.1','libcicfw-ui.so.1'):
            (self.hdd/name).write_bytes(b'legacy')
        rc,log=self.run_installer()
        self.assertEqual(rc,0,log)
        for name in ('libcicfw-lvgl8.so.1','libcicfw-ui.so.1'):
            self.assertEqual((self.hdd/name).read_bytes(),b'legacy')

    def test_no_directories_under_tmp(self):
        # Car 2026-12-13: "mkdir: /tmp/cfwslots: Function not implemented".
        import re
        script = (ROOT / 'packaging/installer/copie_scr.plain.sh').read_text(encoding='utf-8')
        self.assertFalse(re.search(r'(mkdir|WANT=)[^\n]*/tmp/', script))

    def slot_payload(self):
        pay = self.usb / 'CFW'
        (pay / 'slot.xml').write_bytes(b'<p applicationType="@MENU@" text="@TITLE@"/>')
        (pay / 'slot.manifest').write_bytes(b'<name>@NAME@</name><id>0</id><file>Plugins/CFW/CFW.so</file>'
                                            b'<DescFile>entries/@NAME@.xml</DescFile>')

    def prepare_worker(self):
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        worker = (ROOT / 'packaging/hdd/pkg.sh').read_text(encoding='utf-8')
        worker = worker.replace('PATH=/bin:', 'PATH="%s":/bin:' % msys(self.t / 'bin'))
        worker = worker.replace('EFS=/mnt/EFS_RO', 'EFS="%s"' % self.efs.as_posix())
        worker = worker.replace('HBUSER=/mnt/hbuser', 'HBUSER="%s/hbuser"' % self.t.as_posix())
        worker = worker.replace('/tmp/cfw_menu_restart', '"$DIR/restart"')
        script = self.hdd / 'pkg.sh'
        script.write_text(worker, newline='\n')
        app = self.usb / 'plugins/demo'
        app.mkdir(parents=True)
        (app / 'plugin.ini').write_bytes(b'id=demo\nname=Demo\n')
        return script, app

    def app_payload(self, name, version, extra=''):
        app = self.usb / 'plugins' / name
        app.mkdir(parents=True, exist_ok=True)
        (app / 'plugin.ini').write_bytes(('[plugin]\r\nid=%s\r\nname=%s\r\nversion=%s\r\n%s' %
                                          (name, name, version, extra)).encode())
        (app / 'lib.so').write_bytes(version.encode())

    def installed_app(self, name, version):
        app = self.hdd / 'apps' / name
        (app / version).mkdir(parents=True)
        (app / 'active').write_bytes(version.encode() + b'\n')
        (app / version / 'plugin.ini').write_bytes(('id=%s\nname=%s\nversion=%s\n' % (name, name, version)).encode())

    def use_worker(self, edit=lambda s: s):
        worker = (ROOT / 'packaging/hdd/pkg.sh').read_text(encoding='utf-8')
        worker = worker.replace('PATH=/bin:', 'PATH="%s":/bin:' % msys(self.t / 'bin'))
        worker = worker.replace('EFS=/mnt/EFS_RO', 'EFS="%s"' % self.efs.as_posix())
        worker = worker.replace('HBUSER=/mnt/hbuser', 'HBUSER="%s/hbuser"' % self.t.as_posix())
        worker = worker.replace('/tmp/cfw_menu_restart', '"$DIR/restart"')
        (self.usb / 'CFW/pkg.sh').write_text(edit(worker), newline='\n')

    def test_installer_installs_new_apps_and_updates_older_ones(self):
        self.use_worker()
        have = {'old': '0.9.4', 'same': '1.0', 'newer': '0.10.0', 'abi': '1', 'text': '1-rc1'}
        usb = {'old': '0.10.0', 'same': '1.0', 'newer': '0.9.9', 'abi': '2', 'text': '1-rc2', 'fresh': '1.0',
               'gone': '2.0', 'future': '1.0'}
        for name, version in have.items():
            self.installed_app(name, version)
        for name, version in usb.items():
            self.app_payload(name, version, 'min_framework=9\r\n' if name in ('abi', 'future') else 'min_framework=4\r\n')
        (self.hdd / 'removed').mkdir()
        (self.hdd / 'removed/gone').write_bytes(b'')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        for line in ('APP_UPDATED old 0.9.4 -> 0.10.0', 'APP_SAME same 1.0', 'APP_KEPT newer 0.10.0 (USB 0.9.9)',
                     'APP_NEEDS_CFW abi 2', 'APP_KEPT text 1-rc1', 'APP_INSTALLED fresh 1.0',
                     'APP_REMOVED_BY_USER gone', 'APP_NEEDS_CFW future 1.0', 'INSTALLED_REBOOTING'):
            self.assertIn(line, log)
        apps = self.hdd / 'apps'
        self.assertEqual((apps / 'old/active').read_text().strip(), '0.10.0')
        self.assertEqual((apps / 'old/0.10.0/lib.so').read_bytes(), b'0.10.0')
        self.assertFalse((apps / 'old/0.9.4').exists())
        for name in ('same', 'newer', 'abi', 'text'):
            self.assertEqual((apps / name / 'active').read_text().strip(), have[name])
        self.assertEqual((apps / 'fresh/active').read_text().strip(), '1.0')
        self.assertEqual((apps / 'fresh/1.0/lib.so').read_bytes(), b'1.0')
        self.assertFalse((apps / 'gone').exists())
        self.assertFalse((apps / 'future').exists())
        self.assertFalse((self.hdd / 'pkg.lock').exists())
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('APP_SAME old 0.10.0', log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)

    def test_removed_app_stays_away_until_the_user_installs_it(self):
        self.use_worker()
        self.app_payload('demo', '1.0')
        rc, log = self.run_installer()
        self.assertIn('APP_INSTALLED demo 1.0', log)
        worker = (self.hdd / 'pkg.sh').as_posix()
        self.assertEqual(subprocess.run([BASH, worker, 'remove', 'demo'], cwd=self.hdd).returncode, 0)
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('APP_REMOVED_BY_USER demo', log)
        self.assertFalse((self.hdd / 'apps/demo').exists())
        source = (self.usb / 'plugins/demo').as_posix()
        self.assertEqual(subprocess.run([BASH, worker, 'install', source, 'demo', '1.0'], cwd=self.hdd).returncode, 0)
        self.assertFalse((self.hdd / 'removed/demo').exists())
        self.app_payload('demo', '1.1')
        rc, log = self.run_installer()
        self.assertIn('APP_UPDATED demo 1.0 -> 1.1', log)

    def test_failed_new_app_does_not_stop_the_installer(self):
        self.use_worker(lambda s: s.replace('    phase verify', '    echo bad > "$dir/$ver.tmp/lib.so"\n    phase verify'))
        self.app_payload('demo', '1.0')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('APP_INSTALL_FAILED demo 1.0', log)
        self.assertIn('error install demo verify', log)
        self.assertIn('PLUGIN_INSTALLED', log)
        self.assertFalse((self.hdd / 'apps/demo/active').exists())

    def test_failed_app_update_keeps_previous(self):
        self.use_worker(lambda s: s.replace('    phase verify', '    echo bad > "$dir/$ver.tmp/lib.so"\n    phase verify'))
        self.installed_app('demo', '1.0')
        self.app_payload('demo', '1.1')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('APP_UPDATE_FAILED demo 1.0', log)
        self.assertIn('error install demo verify', log)
        self.assertEqual((self.hdd / 'apps/demo/active').read_text().strip(), '1.0')
        self.assertTrue((self.hdd / 'apps/demo/1.0/plugin.ini').is_file())
        self.assertIn('PLUGIN_INSTALLED', log)

    def test_bad_copy_does_not_activate(self):
        script, app = self.prepare_worker()
        (app / 'data').mkdir()
        (app / 'data/table').write_bytes(b'original')
        script.write_text(script.read_text().replace('    phase verify',
            '    echo corrupt > "$dir/$ver.tmp/data/table"\n    phase verify'), newline='\n')
        r = subprocess.run([BASH, script.as_posix(), 'install', app.as_posix(), 'demo', '1'], cwd=self.hdd)
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual((self.hdd / 'pkg.status').read_text().strip(), 'error install demo verify')
        self.assertFalse((self.hdd / 'apps/demo/active').exists())
        self.assertFalse((self.hdd / 'pkg.lock').exists())

    def test_worker_updates_menu_without_usb(self):
        script, app = self.prepare_worker()
        subprocess.run([BASH, script.as_posix(), 'install', app.as_posix(), 'demo', '1'], cwd=self.hdd, check=True)
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(), b'R00=demo\n')
        self.assertTrue((self.hdd / 'entries/R00.xml').is_file())
        self.assertFalse((self.hdd / 'restart').exists(), 'the manifests were already there')
        self.assertEqual((self.hdd / 'pkg.status').read_text().strip(), 'ok install demo 1')
        self.assertFalse((self.hdd / 'pkg.lock').exists())
        for name in ('pkg.log', 'menu.log', 'pkg.err'):
            self.assertFalse((self.hdd / name).exists())
        (self.hdd / 'logs.on').touch()
        self.usb.rename(self.t / 'disconnected')
        subprocess.run([BASH, script.as_posix(), 'remove', 'demo'], cwd=self.hdd, check=True)
        self.assertIn('remove demo sync', (self.hdd / 'pkg.log').read_text())
        self.assertTrue((self.hdd / 'menu.log').exists())
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(), b'')
        self.assertFalse((self.hdd / 'entries/R00.xml').exists())
        self.assertTrue((self.flash.parent / 'R00/R00.manifest').is_file())
        self.assertTrue((self.alt / 'R00/R00.manifest').is_file())
        self.assertFalse((self.hdd / 'restart').exists())

    def test_worker_restarts_only_for_a_new_title(self):
        script, app = self.prepare_worker()
        other = self.usb / 'plugins/other'
        other.mkdir()
        (other / 'plugin.ini').write_bytes(b'id=other\nname=Other\n')
        def run(*a): subprocess.run([BASH, script.as_posix(), *a], cwd=self.hdd, check=True)
        routes = lambda: sorted((self.hdd / 'routes.ini').read_text().split())
        restart = self.hdd / 'restart'
        run('install', app.as_posix(), 'demo', '1')
        run('install', app.as_posix(), 'demo', '2')
        run('remove', 'demo')
        run('install', other.as_posix(), 'other', '1')
        self.assertEqual(routes(), ['R01=other'])
        run('install', app.as_posix(), 'demo', '2')
        self.assertEqual(routes(), ['R00=demo', 'R01=other'])
        self.assertFalse(restart.exists())
        (app / 'plugin.ini').write_bytes(b'id=demo\nname=Demo 3\n')
        run('install', app.as_posix(), 'demo', '3')
        self.assertEqual(routes(), ['R00=demo', 'R01=other'])
        self.assertTrue(restart.exists())

    def test_worker_asks_for_a_restart_when_a_manifest_is_missing(self):
        script, app = self.prepare_worker()
        (self.flash.parent / 'R00/R00.manifest').chmod(0o666)  # Windows does not remove read-only files
        shutil.rmtree(self.flash.parent / 'R00')
        subprocess.run([BASH, script.as_posix(), 'install', app.as_posix(), 'demo', '1'], cwd=self.hdd, check=True)
        self.assertTrue((self.hdd / 'restart').exists())
        self.assertTrue((self.flash.parent / 'R00/R00.manifest').is_file())

    def test_slots_follow_plugin_menu(self):
        self.slot_payload()
        app = self.hdd / 'apps/n57-monitor'
        (app / '0.2.13').mkdir(parents=True)
        (app / 'active').write_bytes(b'0.2.13\n')
        (app / '0.2.13/plugin.ini').write_bytes(
            b'[plugin]\r\nid=n57-monitor\r\nname=N57 & Co\r\nmenu=VehicleInformation\r\n')
        usb = self.usb / 'plugins/lvgl-demo'
        usb.mkdir(parents=True)
        (usb / 'plugin.ini').write_bytes(b'[plugin]\nid=lvgl-demo\nname=LVGL demo\n')
        dup = self.usb / 'plugins/n57-monitor'
        dup.mkdir(parents=True)
        (dup / 'plugin.ini').write_bytes(b'[plugin]\nid=n57-monitor\nname=Other\nmenu=Radio\n')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('SLOTS_INSTALLED', log)
        plug = self.efs / 'Hmi/data/ro/Plugins'
        self.assertEqual((self.hdd / 'entries/R00.xml').read_bytes(),
                         b'<p applicationType="VehicleInformation" text="N57 &amp; Co"/>')
        self.assertEqual(sorted(x.name for x in (plug / 'R00').iterdir()), ['R00.manifest'])
        self.assertEqual(sorted(x.name for x in plug.iterdir() if x.name != 'CFW'), ['R%02d' % i for i in range(16)])
        self.assertFalse((self.hdd / 'entries/R01.xml').exists())
        demo = self.hdd / 'apps/z-demo'
        shutil.copytree(usb, demo / '1')
        (demo / 'active').write_bytes(b'1\n')
        rc, log = self.run_installer()
        self.assertEqual((self.hdd / 'entries/R01.xml').read_bytes(),
                         b'<p applicationType="Multimedia" text="LVGL demo"/>')
        self.assertFalse((plug / 'R01/R01.so').exists())
        self.assertIn(b'Plugins/CFW/CFW.so', (plug / 'R01/R01.manifest').read_bytes())
        self.assertIn(b'entries/R01.xml', (plug / 'R01/R01.manifest').read_bytes())
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(), b'R00=n57-monitor\nR01=lvgl-demo\n')
        self.assertTrue((self.alt / 'R00/R00.manifest').is_file())
        self.assertFalse((self.alt / 'R00/R00.xml').exists())
        self.assertFalse((self.alt / 'R00/R00.so').exists())
        rc, log = self.run_installer()
        self.assertIn('SLOTS_SAME', log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)
        shutil.rmtree(demo)
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('ENTRY_XML_REMOVED R01', log)
        self.assertIn('SLOTS_SAME', log)
        self.assertFalse((self.hdd / 'entries/R01.xml').exists())
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(), b'R00=n57-monitor\n')
        (self.usb / 'CFW/uninstall').write_bytes(b'')
        rc, log = self.run_installer()
        self.assertIn('SLOT_REMOVED R00', log)
        self.assertFalse((plug / 'R00').exists())

    def add_app(self, name, menu='Multimedia'):
        app = self.hdd / 'apps' / name
        (app / '1').mkdir(parents=True)
        (app / 'active').write_bytes(b'1\n')
        (app / '1/plugin.ini').write_bytes(('id=%s\nname=%s\nmenu=%s\n' % (name, name, menu)).encode())
        return app

    def test_entry_numbers_are_kept(self):
        for name in ('m-one', 'm-two', 'm-three'): self.add_app(name)
        self.run_installer()
        self.assertEqual((self.hdd / 'routes.ini').read_text(), 'R00=m-one\nR01=m-three\nR02=m-two\n')
        shutil.rmtree(self.hdd / 'apps/m-three')
        self.add_app('a-first')
        self.run_installer()
        self.assertEqual(sorted((self.hdd / 'routes.ini').read_text().split()), ['R00=m-one', 'R02=m-two', 'R03=a-first'],
                         'the menu still has the title of m-three in R01')
        self.assertIn(b'text="a-first"', (self.hdd / 'entries/R03.xml').read_bytes())
        for row in self.t.glob('row_*'): row.unlink()  # restart
        self.add_app('b-second')
        self.run_installer()
        self.assertIn('R01=b-second', (self.hdd / 'routes.ini').read_text())
        self.assertIn(b'text="m-two"', (self.hdd / 'entries/R02.xml').read_bytes())

    def test_low_flash_only_gets_the_used_manifests(self):
        self.add_app('one')
        rc, log = self.run_installer(DF_FREE='80')
        self.assertEqual(rc, 0, log)
        self.assertIn('EFS_LOW_ONLY_USED_SLOTS', log)
        plug = self.efs / 'Hmi/data/ro/Plugins'
        self.assertEqual(sorted(x.name for x in plug.iterdir()), ['CFW', 'R00'])

    def test_stale_empty_r02_without_shell_rmdir(self):
        for name in ('bmw-diagnostics', 'n57-monitor'):
            app = self.hdd / 'apps' / name
            (app / '1').mkdir(parents=True)
            (app / 'active').write_bytes(b'1\n')
            (app / '1/plugin.ini').write_bytes(('id=%s\nname=%s\nmenu=VehicleInformation\n' % (name, name)).encode())
        for base in (self.flash.parent, self.alt):
            (base / 'R02').mkdir()
        rc, log = self.run_installer(DF_FREE='80')
        self.assertEqual(rc, 0, log)
        self.assertIn('SLOT_REMOVED R02', log)
        for base in (self.flash.parent, self.alt):
            self.assertFalse((base / 'R02').exists())
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(), b'R00=bmw-diagnostics\nR01=n57-monitor\n')
        rc, log = self.run_installer(DF_FREE='80')
        self.assertEqual(rc, 0, log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)

    def ids(self, base):
        import re
        return [int(re.search(rb'<id>(\d+)</id>', (base / n / (n + '.manifest')).read_bytes()).group(1))
                for n in ['CFW'] + ['R%02d' % i for i in range(16)]]

    def test_connector_ids_by_hmi_build(self):
        # The build string sits across a read block; other text looks like one.
        def hmi(build):
            (self.t / 'HmiMain').write_bytes(b'B0909-500-0920 B' + b'\0' * (65536 - 26) + build + b' Build 84 - Rev')
        self.add_app('one')
        for build in (b'B1009-500-1019C', b'B1107-501-1123L', b'B1008-515-0831B', b'B0903-500-0846A'):
            hmi(build)
            rc, log = self.run_installer()
            self.assertEqual(rc, 0, log)
            self.assertIn('HMI_BUILD %s (file) CONNECTOR 0' % build.decode(), log)
            self.assertEqual(self.ids(self.flash.parent), [0] * 17)
        for build in (b'B0909-500-0920E', b'B1003-500-0947B'):
            hmi(build)
            rc, log = self.run_installer()
            self.assertEqual(rc, 0, log)
            self.assertIn('HMI_BUILD %s (file) CONNECTOR 138' % build.decode(), log)
            self.assertEqual(self.ids(self.flash.parent), list(range(138, 155)))
            self.assertEqual(self.ids(self.alt), list(range(138, 155)))
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)
        self.assertEqual((self.hdd / 'menu/connector').read_text().strip(), '138')
        self.assertFalse(list((self.t / 'slots').glob('*.id0')))

    def test_connector_txt_and_unknown_build(self):
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('HMI_BUILD ? (none) CONNECTOR 138', log)
        self.assertIn('HMI_FILE ', log)
        self.assertEqual(self.ids(self.flash.parent), list(range(138, 155)))
        (self.usb / 'CFW/connector.txt').write_bytes(b'200\r\n')
        rc, log = self.run_installer()
        self.assertEqual(self.ids(self.flash.parent), list(range(200, 217)))
        (self.usb / 'CFW/connector.txt').write_bytes(b'abc')
        rc, log = self.run_installer()
        self.assertIn('CONNECTOR_IGNORED', log)
        self.assertEqual(self.ids(self.flash.parent), list(range(200, 217)))  # the ids it had stay

    def test_build_without_the_hmi_file(self):
        (self.t / 'HmiMain').write_bytes(b'nothing here')
        dsp = self.efs / 'DSP/DM642/dvd_dm642.bin'
        dsp.parent.mkdir(parents=True)
        profile = self.t / 'hmi_profile.txt'
        for size, text, line, first in (
                (2363004, None, '? (dsp_newer) CONNECTOR 0', 0), (2026684, None, '? (none) CONNECTOR 138', 138),
                (2896756, None, '? (none) CONNECTOR 138', 138), (2363004, 'UNKNOWN x\n', '? (dsp_newer) CONNECTOR 0', 0),
                (2896756, 'B1107-501-1123L Build 32\n', 'B1107-501-1123L (androidauto) CONNECTOR 0', 0),
                (2896756, 'B0909-500-0920E Build 84\n', 'B0909-500-0920E (androidauto) CONNECTOR 138', 138)):
            with open(dsp, 'wb') as f:
                f.truncate(size)
            profile.write_text(text, newline='') if text else profile.unlink(missing_ok=True)
            rc, log = self.run_installer()
            self.assertEqual(rc, 0, log)
            self.assertIn('HMI_BUILD ' + line, log)
            self.assertEqual(self.ids(self.flash.parent)[0], first)
        self.assertIn('no build in 12 bytes', log)

    def plugin(self, name, ident, base=None, file=None):
        folder = (base or self.flash.parent) / name
        folder.mkdir(parents=True, exist_ok=True)
        # The service has an id too: only the one of the connector counts.
        (folder / ((file or name) + '.manifest')).write_bytes(
            b'<plugin><services><id>150</id></services><pluginAppConnector>\r\n<type>MOST</type>\r\n'
            b'<id> %d </id></pluginAppConnector></plugin>' % ident)

    def install_2009(self):
        (self.t / 'HmiMain').write_bytes(b'\0B0909-500-0920E Build 84 - Rev')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        flash = self.ids(self.flash.parent)
        self.assertEqual(flash, self.ids(self.alt))
        self.assertEqual(flash, list(range(flash[0], flash[0] + 17)))
        return flash[0], log

    def test_connector_ids_avoid_the_installed_plugins(self):
        self.plugin('A4AApp', 124)
        self.plugin('PIM', 5)
        self.plugin('AAP', 136, file='AAPlugin')
        self.plugin('AAP', 136, self.alt, 'AAPlugin')
        self.plugin('CarPlay', 137)
        first, log = self.install_2009()
        self.assertEqual(first, 138, log)
        for line in ('PLUGIN_ID 124 A4AApp', 'PLUGIN_ID 5 PIM', 'PLUGIN_ID 136 AAP', 'PLUGIN_ID 137 CarPlay'):
            self.assertEqual(log.count(line), 1, log)
        self.assertNotIn('CONNECTOR_IN_USE', log)
        # A plugin installed later inside the range moves CFW, never the plugin.
        self.plugin('Other', 140)
        first, log = self.install_2009()
        self.assertEqual(first, 141, log)
        self.assertIn('CONNECTOR_IN_USE 140 Other', log)
        self.assertIn(b'<id> 140 </id>', (self.flash.parent / 'Other/Other.manifest').read_bytes())
        # Its place stays the same afterwards, also when 138 is free again.
        shutil.rmtree(self.flash.parent / 'Other')
        first, log = self.install_2009()
        self.assertEqual(first, 141, log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)

    def fill_connector_ids(self):
        for i in range(138, 255, 16):
            self.plugin('P%d' % i, i)

    def files(self):
        return {p: p.read_bytes() for root in (self.hdd, self.efs, self.t / 'hbuser') for p in root.rglob('*') if p.is_file()}

    def test_connector_ids_with_a_profile_plugin_and_no_free_range(self):
        self.plugin('Hdd', 154, self.alt)
        first, log = self.install_2009()
        self.assertEqual(first, 155, log)
        self.fill_connector_ids()
        (self.usb / 'CFW/runtime.so').write_bytes(b'rt2')
        (self.usb / 'CFW/CFW.so').write_bytes(b'so2')
        before = self.files()
        (self.t / 'mount.log').unlink()
        rc, log = self.run_installer()
        self.assertEqual(rc, 86, log)
        self.assertIn('CONNECTOR_NO_FREE_RANGE', log)
        self.assertNotIn('INSTALLED_REBOOTING', log)
        self.assertEqual(self.files(), before)
        self.assertFalse((self.t / 'mount.log').exists())

    def test_connector_txt_wins_and_newer_builds_only_list(self):
        self.plugin('CarPlay', 137)
        (self.usb / 'CFW/connector.txt').write_bytes(b'130')
        first, log = self.install_2009()
        self.assertEqual(first, 130, log)
        self.assertIn('CONNECTOR_CLASH 137 CarPlay', log)
        (self.usb / 'CFW/connector.txt').unlink()
        self.assertEqual(self.install_2009()[0], 138)
        (self.t / 'HmiMain').write_bytes(b'\0B1107-501-1123L Build 84 - Rev')
        rc, log = self.run_installer()
        self.assertIn('PLUGIN_ID 137 CarPlay', log)
        self.assertIn('HMI_BUILD B1107-501-1123L (file) CONNECTOR 0', log)
        self.assertEqual(self.ids(self.flash.parent), [0] * 17)

    def test_slots_skipped_when_flash_full(self):
        self.slot_payload()
        usb = self.usb / 'plugins/lvgl-demo'
        usb.mkdir(parents=True)
        (usb / 'plugin.ini').write_bytes(b'[plugin]\nid=lvgl-demo\nname=LVGL demo\n')
        shutil.copytree(usb, self.hdd / 'apps/lvgl-demo/1')
        (self.hdd / 'apps/lvgl-demo/active').write_bytes(b'1\n')
        rc, log = self.run_installer(DF_FREE='65')
        self.assertEqual(rc, 88, log)
        self.assertIn('SLOT_SYNC_FAILED', log)
        self.assertNotIn('UP_TO_DATE_NO_REBOOT', log)
        self.assertNotIn('INSTALLED_REBOOTING', log)
        self.assertIn('EFS_FULL_NO_SLOTS', log)
        self.assertFalse((self.efs / 'Hmi/data/ro/Plugins/R00').exists())
        self.assertIn('PLUGIN_INSTALLED', log)

    def test_more_than_four_entries(self):
        names = ['app-%d' % i for i in range(6)]
        for name in names:
            app = self.hdd / 'apps' / name
            (app / '1').mkdir(parents=True)
            (app / 'active').write_bytes(b'1\n')
            (app / '1/plugin.ini').write_bytes(('id=%s\nname=%s\n' % (name, name)).encode())
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertNotIn('SLOT_LIMIT', log)
        plug = self.efs / 'Hmi/data/ro/Plugins'
        for i in range(6):
            r = 'R%02d' % i
            self.assertEqual(sorted(x.name for x in (plug / r).iterdir()), [r + '.manifest'])
            self.assertTrue((self.hdd / 'entries' / (r + '.xml')).is_file())
        self.assertEqual((self.hdd / 'routes.ini').read_bytes(),
                         ''.join('R%02d=%s\n' % (i, n) for i, n in enumerate(names)).encode())

    def test_old_flash_entry_migrates_to_manifest(self):
        app = self.hdd / 'apps/demo'
        (app / '1').mkdir(parents=True)
        (app / 'active').write_bytes(b'1\n')
        (app / '1/plugin.ini').write_bytes(b'id=demo\nname=Demo\n')
        old = self.efs / 'Hmi/data/ro/Plugins/R00'
        old.mkdir()
        for ext in ('so', 'xml', 'manifest'):
            (old / ('R00.' + ext)).write_bytes(b'old')
        (self.alt / 'R00').mkdir()
        (self.alt / 'R00/R00.xml').write_bytes(b'old')
        self.hdd.mkdir(parents=True, exist_ok=True)
        (self.hdd / 'menu').mkdir()
        (self.hdd / 'menu/R01.so').write_bytes(b'old')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('SLOTS_INSTALLED', log)
        self.assertEqual(sorted(x.name for x in old.iterdir()), ['R00.manifest'])
        self.assertIn(b'Plugins/CFW/CFW.so', (old / 'R00.manifest').read_bytes())
        self.assertFalse((self.alt / 'R00/R00.xml').exists())
        self.assertTrue((self.hdd / 'entries/R00.xml').is_file())
        self.assertFalse((self.hdd / 'menu/R01.so').exists())
        rc, log = self.run_installer()
        self.assertIn('SLOTS_SAME', log)
        self.assertIn('UP_TO_DATE_NO_REBOOT', log)

    def test_update_backs_up_old_flash(self):
        self.run_installer()
        (self.usb / 'CFW/CFW.so').write_bytes(b'so2')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('BACKUP_SAVED CFWBACKUP/1', log)
        self.assertEqual((self.usb / 'CFWBACKUP/1/CFW.so').read_bytes(), b'so1')
        self.assertEqual((self.flash / 'CFW.so').read_bytes(), b'so2')

    def test_logs_only_exports_any_plugin_without_installing(self):
        source = self.hdd / 'logs'
        for plugin in ('example-one', 'other-plugin'):
            (source / plugin).mkdir(parents=True)
            (source / plugin / 'plugin.log').write_text(plugin)
            (source / plugin / 'ignored.log').write_text('legacy trace')
        (source / 'framework.log').write_text('framework')
        (source / 'example-one/plugin.log.1').write_text('older')
        (self.usb / 'CFW/logs_only').touch()
        (self.usb / 'CFW/cfwtool').unlink()

        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertFalse(self.flash.exists())
        self.assertFalse((self.hdd / 'runtime.so').exists())
        destination = self.usb / 'CFWLOGS'
        self.assertEqual({p.relative_to(destination).as_posix() for p in destination.rglob('*.log*')},
                         {'framework.log', 'example-one/plugin.log', 'example-one/plugin.log.1', 'other-plugin/plugin.log'})
        self.assertEqual((destination / 'example-one/plugin.log').read_text(), 'example-one')

        (source / 'example-one/plugin.log').write_text('next capture')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertEqual((destination / 'example-one/plugin.log').read_text(), 'next capture')
        self.assertFalse(list(destination.rglob('*.new')))

    def test_runtime_only_change_reboots_without_flash_write(self):
        self.run_installer()
        (self.usb / 'CFW/runtime.so').write_bytes(b'rt2')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('PLUGIN_SAME', log)
        self.assertIn('INSTALLED_REBOOTING', log)
        self.assertEqual((self.hdd / 'runtime.so').read_bytes(), b'rt2')

    def test_flash_full_changes_nothing(self):
        rc, log = self.run_installer(DF_FREE='10')
        self.assertEqual(rc, 87, log)
        self.assertIn('EFS_FULL_NO_CHANGE', log)
        self.assertFalse(self.flash.exists())

    def test_hdd_full_changes_nothing(self):
        rc, log = self.run_installer(HDD_FREE='0')
        self.assertEqual(rc, 89, log)
        self.assertIn('HDD_FULL_NO_CHANGE', log)
        self.assertFalse((self.hdd / 'runtime.so').exists())
        self.assertFalse((self.hdd / 'runtime.so.new').exists())
        self.assertFalse(self.flash.exists())
        self.assertFalse((self.t / 'mount.log').exists())

    def test_hdd_full_does_not_stop_an_up_to_date_cic(self):
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        rc, log = self.run_installer(HDD_FREE='0')
        self.assertEqual(rc, 0, log)
        self.assertIn('NEED_KB 0', log)

    def test_uninstall_keeps_apps(self):
        self.run_installer()
        (self.hdd / 'apps/x').mkdir(parents=True)
        (self.hdd / 'runtime.log').write_text('hola')
        (self.usb / 'CFW/uninstall').write_text('')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('FLASH_REMOVED', log)
        self.assertIn('LOG_COPIED runtime.log', log)
        self.assertEqual((self.usb / 'CFWBACKUP/1/CFW.so').read_bytes(), b'so1')
        self.assertFalse(self.flash.exists())
        self.assertFalse((self.alt / 'CFW').exists())
        self.assertFalse((self.hdd / 'runtime.so').exists())
        self.assertFalse((self.hdd / 'libcicfw-lvgl8.so.1').exists())
        self.assertFalse((self.hdd / 'libcicfw-ui.so.1').exists())
        self.assertFalse((self.hdd / 'LVGL-LICENCE.txt').exists())
        self.assertTrue((self.hdd / 'apps/x').is_dir())
        self.assertIn('UNINSTALLED_REBOOTING', log)

    def test_uninstall_apps(self):
        self.run_installer()
        (self.hdd / 'apps/x').mkdir(parents=True)
        (self.usb / 'CFW/uninstall').write_text('')
        (self.usb / 'CFW/uninstall_apps').write_text('')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertFalse(self.hdd.exists())

    def add_fake_splash(self, leave_owner=False):
        # Falso cicfw-gfx: anota argumentos y cada lÃ­nea de progreso; sale con 100/ERR.
        log = (self.t / 'splash.log').as_posix()
        own = 'echo x > "$4";' if leave_owner else ''
        (self.usb / 'CFW/cfwsplash').write_text(
            '#!/bin/sh\n'
            'if [ "$1" = --restore ]; then echo "restore $2" >> "%s"; rm -f "$2"; exit 0; fi\n'
            'echo "args $*" >> "%s"; %s\n'
            'last=; i=0\n'
            'while [ $i -lt 200 ]; do i=$((i+1))\n'
            ' l=$(cat "$2" 2>/dev/null); [ "$l" != "$last" ] && [ -n "$l" ] && { echo "p $l" >> "%s"; last=$l; }\n'
            ' case "$l" in 100*|ERR*) exit 0;; esac; sleep 0.05; done\n' % (log, log, own, log),
            newline='\n')

    def test_splash_shows_progress_and_finishes(self):
        self.add_fake_splash()
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('SPLASH_STARTED', log)
        slog = (self.t / 'splash.log').read_text()
        self.assertIn('args --progress', slog)
        self.assertIn('p 100 HECHO - REINICIANDO CIC / DONE - RESTARTING CIC', slog)
        self.assertNotIn('restore', slog)

    def test_splash_error_and_restore(self):
        self.add_fake_splash(leave_owner=True)
        rc, log = self.run_installer(DF_FREE='10')
        self.assertEqual(rc, 87, log)
        slog = (self.t / 'splash.log').read_text()
        self.assertIn('p ERR ERROR 87', slog)
        self.assertIn('restore', slog)
        self.assertIn('SPLASH_RESTORED', (self.usb / 'CFWINSTALL.TXT').read_text())

    def test_interrupted_worker_closes_the_flash(self):
        script, app = self.prepare_worker()
        (self.flash.parent / 'R00/R00.manifest').chmod(0o666)
        shutil.rmtree(self.flash.parent / 'R00')
        slots = self.hdd / 'menu/slots.sh'
        text = slots.read_text()
        self.assertEqual(text.count('\n  OK=1\n'), 1)
        slots.write_text(text.replace('\n  OK=1\n', '\n  exit 143\n'), newline='\n')
        (self.t / 'mount.log').unlink()
        r = subprocess.run([BASH, script.as_posix(), 'install', app.as_posix(), 'demo', '1'], cwd=self.hdd)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.mounts(), ['-uw', '-ur'])
        self.assertFalse((self.hdd / 'pkg.lock').exists())

    def mounts(self):
        return [line.split()[1] for line in (self.t / 'mount.log').read_text().splitlines()]

    def test_uninstall_asked_with_a_folder_or_txt(self):
        self.run_installer()
        (self.hdd / 'apps/x').mkdir(parents=True)
        (self.usb / 'CFW/uninstall').mkdir()
        (self.usb / 'CFW/uninstall_apps.txt').write_text('')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertFalse(self.hdd.exists())

    def test_uninstaller_stick(self):
        self.run_installer()
        (self.hdd / 'apps/x').mkdir(parents=True)
        other = self.flash.parent / 'AAPlugin'
        other.mkdir()
        (other / 'AAPlugin.so').write_bytes(b'aa')
        build = (ROOT / 'tools/build.py').read_text(encoding='utf-8')
        needs = eval(re.search(r'^UNINSTALL_NEEDS = (.+)$', build, re.M).group(1))
        for p in (self.usb / 'CFW').iterdir():
            if 'CFW/' + p.name not in needs:
                p.unlink()
        for name in ('uninstall', 'uninstall_apps'):
            (self.usb / 'CFW' / name).write_text('x')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('UNINSTALLED_REBOOTING', log)
        self.assertNotIn('FAIL', log)
        self.assertFalse(self.flash.exists())
        self.assertFalse(self.hdd.exists())
        self.assertEqual([p.name for p in self.flash.parent.iterdir()], ['AAPlugin'])
        rc, log = self.run_installer()                      # the stick inserted again
        self.assertEqual(rc, 0, log)
        self.assertIn('NOTHING_TO_UNINSTALL', log)

    def test_uninstall_opens_the_flash_once(self):
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        (self.t / 'mount.log').unlink()
        (self.usb / 'CFW/uninstall').write_text('')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('FLASH_REMOVED', log)
        self.assertIn('SLOT_REMOVED R15', log)
        self.assertEqual(self.mounts(), ['-uw', '-ur'])

    def test_interrupted_while_the_flash_is_open(self):
        text = self.script.read_text()
        cut = 'mkdir -p "$TARGET" || OK=0'
        self.assertEqual(text.count(cut), 1)
        self.script.write_text(text.replace(cut, 'kill -TERM $$; ' + cut), newline='\n')
        rc, log = self.run_installer()
        self.assertEqual(rc, 143, log)
        self.assertIn('FLASH_CLOSED', log)
        self.assertEqual(self.mounts(), ['-uw', '-ur'])

    def test_stick_with_another_number(self):
        text = self.script.read_text()
        text = text.replace('USB="%s"' % self.usb.as_posix(), 'USB="%s/none"' % self.t.as_posix(), 1)
        self.script.write_text(text.replace('/fs/usb1', '"%s"' % self.usb.as_posix(), 1), newline='\n')
        rc, log = self.run_installer()
        self.assertEqual(rc, 0, log)
        self.assertIn('PLUGIN_INSTALLED', log)

    def test_no_payload_does_nothing(self):
        shutil.rmtree(self.usb / 'CFW')
        rc, _ = subprocess.run([BASH, str(self.script)], capture_output=True).returncode, None
        self.assertEqual(rc, 0)
        self.assertFalse((self.usb / 'CFWINSTALL.TXT').exists())


if __name__ == '__main__':
    unittest.main()
