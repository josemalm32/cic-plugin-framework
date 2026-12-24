"""Build the CFW component library against CFW-owned LVGL, not plugin code."""
import argparse
from pathlib import Path
import shutil
import subprocess
import os
import json
import hashlib

from build import ROOT, Tool, relative
from build_lvgl import build as build_lvgl, write_manifest, verify_sdk

SONAME='libcicfw-ui.so.1'


def build(host=False):
    lvgl,sdk=build_lvgl(host)
    old=verify_sdk(sdk)
    inc=sdk/'include'
    (inc/'cicfw/ui.h').write_bytes((ROOT/'include/cicfw/ui.h').read_bytes().replace(b'\r\n',b'\n'))
    platform=('windows' if os.name=='nt' else 'linux') if host else 'sh4'
    lib=sdk/'lib'/platform;out=ROOT/'out/ui-build'/platform
    out.mkdir(parents=True,exist_ok=True)
    flags=['-std=gnu99','-Os','-fPIC','-DLV_CONF_INCLUDE_SIMPLE',
           '-I'+str(inc),'-I'+str(inc/'lvgl')]
    tool=None if host else Tool()
    inputs=hashlib.sha256(b''.join(p.read_bytes().replace(b'\r\n',b'\n') for p in
        [ROOT/'include/cicfw/ui.h',*sorted((ROOT/'src/ui').glob('*.c')),Path(__file__)])).hexdigest()
    marker=sdk/'ui-sdk.json'
    if marker.exists() and json.loads(marker.read_text())['build_inputs']!=inputs:
        for directory in (sdk/'lib').iterdir():
            for name in (SONAME,'cicfw-ui.dll','libcicfw-ui.dll.a'):
                path=directory/name
                if path.is_file() and path.resolve().is_relative_to((sdk/'lib').resolve()):path.unlink()
    if not host:flags+=['-m4','-ml','-D_QNX_SOURCE']
    objects=[]
    for source in sorted((ROOT/'src/ui').glob('*.c')):
        obj=out/(source.stem+'.o');args=[*flags,'-c',str(source),'-o',str(obj)]
        if host:subprocess.run(['gcc',*relative(args)],cwd=ROOT,check=True,capture_output=True)
        else:tool.run('ntosh-gcc-3.3.5',args)
        objects.append(obj)
    if not objects:raise ValueError('No component sources')
    binary=lib/('cicfw-ui.dll' if platform=='windows' else SONAME)
    if host:
        extra=(['-Wl,--export-all-symbols','-Wl,--out-implib,'+str(lib/'libcicfw-ui.dll.a'),
                str(lib/'libcicfw-lvgl8.dll.a')] if platform=='windows' else
               ['-Wl,-soname,'+SONAME,str(lvgl),'-Wl,-rpath,$ORIGIN'])
        subprocess.run(['gcc','-shared',*map(str,objects),*extra,'-lm','-o',str(binary)],check=True)
    else:
        tool.run('ntosh-ld',['-EL','-shared','-soname',SONAME,'-z','defs',
                 '-rpath','/mnt/hbdebug/cicfw','-o',binary,*objects,lvgl,tool.libc,
                 tool.target/'shle/lib/libm.so.2',tool.libgcc])
        tool.run('ntosh-strip',[binary])
        from check_elf import Elf,common
        e=Elf(binary);errors=common(e)
        if 'libcicfw-lvgl8.so.1' not in e.needed():errors.append('UI missing shared LVGL')
        if not set(e.needed())<={'libcicfw-lvgl8.so.1','libc.so.2','libm.so.2'}:
            errors.append('Unexpected UI dependencies')
        if not e.symbols().get('cicfw_ui_contract',(0,0,0))[2]:errors.append('UI contract not exported')
        if errors:raise ValueError('; '.join(errors))
    write_manifest(sdk,old['revision'],old['dirty_headers'],old['contract'],old['build_inputs'])
    marker.write_bytes((json.dumps({'build_inputs':inputs,'soname':SONAME,
        'contract':'cfw-ui-1:'+old['contract']},indent=2)+'\n').encode())
    verify_sdk(sdk)
    print('CFW component library:',binary,flush=True)
    return binary,sdk


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--host',action='store_true')
    build(p.parse_args().host)
