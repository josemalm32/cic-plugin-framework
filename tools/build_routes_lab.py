"""Build a self-contained menu experiment for a disposable IDEmu snapshot."""
import argparse
import configparser
import hashlib
import json
from pathlib import Path
import re
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from build import (ROOT, Tool, CFLAGS, CXXFLAGS, RUNTIME_SOURCES, PROVIDERS,
                   stub_lib, link, check_elf)

FLASH = ROOT / 'packaging/flash'
HDD = '/mnt/hbdebug/cicfw'
MENUS = {'Apps', 'Settings', 'Multimedia', 'VehicleInformation', 'Navigation',
         'Radio', 'Phone', 'OnlineServices', 'Addressbook'}


def routes(paths):
    result = [('CFS', 'Settings', 'Ajustes CFW', '@settings')]
    seen = set()
    for path in paths:
        ini = configparser.ConfigParser(interpolation=None)
        ini.read_string(path.read_text(encoding='utf-8-sig'))
        plugin = ini['plugin']
        key, title = plugin['id'], plugin['name']
        menu = plugin.get('menu', 'Apps')
        if not re.fullmatch('[a-z0-9-]{1,31}', key) or key in seen:
            raise ValueError(f'Invalid or repeated ID in {path}')
        seen.add(key)
        if menu not in MENUS or not 1 <= len(title.encode()) <= 31 or not title.isprintable():
            raise ValueError(f'Invalid menu or name in {path}')
        if menu == 'Apps':
            menu = 'Multimedia'
        result.append((f'R{len(result)-1:02d}', menu, title, key))
    return result


def descriptor(menu, title):
    root = ET.parse(FLASH / 'CFW.xml').getroot()
    app = root.find('pluginApp')
    app.set('applicationType', menu)
    app.set('text', title)
    for state in app.find('hmiStates'):
        if state.get('text') == 'Apps':
            state.set('text', title)
    return b'<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(root, encoding='utf-8') + b'\n'


def build(work, entries):
    t = Tool()
    libs = [stub_lib(t, work, lib, names) for lib, names in PROVIDERS.items()]

    def compile_c(src):
        obj = work / (Path(src).stem + '.o')
        t.run('ntosh-gcc-3.3.5', CFLAGS + ['-DCF_ROUTES', '-c', ROOT / src, '-o', obj])
        return obj

    rt = link(t, work / 'routes.so', 'routes.so', [compile_c(s) for s in RUNTIME_SOURCES], [])
    errors = check_elf.check_runtime(rt)
    files = {HDD + '/routes.so': rt.read_bytes(),
             HDD + '/pkg.sh': (ROOT / 'packaging/hdd/pkg.sh').read_bytes().replace(b'\r\n', b'\n')}
    common = [compile_c(s) for s in ('src/bootstrap/loader.c', 'src/runtime/input.c',
                                     'src/bootstrap/input_map.c',
                                     'src/bootstrap/input_parcel.c')]
    for name, menu, title, target in entries:
        obj = work / (name + '.o')
        config = work / (name + '.h')
        config.write_text('#define CF_TARGET "' + target + '"\n'
                          '#define CF_RUNTIME_PATH "' + HDD + '/routes.so"\n', encoding='ascii')
        t.run('ntosh-g++-3.3.5', CXXFLAGS + ['-DCF_ROUTES', '-include', config,
              '-c', ROOT / 'src/bootstrap/bootstrap.cpp', '-o', obj])
        so = link(t, work / (name + '.so'), name + '.so', [obj] + common, libs)
        errors.extend(check_elf.check_bootstrap(so, PROVIDERS))
        base = f'/usr/Hmi/data/ro/Plugins/{name}/{name}'
        manifest = ET.parse(FLASH / 'CFW.manifest')
        manifest.find('name').text = name
        manifest.find('file').text = base + '.so'
        manifest.find('config/parameters/DescFile').text = base + '.xml'
        files[base + '.manifest'] = ET.tostring(manifest.getroot(), encoding='utf-8',
                                               xml_declaration=True) + b'\n'
        files[base + '.xml'] = descriptor(menu, title)
        files[base + '.so'] = so.read_bytes()
    if errors:
        raise ValueError(errors)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--control', action='store_true',
                        help='Expose the same handlers in Multimedia for restricted emulators')
    parser.add_argument('ini', type=Path, nargs='*', help='plugin.ini files for direct entries')
    args = parser.parse_args()
    samples = ROOT / 'examples/hmi-lab/routes'
    executable = samples / 'exec-demo'
    entries = routes(args.ini or [samples / 'plugin.ini', executable / 'plugin.ini'])
    if args.control:
        entries = [(name, 'Multimedia', title, key) for name, _, title, key in entries]
    out = ROOT / 'out/hmi-lab'
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        files = build(work, entries)
        if not args.ini:
            demo = ROOT / 'examples/native-demo'
            obj = work / 'demo.o'
            Tool().run('ntosh-gcc-3.3.5', CFLAGS + ['-c', demo / 'native_demo.c', '-o', obj])
            so = link(Tool(), work / 'native_demo.so', 'native_demo.so', [obj], [])
            folder = HDD + '/apps/native-demo/'
            files[folder + 'active'] = b'1.1.0\n'
            base = folder + '1.1.0/'
            files[base + 'native_demo.so'] = so.read_bytes()
            files[base + 'plugin.ini'] = (ROOT / 'examples/hmi-lab/routes/plugin.ini').read_bytes()
            tool = Tool()
            binary = work / 'demo'
            tool.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-Os', executable / 'demo.c', '-o', binary])
            tool.run('ntosh-strip', [binary])
            folder = HDD + '/apps/exec-demo/'
            files[folder + 'active'] = b'1\n'
            files[folder + '1/plugin.ini'] = (executable / 'plugin.ini').read_bytes()
            files[folder + '1/demo'] = binary.read_bytes()
    receipt = {key: hashlib.sha256(value).hexdigest() for key, value in files.items()}
    archive = out / ('routes-control.zip' if args.control else 'routes.zip')
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as z:
        for path, data in files.items():
            z.writestr('rootfs' + path, data)
        z.writestr('sha256.json', json.dumps(receipt, indent=2))
        z.writestr('routes.json', json.dumps(entries, indent=2))
    print(archive, entries)


if __name__ == '__main__':
    main()
