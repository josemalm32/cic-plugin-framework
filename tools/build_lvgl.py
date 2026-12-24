"""Build CFW-owned shared LVGL and export headers/libs; never deploy."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import zipfile

from build import ROOT, Tool, relative as from_root
from fetch_lvgl import LOCK, prepare

SONAME = 'libcicfw-lvgl8.so.1'
RUNTIME_DIR = '/mnt/hbdebug/cicfw'


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def invalidate_stale_libraries(sdk, build_inputs):
    old=sdk/'lvgl-sdk.json'
    if old.exists() and json.loads(old.read_text()).get('build_inputs')==build_inputs:
        return
    base=(sdk/'lib').resolve()
    for path in (sdk/'lib').rglob('*'):
        if path.is_file():
            if not path.resolve().is_relative_to(base):raise ValueError('Unsafe SDK library path')
            path.unlink()


def write_manifest(sdk, revision, dirty, contract, build_inputs=None):
    files = {p.relative_to(sdk).as_posix(): sha(p) for base in ('include', 'lib')
             for p in sorted((sdk / base).rglob('*')) if p.is_file()}
    manifest = dict(revision=revision, dirty_headers=dirty, contract=contract,
                    version=LOCK['version'], upstream=LOCK['commit'], soname=SONAME,
                    runtime_dir=RUNTIME_DIR, files=files, build_inputs=build_inputs)
    (sdk / 'lvgl-sdk.json').write_text(json.dumps(manifest, indent=2) + '\n')
    return manifest


def verify_sdk(sdk):
    sdk = Path(sdk).resolve()
    manifest = json.loads((sdk / 'lvgl-sdk.json').read_text())
    for name, digest in manifest['files'].items():
        rel = PurePosixPath(name)
        target = sdk.joinpath(*rel.parts)
        if rel.is_absolute() or '..' in rel.parts or not target.resolve().is_relative_to(sdk):
            raise ValueError('Unsafe SDK path')
        if not target.is_file() or sha(target) != digest:
            raise ValueError('SDK hash mismatch: ' + name)
    actual={p.relative_to(sdk).as_posix() for base in ('include','lib')
            for p in (sdk/base).rglob('*') if p.is_file()}
    if set(manifest['files'])!=actual:raise ValueError('SDK inventory mismatch')
    return manifest


def build(host=False):
    dep, sources = prepare()
    sdk = ROOT / 'out/sdk'
    inputs=[*sources,ROOT/'src/lvgl/contract.c',ROOT/'src/lvgl/lv_conf.h',Path(__file__),
            ROOT/'tools/lvgl.lock.json',*sorted((ROOT/'include/cicfw').glob('*.h')),
            *sorted((dep/'src').rglob('*.h')),dep/'lvgl.h']
    build_inputs=hashlib.sha256(b''.join(
        p.relative_to(ROOT).as_posix().encode()+b'\0'+p.read_bytes().replace(b'\r\n',b'\n')+b'\0'
        for p in inputs)).hexdigest()
    invalidate_stale_libraries(sdk,build_inputs)
    inc = sdk / 'include'
    inc.mkdir(parents=True, exist_ok=True)
    # Export only headers and license, never LVGL implementation sources.
    for source in [dep / 'lvgl.h', *sorted((dep / 'src').rglob('*.h'))]:
        target = inc / 'lvgl' / source.relative_to(dep)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(source.read_bytes().replace(b'\r\n',b'\n'))
    # Identical ABI contract on Windows and POSIX checkouts.
    config = (ROOT / 'src/lvgl/lv_conf.h').read_bytes().replace(b'\r\n', b'\n')
    (inc / 'lv_conf.h').write_bytes(config)
    (inc / 'cicfw').mkdir(exist_ok=True)
    for name in ('module.h', 'gfx.h', 'lvgl.h', 'app.h'):
        (inc/'cicfw'/name).write_bytes((ROOT/'include/cicfw'/name).read_bytes().replace(b'\r\n',b'\n'))
    contract = 'cfw-lvgl8-1:' + hashlib.sha256(
        LOCK['commit'].encode() + (inc / 'lv_conf.h').read_bytes()).hexdigest()
    (inc / 'cicfw/lvgl_config.h').write_bytes((
        '#ifndef CICFW_LVGL_CONFIG_H\n#define CICFW_LVGL_CONFIG_H\n'
        '#define CICFW_LVGL_CONTRACT "' + contract + '"\n#endif\n').encode())
    shutil.copyfile(dep / 'LICENCE.txt', sdk / 'LVGL-LICENCE.txt')
    platform = ('windows' if os.name == 'nt' else 'linux') if host else 'sh4'
    out = ROOT / 'out/lvgl-build' / platform
    out.mkdir(parents=True, exist_ok=True)
    libdir = sdk / 'lib' / platform
    libdir.mkdir(parents=True, exist_ok=True)
    tool = None if host else Tool()
    flags = ['-std=gnu99', '-Os', '-fPIC', '-DLV_CONF_INCLUDE_SIMPLE',
             '-I' + str(inc), '-I' + str(dep)]
    if not host:
        flags += ['-m4', '-ml', '-D_QNX_SOURCE']
    objects = []
    for i, source in enumerate([*sources, ROOT / 'src/lvgl/contract.c']):
        key = hashlib.sha256(source.read_bytes() + contract.encode() + ' '.join(from_root(flags)).encode()).hexdigest()[:16]
        obj = out / (f'{i:03d}_' + source.stem + '_' + key + '.o')
        if not obj.exists():
            args = [*flags, '-c', str(source), '-o', str(obj)]
            if host:
                subprocess.run(['gcc', *from_root(args)], cwd=ROOT, check=True, capture_output=True)
            else:
                tool.run('ntosh-gcc-3.3.5', args)
        objects.append(obj)
        if i % 100 == 0:
            print(f'CFW LVGL {platform} {i + 1}/{len(sources) + 1}', flush=True)
    binary = libdir / ('cicfw-lvgl8.dll' if platform == 'windows' else SONAME)
    relative = [p.relative_to(ROOT).as_posix() for p in objects]
    if host:
        response = out / 'objects.rsp'
        response.write_text('\n'.join('"' + str(p) + '"' for p in objects))
        extra = (['-Wl,--export-all-symbols', '-Wl,--out-implib,' + str(libdir / 'libcicfw-lvgl8.dll.a')]
                 if platform == 'windows' else ['-Wl,-soname,' + SONAME])
        subprocess.run(['gcc', '-shared', '@' + str(response), *extra, '-lm', '-o', str(binary)], check=True)
    else:
        tool.run('ntosh-ld', ['-EL', '-shared', '-soname', SONAME, '-z', 'defs', '-o', binary,
                             *relative, tool.libc, tool.target / 'shle/lib/libm.so.2', tool.libgcc])
        tool.run('ntosh-strip', [binary])
        from check_elf import Elf, common
        elf = Elf(binary)
        errors = common(elf)
        if not set(elf.needed()) <= {'libc.so.2', 'libm.so.2'}:
            errors.append('unexpected LVGL dependency')
        for name in ('lv_init', 'lv_obj_create', 'lv_label_create', 'lv_font_montserrat_48', 'cicfw_lvgl_contract'):
            if not elf.symbols().get(name, (0, 0, 0))[2]:
                errors.append('missing export: ' + name)
        if errors:
            raise ValueError('; '.join(errors))
    revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    dirty = bool(subprocess.check_output(['git', 'status', '--porcelain', '--',
                 'include/cicfw', 'src/lvgl', 'tools/build_lvgl.py', 'tools/lvgl.lock.json'], cwd=ROOT, text=True).strip())
    write_manifest(sdk, revision, dirty, contract,build_inputs)
    verify_sdk(sdk)
    # SDK is distributable without a checkout, dependency cache or compiler stubs.
    with zipfile.ZipFile(ROOT / 'out/CFW-lvgl-sdk.zip', 'w', zipfile.ZIP_DEFLATED) as z:
        for path in sorted(sdk.rglob('*')):
            if path.is_file():
                z.write(path, path.relative_to(sdk).as_posix())
    print('CFW LVGL SDK:', sdk, platform, contract, flush=True)
    return binary, sdk


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', action='store_true')
    build(parser.parse_args().host)
