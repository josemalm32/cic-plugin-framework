"""Export the complete, self-contained agent SDK. Never install or deploy."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import zipfile

ROOT=Path(__file__).resolve().parents[1]


def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory(sdk):
    return {p.relative_to(sdk).as_posix():p for p in sorted(sdk.rglob('*'))
            if p.is_file() and p.relative_to(sdk).as_posix()!='sdk.json'
            and '__pycache__' not in p.parts and p.suffix!='.pyc'}


def write_manifest(sdk,version,revision,dirty,abi):
    manifest={'format':1,'framework_version':version,'framework_abi':abi,'revision':revision,
              'dirty_source':dirty,'state':'BUILD_ONLY_NOT_VEHICLE_VALIDATED',
              'files':{name:sha(path) for name,path in inventory(sdk).items()}}
    (sdk/'sdk.json').write_bytes((json.dumps(manifest,indent=2)+'\n').encode())
    return manifest


def verify(sdk):
    sdk=Path(sdk).resolve();m=json.loads((sdk/'sdk.json').read_text(encoding='utf-8'))
    for name,digest in m['files'].items():
        rel=PurePosixPath(name);path=sdk.joinpath(*rel.parts)
        if rel.is_absolute() or '..' in rel.parts or not path.resolve().is_relative_to(sdk):
            raise ValueError('Unsafe SDK path')
        if not path.is_file() or sha(path)!=digest:raise ValueError('SDK hash mismatch: '+name)
    if set(m['files'])!=set(inventory(sdk)):raise ValueError('SDK inventory mismatch')
    return m


def export():
    from build import framework_abi, version
    sdk=ROOT/'out/sdk';assets=ROOT/'sdk'
    old=sdk/'sdk.json'
    if old.exists():
        for name in json.loads(old.read_text(encoding='utf-8'))['files']:
            rel=PurePosixPath(name)
            if rel.parts[0] in ('docs','templates','tools','include-app','toolchain') or name in ('AGENTS.md','cfw.py'):
                path=sdk.joinpath(*rel.parts)
                if not path.resolve().is_relative_to(sdk.resolve()):raise ValueError('Unsafe old SDK path')
                if not (assets/rel).is_file() and path.is_file():path.unlink()
    for name,path in inventory(assets).items():
        target=sdk/name;target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(path,target)
    required=('cfw.py','AGENTS.md','include/cicfw/ui.h','lib/sh4/libcicfw-ui.so.1',
              'lib/sh4/libcicfw-lvgl8.so.1','lib/sh4/libcicfw-gfx.so',
              'templates/graphical/app.c','templates/graphical/AGENTS.md','include/cicfw/app.h',
              'lib/app/symbols.txt','templates/app/app.c','include-app/libc/string.h','toolchain/Dockerfile')
    for name in required:
        if not (sdk/name).is_file():raise ValueError('Incomplete SDK: '+name)
    revision=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    dirty=bool(subprocess.check_output(['git','status','--porcelain'],cwd=ROOT,text=True).strip())
    m=write_manifest(sdk,version(),revision,dirty,int(framework_abi()));verify(sdk)
    from build import local_paths
    for name,path in inventory(sdk).items():
        if local_paths(path.read_bytes()):raise ValueError('Local path in '+name)
    output=ROOT/'out/CFW-sdk.zip'
    with zipfile.ZipFile(output,'w',zipfile.ZIP_DEFLATED) as z:
        for name,path in inventory(sdk).items():z.write(path,name)
        z.write(sdk/'sdk.json','sdk.json')
    print('Agent SDK:',output,len(m['files']),'files; no deploy',flush=True)
    return output


if __name__=='__main__':export()
