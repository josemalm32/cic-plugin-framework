#!/usr/bin/env python3
"""CFW standalone SDK: no downloads, checkout, or third-party Python modules."""
import sys
sys.dont_write_bytecode = True
import argparse
import configparser
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time
import zipfile
import zlib

ROOT = Path(__file__).resolve().parent

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n', encoding='utf-8', newline='\n')

def integrity(root):
    manifest = root / 'sdk.json'
    data = json.loads(manifest.read_text(encoding='utf-8'))
    files = data['files']
    if not isinstance(files, dict) or not all(isinstance(k, str) for k in files):
        raise ValueError('Invalid SDK manifest; extract a clean SDK')
    actual = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file() and p != manifest and '__pycache__' not in p.parts and p.suffix != '.pyc'}
    if actual != set(files):
        raise ValueError('SDK inventory differs; extract a clean SDK: missing=%s extra=%s' % (sorted(set(files)-actual), sorted(actual-set(files))))
    for name, digest in files.items():
        path = root / name
        if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()) or sha(path) != (digest['sha256'] if isinstance(digest, dict) else digest):
            raise ValueError('SDK integrity failed: ' + name + '; extract a clean SDK')
    return sha(manifest)

def new_project(root, project, ident, name, kind='graphical'):
    if not re.fullmatch(r'[a-z][a-z0-9-]{0,30}', ident):
        raise ValueError('id must be 1..31 lowercase letters/digits/hyphens, starting with a letter')
    if not name or len(name.encode('utf-8')) > 31 or any(ord(c) < 32 or c in '\\"[]=;#' for c in name):
        raise ValueError('name must be 1..31 UTF-8 bytes without control, quote, INI or path characters')
    digest = integrity(root)
    if project.exists():
        raise ValueError('Output already exists; choose a new directory (never overwritten)')
    template = root / 'templates' / kind
    project.mkdir(parents=True, exist_ok=False)
    for source in template.rglob('*'):
        if source.is_file():
            dest = project / source.relative_to(template)
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(source.read_text(encoding='utf-8').replace('@PLUGIN_ID@', ident).replace('@PLUGIN_NAME@', name), encoding='utf-8', newline='\n')
    write_json(project / 'sdk.lock.json', {'sdk_sha256': digest})
    print('Created', project)

# BMW section of the app's own entry (CFW 0.8.6); Apps = Multimedia.
MENUS = {'Apps', 'Multimedia', 'VehicleInformation', 'Settings', 'Navigation', 'Radio',
         'Phone', 'OnlineServices', 'Addressbook'}


def validate_project(root, project):
    digest = integrity(root)
    lock = json.loads((project / 'sdk.lock.json').read_text(encoding='utf-8'))
    if lock.get('sdk_sha256') != digest:
        raise ValueError('SDK lock mismatch; use the SDK that generated this project')
    ini = configparser.ConfigParser(interpolation=None)
    ini.read(project / 'plugin.ini', encoding='utf-8')
    if not ini.has_section('plugin'):
        raise ValueError('plugin.ini needs [plugin]')
    p = ini['plugin']
    isolated = p.get('type') == 'app'
    oldest = 5 if isolated else 3
    newest = json.loads((root / 'sdk.json').read_text(encoding='utf-8'))['framework_abi']
    if not re.fullmatch(r'[a-z][a-z0-9-]{0,30}', p.get('id', '')) or not (
            isolated or p.get('type') == 'native' and p.get('lib') == 'module.so'):
        raise ValueError('Invalid plugin manifest (id, and type=app or type=native with lib=module.so)')
    name=p.get('name','')
    if ((project/'plugin.ini').stat().st_size>2048 or not name or len(name.encode('utf-8'))>31
        or any(ord(c)<32 or c in ';#' for c in name)
        or not re.fullmatch(r'[A-Za-z0-9._-]{1,15}',p.get('version',''))
        or p.get('min_framework') not in {str(n) for n in range(oldest, newest + 1)} or p.get('autostart','0') not in ('0','1')
        or p.get('menu','Multimedia') not in MENUS):
        raise ValueError('Invalid plugin metadata: name 1..31 UTF-8 bytes, version 1..15 safe characters, min_framework=%d to %d, autostart=0/1, menu=%s' % (oldest, newest, '/'.join(sorted(MENUS))))
    for name in ('app.c',) if isolated else ('app.c', 'app.h', 'adapter.c', 'renderer.c', 'recovery.c', 'transport.h'):
        if not (project / name).is_file() or (project / name).is_symlink():
            raise ValueError('Missing/unsafe project file: ' + name)
    return p['id']

def plugin_value(project, key):
    ini = configparser.ConfigParser(interpolation=None)
    ini.read(project / 'plugin.ini', encoding='utf-8')
    return ini.get('plugin', key, fallback='')

def is_app(project):
    return plugin_value(project, 'type') == 'app'

def source_hashes(project):
    return {p.relative_to(project).as_posix(): sha(p) for p in sorted(project.rglob('*')) if p.is_file() and not set(p.relative_to(project).parts) & {'build','preview','dist','.git','__pycache__'} }

def platform_name():
    return 'windows' if os.name == 'nt' else 'linux'

def compiler(target):
    if target == 'host':
        command = os.environ.get('CFW_HOST_CC', 'gcc')
    else:
        host = Path(os.environ.get('QNX_HOST', 'C:/QNX630/host/win32/x86'))
        command = os.environ.get('CFW_SH4_CC', str(host / 'usr/bin' / ('ntosh-gcc-3.3.5.exe' if os.name == 'nt' else 'ntosh-gcc-3.3.5')))
    found = shutil.which(command)
    if not found:
        raise ValueError('Compiler not found: %s; set %s' % (command, 'CFW_HOST_CC' if target == 'host' else 'CFW_SH4_CC or QNX_HOST'))
    return found

# ---- isolated apps (type=app): one library, free compiler, no QNX files ----

# QNX dlopen needs the SysV hash table; the rest keeps the file as plain as the QNX linker's.
APP_CFLAGS = ['-m4', '-ml', '-Wa,-isa=sh4', '-std=gnu99', '-Os', '-fPIC', '-ffreestanding',
              '-fno-stack-protector', '-fno-asynchronous-unwind-tables', '-Wall', '-Wextra', '-nostdinc',
              '-DLV_CONF_INCLUDE_SIMPLE']
APP_LDFLAGS = ['-m4', '-ml', '-nostdlib', '-shared', '-Wl,-soname,app.so', '-Wl,--hash-style=sysv', '-Wl,-z,norelro',
               '-Wl,-z,max-page-size=0x1000', '-Wl,-z,noseparate-code', '-Wl,--build-id=none', '-Wl,-s']

class FreeCompiler:
    """sh4-linux-gnu-gcc from PATH or CFW_APP_CC; otherwise the Docker image of toolchain/Dockerfile."""
    def __init__(self, folders):
        name = os.environ.get('CFW_APP_CC', 'sh4-linux-gnu-gcc')
        self.cc = shutil.which(name)
        self.image = os.environ.get('CFW_APP_DOCKER', 'cfw-sh4-free')
        self.folders = [Path(f).resolve() for f in folders]
        if self.cc:
            return
        self.docker = shutil.which('docker')
        if not self.docker or subprocess.run([self.docker, 'image', 'inspect', self.image], capture_output=True).returncode:
            raise ValueError('Free SH4 compiler not found: install gcc-sh4-linux-gnu (or set CFW_APP_CC), '
                             'or run: docker build -t %s toolchain' % self.image)
    def path(self, value):
        value = Path(value).resolve()
        if self.cc:
            return str(value)
        for i, folder in enumerate(self.folders):
            if value.is_relative_to(folder):
                return ('/f%d/%s' % (i, value.relative_to(folder).as_posix())).rstrip('/')
        raise ValueError('Path outside the project and the SDK: %s' % value)
    def run(self, args):
        if self.cc:
            return run([self.cc, *args])
        mounts = [x for i, f in enumerate(self.folders) for x in ('-v', '%s:/f%d' % (f, i))]
        return run([self.docker, 'run', '--rm', '--network', 'none', *mounts, self.image, 'sh4-linux-gnu-gcc', *args])

def app_symbols(path):
    """(exported, undefined, needed, has SysV hash) of a SH4 library."""
    d = path.read_bytes()
    if len(d) < 52 or d[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH', d, 16) != (3, 42):
        raise ValueError('Expected SH4 ELF32 LE library: ' + path.name)
    off = struct.unpack_from('<I', d, 32)[0]; size, count = struct.unpack_from('<HH', d, 46)
    sections = [struct.unpack_from('<10I', d, off + i * size) for i in range(count)]
    def text(at): return d[at:d.index(b'\0', at)].decode('ascii')
    exported, undefined, needed = set(), set(), []
    for s in sections:
        if s[1] == 11:
            for i in range(s[4] + 16, s[4] + s[5], 16):
                name, _, _, info, _, index = struct.unpack_from('<IIIBBH', d, i)
                if info >> 4 in (1, 2): (exported if index else undefined).add(text(sections[s[6]][4] + name))
        elif s[1] == 6:
            for i in range(s[4], s[4] + s[5], 8):
                tag, value = struct.unpack_from('<II', d, i)
                if tag == 1: needed.append(text(sections[s[6]][4] + value))
    return exported, undefined, needed, any(s[1] == 5 for s in sections)

def check_app(root, library, minimum):
    """minimum: min_framework of plugin.ini. symbols.txt: function and the framework ABI that brought it."""
    allowed = {name: int(abi) for name, abi in
               (line.split() for line in (root / 'lib/app/symbols.txt').read_text(encoding='ascii').splitlines())}
    exported, undefined, needed, sysv = app_symbols(library)
    if undefined - set(allowed):
        raise ValueError('Not available to isolated apps: ' + ', '.join(sorted(undefined - set(allowed))) + ' (see docs/apps.md)')
    newer = sorted(n for n in undefined if allowed[n] > minimum)
    if newer:
        raise ValueError('plugin.ini says min_framework=%d, but the app needs %d: %s' % (
            minimum, max(allowed[n] for n in newer), ', '.join('%s (%d)' % (n, allowed[n]) for n in newer)))
    if exported != {'cfw_app_query'} or needed or not sysv:
        raise ValueError('app.so must export only cfw_app_query and need no library: exports=%s needs=%s'
                         % (sorted(exported), needed))

def build_app(root, project):
    validate_project(root, project)
    out = project / 'build/sh4'
    out.mkdir(parents=True, exist_ok=True)
    cc = FreeCompiler([project, root])
    inputs = source_hashes(project)
    sources = sorted(p for p in project.rglob('*.c') if not set(p.relative_to(project).parts) & {'build', 'dist', 'preview'})
    builtin = cc.run(['-print-file-name=include']).strip()
    script = out / 'app.map'
    script.write_text('{ global: cfw_app_query; local: *; };\n', encoding='ascii', newline='\n')
    run_flags = [*APP_CFLAGS, '-isystem', cc.path(root / 'include-app/libc'), '-isystem', builtin,
                 '-I' + cc.path(root / 'include'), '-I' + cc.path(project)]
    cc.run([*run_flags, *APP_LDFLAGS, '-Wl,--version-script,' + cc.path(script), *[cc.path(s) for s in sources],
            '-lgcc', '-o', cc.path(out / 'app.so')])
    script.unlink()
    if source_hashes(project) != inputs:
        raise ValueError('Sources changed during compilation; rebuild without editing the project')
    check_app(root, out / 'app.so', int(plugin_value(project, 'min_framework')))
    write_json(out / 'provenance.json', {'sdk_sha256': sha(root / 'sdk.json'), 'sources': inputs,
                                         'binaries': {'app.so': sha(out / 'app.so')}})
    print('Built', out)
    return out

def check(root, project, target):
    ident = validate_project(root, project)
    if is_app(project):
        if target == 'host': raise ValueError('type=app has no host preview; use --target sh4')
        FreeCompiler([project, root])
        return ident, None, None, None
    cc = compiler(target)
    lib = root / 'lib' / (platform_name() if target == 'host' else 'sh4')
    names = (['libcicfw-ui.dll.a','libcicfw-lvgl8.dll.a'] if os.name == 'nt' else ['libcicfw-ui.so.1','libcicfw-lvgl8.so.1']) if target == 'host' else ['libcicfw-ui.so.1','libcicfw-lvgl8.so.1','libcicfw-gfx.so']
    for name in names:
        if not (lib / name).is_file():
            raise ValueError('Missing %s library %s; obtain an SDK exported with that platform' % (target, lib / name))
    return ident, cc, lib, names

def run(cmd, env=None):
    for attempt in range(5):
        p = subprocess.run([str(x) for x in cmd], capture_output=True, text=True, env=env, timeout=90)
        if p.returncode == 0:
            return p.stdout
        if attempt == 4 or not any(x in p.stderr for x in ('fork', 'heap allocated', 'died')):
            raise ValueError('Command failed: %s\n%s%s' % (cmd[0], p.stdout, p.stderr))
        time.sleep(.2)

def build(root, project, target):
    if is_app(project):
        check(root, project, target)
        return build_app(root, project)
    ident, cc, lib, names = check(root, project, target)
    out = project / 'build' / target
    out.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    if target == 'sh4':
        env.setdefault('QNX_HOST', 'C:/QNX630/host/win32/x86')
        env.setdefault('QNX_TARGET', 'C:/QNX630/target/qnx6')
        env['PATH'] = str(Path(cc).parent) + os.pathsep + env['PATH']
    inputs = source_hashes(project)
    common = [cc, '-std=gnu99', '-Os', '-Wall', ('-Wextra' if target == 'host' else '-W'), '-I'+str(root / 'include'), '-I'+str(project), '-DLV_CONF_INCLUDE_SIMPLE']
    ui = [lib / names[0], lib / names[1]]
    if target == 'host':
        dest = out / ('preview.exe' if os.name == 'nt' else 'preview')
        flags = ['-DCFW_PREVIEW']
        if os.name != 'nt': flags += ['-Wl,-rpath,'+str(lib), '-lm']
        run(common + [project/'renderer.c', project/'app.c', *flags, *ui, '-o', dest], env)
        return out
    common += ['-m4','-ml','-D_QNX_SOURCE']
    runtime = ['-Wl,-rpath,/mnt/hbdebug/cicfw','-Wl,--allow-shlib-undefined']
    run(common + ['-fPIC','-shared','-Wl,-z,defs', project/'adapter.c','-lsocket','-o',out/'module.so'], env)
    run(common + [project/'renderer.c',project/'app.c',*ui,lib/'libcicfw-gfx.so',*runtime,'-lsocket','-lm','-o',out/'renderer'], env)
    run(common + [project/'recovery.c',lib/'libcicfw-gfx.so',*runtime,'-o',out/'recovery'], env)
    if source_hashes(project) != inputs:
        raise ValueError('Sources changed during compilation; rebuild without editing the project')
    for name in ('module.so','renderer','recovery'): elf_check(out/name, name)
    verify_contract(root,out/'renderer')
    write_json(out/'provenance.json', {'sdk_sha256':sha(root/'sdk.json'), 'sources':inputs, 'binaries':{n:sha(out/n) for n in ('module.so','renderer','recovery')}})
    print('Built', out)
    return out

def elf_check(path, name):
    d = path.read_bytes()
    if len(d)<52 or d[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<H',d,18)[0] != 42 or struct.unpack_from('<H',d,16)[0] != (3 if name=='module.so' else 2):
        raise ValueError('Expected SH4 ELF32 LE binary: '+name)
    off = struct.unpack_from('<I',d,32)[0]; size,count = struct.unpack_from('<HH',d,46)
    sections = [struct.unpack_from('<10I',d,off+i*size) for i in range(count)]
    needed=[]; paths=[]; exports=set()
    for table in sections:
        if table[1] == 11:
            strings=sections[table[6]]
            for i in range(table[4],table[4]+table[5],16):
                offset,value,length,info,other,index=struct.unpack_from('<IIIBBH',d,i)
                start=strings[4]+offset
                if index and info >> 4 in (1,2): exports.add(d[start:d.index(b'\0',start)].decode('ascii'))
    if name=='module.so' and 'cicfw_module_query' not in exports:
        raise ValueError('Native module must export cicfw_module_query')
    for s in sections:
        if s[1] == 6:
            strings=sections[s[6]]
            for i in range(s[4],s[4]+s[5],8):
                tag,val=struct.unpack_from('<II',d,i)
                if tag in (1,15,29):
                    start=strings[4]+val; value=d[start:d.index(b'\0',start)].decode('ascii')
                    (needed if tag==1 else paths).append(value)
    allowed={'libc.so.2','libm.so.2'}
    required=set()
    if name in ('module.so','renderer'): required.add('libsocket.so.2')
    if name in ('renderer','recovery'): required.add('libcicfw-gfx.so')
    if name=='renderer': required.update(('libcicfw-ui.so.1','libcicfw-lvgl8.so.1'))
    if not required<=set(needed) or set(needed)-allowed-required:
        raise ValueError('Unexpected/missing imports '+name+': '+repr(needed))
    if name!='module.so' and '/mnt/hbdebug/cicfw' not in paths:
        raise ValueError('Missing CFW runtime RPATH: '+name)
    return needed

def verify_contract(root, renderer):
    config=(root/'include/cicfw/lvgl_config.h').read_text(encoding='utf-8')
    match=re.search(r'#define\s+CICFW_LVGL_CONTRACT\s+"([^"]+)"',config)
    if not match or ('cfw-ui-1:'+match[1]).encode() not in renderer.read_bytes():
        raise ValueError('Renderer does not embed the pinned CFW UI/LVGL contract')

def png(path, width, height, rgb):
    def chunk(kind,data): return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)
    rows=b''.join(b'\0'+rgb[y*width*3:(y+1)*width*3] for y in range(height))
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(rows))+chunk(b'IEND',b''))

def preview(root, project):
    if is_app(project): raise ValueError('type=app has no host preview; use build --target sh4')
    out=build(root,project,'host'); dest=project/'preview'; dest.mkdir(exist_ok=True)
    env=os.environ.copy(); lib=root/'lib'/platform_name(); env['PATH']=str(lib)+os.pathsep+env.get('PATH','')
    env['LD_LIBRARY_PATH']=str(lib)+os.pathsep+env.get('LD_LIBRARY_PATH','')
    for width in (800,1280):
        raw=dest/(str(width)+'.rgb')
        replay = run([out/('preview.exe' if os.name=='nt' else 'preview'),str(width),str(raw)],env)
        (dest/('%dx480.events.txt'%width)).write_text(replay, encoding='utf-8', newline='\n')
        data=raw.read_bytes()
        if len(data)!=width*480*3: raise ValueError('Preview framebuffer has incorrect size')
        png(dest/('%dx480.png'%width),width,480,data); raw.unlink()
    print('Preview:',dest)

def package(root, project):
    ident=validate_project(root,project); out=project/'build/sh4'
    proof=json.loads((out/'provenance.json').read_text(encoding='utf-8'))
    if proof.get('sdk_sha256')!=sha(root/'sdk.json') or proof.get('sources')!=source_hashes(project):
        raise ValueError('Stale source/lock/SDK; rebuild --target sh4 before packaging')
    isolated=is_app(project)
    expected={'app.so'} if isolated else {'module.so','renderer','recovery'}
    if set(proof.get('binaries',{}))!=expected: raise ValueError('Invalid build provenance; rebuild')
    for name in expected:
        if sha(out/name)!=proof['binaries'][name]: raise ValueError('Altered binary; rebuild: '+name)
        check_app(root,out/name,int(plugin_value(project,'min_framework'))) if isolated else elf_check(out/name,name)
    if not isolated: verify_contract(root,out/'renderer')
    dest=project/'dist'; dest.mkdir(exist_ok=True)
    receipt={'id':ident,'sdk_sha256':proof['sdk_sha256'],'files':{**proof['binaries'],'plugin.ini':sha(project/'plugin.ini')},'validation':'host/build only; no vehicle validation'}
    write_json(dest/'receipt.json',receipt)
    assets=[(p.name,p) for p in sorted((project/'assets').glob('*')) if p.is_file()] if isolated else []
    if any(not re.fullmatch(r'[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}',n) or n in ('plugin.ini','receipt.json','app.so') for n,_ in assets):
        raise ValueError('Invalid asset name: use [A-Za-z0-9._-], up to 63 characters')
    with zipfile.ZipFile(dest/(ident+'.zip'),'w',zipfile.ZIP_DEFLATED) as z:
        for name,path in [('plugin.ini',project/'plugin.ini'),*[(n,out/n) for n in sorted(expected)],*assets,('receipt.json',dest/'receipt.json')]:
            info=zipfile.ZipInfo('plugins/'+ident+'/'+name,(1980,1,1,0,0,0)); info.create_system=3
            info.external_attr=(0o100755 if name in ('renderer','recovery') else 0o100644)<<16
            z.writestr(info,path.read_bytes(),compress_type=zipfile.ZIP_DEFLATED)
    print('Package:',dest/(ident+'.zip'))

def main():
    p=argparse.ArgumentParser(description=__doc__); subs=p.add_subparsers(dest='command',required=True)
    for command in ('new','check','build','preview','package'):
        q=subs.add_parser(command)
        if command=='new':
            q.add_argument('--id',required=True);q.add_argument('--name',required=True);q.add_argument('--output',required=True,type=Path)
            q.add_argument('--kind',choices=('graphical','app'),default='graphical',help='app: isolated, built with a free compiler')
        else:q.add_argument('--project',required=True,type=Path)
        if command in ('check','build'):q.add_argument('--target',choices=('host','sh4'),required=True)
    a=p.parse_args()
    try:
        if a.command=='new':new_project(ROOT,a.output.resolve(),a.id,a.name,a.kind)
        elif a.command=='check':check(ROOT,a.project.resolve(),a.target);print('Check OK:',a.target)
        elif a.command=='build':build(ROOT,a.project.resolve(),a.target)
        elif a.command=='preview':preview(ROOT,a.project.resolve())
        else:package(ROOT,a.project.resolve())
    except (ValueError,OSError,KeyError,TypeError,IndexError,struct.error,UnicodeError,configparser.Error,subprocess.TimeoutExpired) as e:
        print('CFW:',e,file=sys.stderr);return 1
    return 0

if __name__=='__main__':sys.exit(main())
