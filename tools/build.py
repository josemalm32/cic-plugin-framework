#!/usr/bin/env python3
"""Cross-build SH4 del bootstrap (flash) y runtime de prueba (HDD).

Emite out/pkg/{flash,hdd} y out/receipt.txt. No despliega nada al vehículo.
Toolchain: QNX 6.3 ntosh-*-3.3.5 (QNX_HOST/QNX_TARGET), igual que cic-aa-plugin.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import check_elf  # noqa: E402
from encdec_sh import transform  # noqa: E402

# Bibliotecas reales en el coche: solo se generan stubs de enlace (nunca se empaquetan).
PROVIDERS = {
    'libCoreFramework.A.so': {
        '_ZN3bmw11BasicStringIcEC1EPKc',
        '_ZN3bmw11BasicStringIcED1Ev',
    },
    'libAppFramework.A.so': {
        '_ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_',
        '_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE',
        '_ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE',
        '_ZN3bmw9PluginApp11updateModelEjPKc',
    },
    'libecpp-ne.so.4': {'_Znwj'},
}
RUNTIME_SOURCES = ['src/runtime/runtime.c', 'src/runtime/cic_hmi.c', 'src/runtime/menu.c',
                   'src/runtime/catalog.c', 'src/runtime/plugin_ini.c', 'src/runtime/modules.c',
                   'src/runtime/requests.c', 'src/runtime/log.c', 'src/runtime/logquota.c', 'src/runtime/camguard.c', 'src/runtime/autoguard.c', 'src/runtime/focus.c',
                   'src/runtime/hmi_thread.c', 'src/runtime/notice.c', 'src/runtime/notice_hmi.c',
                   'src/runtime/sound.c', 'src/runtime/sound_hmi.c', 'src/app/supervisor.c']
CFLAGS = ['-m4', '-ml', '-fPIC', '-Os', '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src')]
CXXFLAGS = CFLAGS + ['-fno-exceptions', '-fno-rtti', '-fcheck-new']


def exe(name):
    return name + '.exe' if os.name == 'nt' else name


class Tool:
    def __init__(self):
        self.host = Path(os.environ.get('QNX_HOST', 'C:/QNX630/host/win32/x86'))
        self.target = Path(os.environ.get('QNX_TARGET', 'C:/QNX630/target/qnx6'))
        self.bin = self.host / 'usr/bin'
        if not (self.bin / exe('ntosh-gcc-3.3.5')).exists():
            raise SystemExit(f'QNX SH toolchain not found in {self.bin} (set QNX_HOST)')
        self.env = os.environ.copy()
        self.env.update(QNX_HOST=str(self.host), QNX_TARGET=str(self.target))
        self.env['PATH'] = str(self.bin) + os.pathsep + self.env['PATH']
        self.libc = self.target / 'shle/lib/libc.so.2'
        self.libgcc = self.host / 'usr/lib/gcc-lib/sh-unknown-nto-qnx6.3.0/3.3.5/pic/libgcc.a'

    def run(self, tool, args):
        cmd = [str(self.bin / exe(tool))] + relative(args)
        for _ in range(10):  # el toolchain cygwin falla a veces en fork
            r = subprocess.run(cmd, cwd=ROOT, env=self.env, capture_output=True, text=True)
            if r.returncode == 0:
                return r.stdout + r.stderr
            if not any(k in r.stderr for k in ('fork', 'heap allocated', 'died')):
                break
            time.sleep(0.3)
        raise SystemExit(f'FAILED: {" ".join(cmd)}\n{r.stdout}{r.stderr}')


def relative(args):
    """Paths inside the repository, relative to it: __FILE__ ends up in the binaries. Run with cwd=ROOT."""
    out = []
    for a in map(str, args):
        for root in (str(ROOT) + os.sep, ROOT.as_posix() + '/'):
            a = a.replace(root, '')
        out.append(a)
    return out


def local_paths(data):
    """True when a file to publish carries the home folder of whoever built it."""
    home = Path.home()
    return any(str(p).encode() in data for p in (home, home.as_posix()))


def stub_lib(t, out, soname, names):
    asm = out / (soname + '.s')
    asm.write_text('.text\n.align 2\n' + ''.join(
        f'.global {n}\n.type {n},@function\n{n}:\n .long 0\n' for n in sorted(names)))
    t.run('ntosh-as', ['-little', '-o', out / (soname + '.o'), asm])
    t.run('ntosh-ld', ['-EL', '-shared', '-soname', soname, '-o', out / soname, out / (soname + '.o')])
    return out / soname


def link(t, out_so, soname, objs, libs, exports=()):
    extra = []
    if exports:  # everything else stays local: no dynsym, PLT or relocation entry for it
        script = Path(out_so).with_suffix('.map')
        script.write_text('{ global: ' + ' '.join(e + ';' for e in exports) + ' local: *; };\n', encoding='ascii')
        extra = ['--version-script', script]
    t.run('ntosh-ld', ['-EL', '-shared', '-soname', soname, '-z', 'defs', *extra, '-o', out_so]
          + objs + libs + [t.libc, t.libgcc])
    t.run('ntosh-strip', [out_so])
    return out_so


def reserved_ids():
    import re
    text = (ROOT / 'src/bootstrap/reserved.h').read_text()
    v = {k: int(n) for k, n in re.findall(r'#define (CF_\w+)\s+(\d+)u', text)}
    actions = {v['CF_ACTION_OPEN']} | set(range(v['CF_ACTION_FIRST'], v['CF_ACTION_FIRST'] + v['CF_ACTION_COUNT']))
    data = {int(i): t for i, t in re.findall(r'^\s*\*\s+(\d{3})\s+(\S+)\s+(?:xml|bin)\s*$', text, re.M)}
    expect = set(range(v['CF_DATA_FIRST'], v['CF_DATA_FIRST'] + v['CF_DATA_COUNT']))
    if set(data) != expect:
        raise SystemExit(f'reserved.h CF_DATA_TYPES table {sorted(data)} != range {sorted(expect)}')
    start = v['CF_MODEL_NATIVE_FIRST']
    screen = v['CF_MODEL_SCREEN_FIRST']
    models = {v['CF_MODEL_STATUS']} | set(range(start, start + v['CF_MODEL_NATIVE_COUNT'])) | \
        set(range(screen, screen + v['CF_MODEL_SCREEN_COUNT']))
    return actions, models, data, v


def check_templates(root, ids):
    """List screen with Options (state 50) and confirmation popup (state 60)."""
    errs = []

    def linked(state, event):
        link = root.find(f".//actionEvent[@id='{event}']")
        return link is not None and root.find(
            f".//hmiAction[@id='{link.get('action')}'][@target='{state}']") is not None

    first = ids['CF_MODEL_SCREEN_FIRST']
    check = str(ids['CF_MODEL_CHECK'])
    screen = root.find(f".//hmiState[@id='{ids['CF_STATE_SCREEN']}']")
    popup = root.find(f".//popupHmiState[@id='{ids['CF_STATE_POPUP']}']")
    if screen is None or not linked(ids['CF_STATE_SCREEN'], ids['CF_EVENT_TO_SCREEN']):
        return ['CFW.xml list screen navigation missing']
    if popup is None or root.find(f".//popupEvent[@id='{ids['CF_EVENT_TO_POPUP']}']"
                                  f"[@target='{ids['CF_STATE_POPUP']}']") is None:
        return ['CFW.xml popup navigation missing']
    comps = [(e.tag, e.get('id'), e.get('model'), e.get('action')) for e in screen.find('components')]
    if comps != [('label', str(ids['CF_COMP_SCREEN_LABEL']), str(first + 1), None),
                 ('list', comps[1][1], str(ids['CF_MODEL_APPLIST']), str(ids['CF_ACTION_LIST']))] or \
            screen.get('textModel') != str(first):
        errs.append('CFW.xml list screen components invalid')
    opts = screen.find('optionComponents')
    want = [('button', str(ids['CF_COMP_OPTION_FIRST'] + i), str(first + 2 + i), str(118 + i), None)
            for i in range(3)] + [('checkbox', str(ids['CF_COMP_OPTION_FIRST'] + 3), check, '121', str(first + 5))]
    if opts is None or [(e.tag, e.get('id'), e.get('model'), e.get('action'), e.get('textModel'))
                        for e in opts] != want:
        errs.append('CFW.xml options menu invalid')
    if root.find(f".//raBoolModel[@id='{check}']") is None:
        errs.append('CFW.xml options checkbox model missing')
    pc = [(e.tag, e.get('model'), e.get('action')) for e in popup.find('components')]
    if popup.get('textModel') != str(first + 6) or pc != [
            ('label', str(first + 7), None), ('button', str(first + 8), '122'), ('button', str(first + 9), '123')] or \
            popup.find('components')[2].get('id') != str(ids['CF_COMP_POPUP_NO']):
        errs.append('CFW.xml popup components invalid')
    return errs


def check_xml(path):
    """raAction/raDataModel del XML == IDs reservados del bootstrap."""
    import xml.etree.ElementTree as ET
    root = ET.parse(path).getroot()
    xa = {int(e.get('id')) for e in root.iter('raAction')}
    xm = {int(e.get('id')) for e in root.iter('raDataModel')}
    actions, models, data, ids = reserved_ids()
    xd = {int(e.get('id')): e.get('modelType') for e in root.iter('raDataRequestModel')}
    errs = []
    state = str(ids['CF_STATE_NATIVE'])
    event = str(ids['CF_EVENT_TO_NATIVE'])
    page = root.find(f".//toolbarHmiState[@id='{state}']")
    link = root.find(f".//actionEvent[@id='{event}']")
    if page is None or link is None or root.find(
            f".//hmiAction[@id='{link.get('action')}'][@target='{state}']") is None:
        errs.append('CFW.xml native page navigation missing')
    else:
        radio = str(ids['CF_MODEL_RADIO'])
        if root.find(f".//raBoolModel[@id='{radio}']") is None or page.find(
                f"./components/radiobutton[@model='{radio}']") is None:
            errs.append('CFW.xml native radio missing')
        refs = {int(e.get(k)) for e in page.iter()
                for k in ('model', 'textModel', 'tooltipModel') if k in e.attrib}
        images = {int(e.get('id')) for e in root.iter('imageIdModel')}
        nstart = ids['CF_MODEL_NATIVE_FIRST']
        if refs != set(range(nstart, nstart + ids['CF_MODEL_NATIVE_COUNT'])) | images | {
                int(radio), ids['CF_MODEL_APPLIST']}:
            errs.append('CFW.xml native model bindings invalid')
        if [b.get('action') for b in page.iter('button')] != ['113','115','116','117']:
            errs.append('CFW.xml native buttons invalid')
    errs += check_templates(root, ids)
    if xd != data:
        errs.append(f'CFW.xml raDataRequestModel {sorted(set(xd.items()) ^ set(data.items()))} out of sync with reserved.h')
    if xa != actions:
        errs.append(f'CFW.xml raAction {sorted(xa ^ actions)} out of sync with reserved.h')
    if xm != models:
        errs.append(f'CFW.xml raDataModel {sorted(xm ^ models)} out of sync with reserved.h')
    return errs


def version():
    import re
    m = re.search(r'#define CF_VERSION_TEXT "CFW ([^"]+)"', (ROOT / 'src/runtime/runtime.c').read_text(encoding='utf-8'))
    return m.group(1) if m else '0'


# Menu entries the installer may create: manifests only, all loading CFW.so (CFW 0.9).
SLOTS = tuple('R%02d' % i for i in range(16))
ENTRY_XML_DIR = '/mnt/hbdebug/cicfw/entries/'
SLOT_MENUS = ('Multimedia', 'VehicleInformation', 'Settings', 'Navigation', 'Radio',
              'Phone', 'OnlineServices', 'Addressbook')


def descriptor(menu, title):
    """CFW.xml with the BMW section and entry title of one flash instance."""
    import xml.etree.ElementTree as ET
    root = ET.parse(ROOT / 'packaging/flash/CFW.xml').getroot()
    app = root.find('pluginApp')
    app.set('applicationType', menu)
    app.set('text', title)
    for state in app.find('hmiStates'):
        if state.get('text') == 'Apps':
            state.set('text', title)
    return b'<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(root, encoding='utf-8') + b'\n'


def with_mark_lists(xml, ids):
    """Entry of an app: a hidden list with a narrow first column next to each list. Not in flash: no room."""
    model, rows, action = (str(ids[k]) for k in ('CF_MODEL_MARKLIST', 'CF_MODEL_APPLIST', 'CF_ACTION_LIST'))
    old = f'<raListModel id="{rows}" />'
    if xml.count(old.encode()) != 1:
        raise ValueError('CFW.xml list model missing')
    xml = xml.replace(old.encode(), f'{old}\n      <raListModel id="{model}" />'.encode())
    for key in ('CF_COMP_PAGE_LIST', 'CF_COMP_NATIVE_LIST', 'CF_COMP_SCREEN_LIST'):
        old = f'<list id="{ids[key]}" model="{rows}" action="{action}" />'
        if xml.count(old.encode()) != 1:
            raise ValueError(f'CFW.xml {key} missing')
        xml = xml.replace(old.encode(), f"""{old}
          <list id="{ids['CF_COMP_MARKLIST'] + ids[key]}" model="{model}" action="{action}">
            <properties>
              <property id="3" value="false" />
              <property id="6" value="60" />
            </properties>
          </list>""".encode())
    return xml


def without_mark_lists(xml, ids):
    """What is left must be the template that check_xml knows."""
    import re
    xml, n = re.subn(rb'\n *<list id="\d+" model="%d".*?</list>' % ids['CF_MODEL_MARKLIST'], b'', xml, flags=re.S)
    if n != 3:
        raise ValueError(f'slot.xml: {n} lists with marks')
    return xml


def framework_abi():
    import re
    return re.search(r'#define CF_FRAMEWORK_ABI (\d+)u', (ROOT / 'src/runtime/runtime.c').read_text(encoding='utf-8')).group(1)


def stage_usb(pkg, cfwtool):
    """Raíz del USB de instalación (como el de AA): copie_scr.sh codificado + CFW/ + plugins/.
    Copia también un zip en out/CFW-<versión>-usb.zip para extraer en la raíz de un FAT32."""
    import zipfile
    usb = pkg / 'usb'
    pay = usb / 'CFW'
    pay.mkdir(parents=True, exist_ok=True)
    for n in ('CFW.so', 'CFW.xml', 'CFW.manifest'):
        shutil.copyfile(pkg / 'flash/CFW' / n, pay / n)
    for n in ('runtime.so', 'pkg.sh', 'libcicfw-gfx.so', 'LVGL-LICENCE.txt'):
        shutil.copyfile(pkg / 'hdd/cicfw' / n, pay / n)
    shutil.copyfile(ROOT / 'packaging/hdd/slots.sh', pay / 'slots.sh')
    shutil.copyfile(cfwtool, pay / 'cfwtool')
    for n in ('cfwdiagd', 'cicfw-app'):
        shutil.copyfile(pkg / 'hdd/cicfw' / n, pay / n)
    for p in (pkg / 'slots').iterdir():
        shutil.copyfile(p, pay / p.name)
    # Splash del instalador = binario LVGL (build_gfx.py) en modo --progress.
    gfx_bin = ROOT / 'out/gfx-package/CICFW_GFX/cicfw-gfx'
    if gfx_bin.is_file():
        shutil.copyfile(gfx_bin, pay / 'cfwsplash')
    else:
        print('AVISO: sin out/gfx-package (python tools/build_gfx.py): instalador sin splash')
    ver = version()
    script = (ROOT / 'packaging/installer/copie_scr.plain.sh').read_text(encoding='utf-8')
    script = script.replace('@VERSION@', ver).replace('@ABI@', framework_abi()).replace('\r\n', '\n').encode('utf-8')
    (usb / 'copie_scr.sh').write_bytes(transform(script))
    (usb / 'LEEME.TXT').write_bytes((
        'CFW ' + ver + ': extraer todo en la raiz de un USB FAT32.\r\n'
        'Insertar con el CIC ya arrancado. Informe: CFWINSTALL.TXT. Reinicia solo si cambia algo.\r\n'
        'Desinstalar: crear un archivo vacio CFW/uninstall (y CFW/uninstall_apps para borrar apps).\r\n'
        'Liberar espacio en /mnt/hbdebug: crear un archivo vacio CFW/clean_space (borra restos CicCmd*).\r\n'
        'Apps: carpeta plugins/. Las nuevas se instalan y las anteriores se actualizan solas. Gestion: Settings > CFW.\r\n'
        'Solo las apps instaladas tienen entrada BMW (menu=, max. 16).\r\n'
        'Espera a que termine la operacion y reinicia el CIC para aplicar cambios.\r\n'
        'Requiere REMOTE_HMI activo (como AAPlugin).\r\n').encode('ascii'))
    rel = ROOT / 'out' / f'CFW-{ver}-usb.zip'
    files = sorted(p for p in usb.rglob('*') if p.is_file())
    issues = check_usb(usb)
    if issues: raise ValueError(issues)
    with zipfile.ZipFile(rel, 'w', zipfile.ZIP_DEFLATED) as z:
        for p in files:
            info = zipfile.ZipInfo(p.relative_to(usb).as_posix())
            info.compress_type = zipfile.ZIP_DEFLATED
            exe = p.name in ('cfwtool', 'cfwsplash', 'cfwdiagd', 'cicfw-app') or p.suffix == '.sh'
            info.external_attr = (0o100755 if exe else 0o100644) << 16
            z.writestr(info, p.read_bytes())
    print(f'USB: {usb}  zip: {rel}')
    return usb


def check_usb(usb):
    errs = []
    need = ['copie_scr.sh', 'CFW/cfwtool', 'CFW/CFW.so', 'CFW/CFW.xml', 'CFW/CFW.manifest',
            'CFW/runtime.so', 'CFW/pkg.sh', 'CFW/slots.sh', 'CFW/libcicfw-gfx.so', 'CFW/cfwdiagd', 'CFW/cicfw-app',
            'LEEME.TXT', 'CFW/LVGL-LICENCE.txt',
            'CFW/slot.xml', 'CFW/slot.manifest']
    allowed = set(need) | {'CFW/cfwsplash'}
    for path in usb.rglob('*'):
        if path.is_file() and path.relative_to(usb).as_posix() not in allowed:
            errs.append('Unexpected production file: '+str(path))
        if path.is_file() and local_paths(path.read_bytes()):
            errs.append('Local path in '+path.name)
    for n in need:
        if not (usb / n).is_file():
            errs.append(f'usb missing {n}')
    plain = transform((usb / 'copie_scr.sh').read_bytes())
    if not plain.startswith(b'#!/bin/ksh') or b'@VERSION@' in plain or b'@ABI@' in plain or b'\r' in plain:
        errs.append('copie_scr.sh does not decode to the installer script')
    return errs


# C library functions an isolated app may use (sdk/include-app/libc). Everything else is cfw_*.
APP_LIBC = '''memcpy memmove memset memchr memcmp strlen strcmp strncmp strcpy strncpy strcat strncat strchr strrchr
strstr malloc calloc realloc free abort abs atoi strtol strtoul strtod qsort snprintf vsnprintf sscanf
strcspn strspn sprintf isalnum isalpha isdigit isspace isxdigit tolower toupper
fabs floor ceil sqrt sin cos tan asin acos atan atan2 exp log log10 pow fmod'''.split()


def app_abis():
    """{function of app.h: framework ABI in which it appeared}, complete and possible."""
    import re
    lines = (ROOT / 'tools/app_abi.txt').read_text(encoding='ascii').splitlines()
    pairs = [line.split() for line in lines if line and not line.startswith('#')]
    table = {name: int(abi) for name, abi in pairs}
    declared = set(re.findall(r'\b(cfw_\w+)\(', (ROOT / 'include/cicfw/app.h').read_text(encoding='utf-8'))) - {'cfw_app_query'}
    if len(table) != len(pairs) or set(table) != declared:
        raise ValueError('tools/app_abi.txt does not match app.h: ' + (', '.join(sorted(set(table) ^ declared)) or 'repeated line'))
    wrong = sorted(n for n, abi in table.items() if not 5 <= abi <= int(framework_abi()))
    if wrong:
        raise ValueError('tools/app_abi.txt: ABI outside 5 to %s: %s' % (framework_abi(), ', '.join(wrong)))
    return table


def build_app_host(t, sdk, b):
    """cicfw-app: process of the type=app plugins. LVGL is linked in, like in the working renderers."""
    from fetch_lvgl import prepare
    dep, sources = prepare()
    out = b / 'app'
    out.mkdir(exist_ok=True)
    flags = ['-m4', '-ml', '-Os', '-std=gnu99', '-Wall', '-D_QNX_SOURCE', '-DLV_CONF_INCLUDE_SIMPLE',
             '-I' + str(sdk / 'include'), '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src'), '-I' + str(dep)]
    headers = b''.join(p.read_bytes() for p in sorted((sdk / 'include').rglob('*.h')))
    key = hashlib.sha256(headers + ' '.join(relative(flags)).encode()).digest()
    objects, todo = [], []
    for i, source in enumerate(sources):  # LVGL does not change: reuse its objects
        obj = out / f'{i:03d}_{source.stem}_{hashlib.sha256(key + source.read_bytes()).hexdigest()[:16]}.o'
        if not obj.exists():
            todo.append((source, obj))
        objects.append(obj)
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda x: t.run('ntosh-gcc-3.3.5', [*flags, '-c', x[0], '-o', x[1]]), todo))
    for name in ('src/app/host.c', 'src/app/pcm.c', 'src/ui/ui.c', 'src/diag/client.c', 'src/diag/moip.c'):
        obj = out / (Path(name).stem + '.o')
        t.run('ntosh-gcc-3.3.5', [*flags, '-c', ROOT / name, '-o', obj])
        objects.append(obj)
    contract = out / 'contract.o'
    t.run('ntosh-gcc-3.3.5', [*flags, '-c', ROOT / 'src/lvgl/contract.c', '-o', contract])
    binary = b / 'cicfw-app'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-Wl,-E', *[p.relative_to(ROOT).as_posix() for p in [*objects, contract]],
                              '-lsocket', '-lm', '-o', binary])
    t.run('ntosh-strip', [binary])
    elf = check_elf.Elf(binary)
    symbols = elf.symbols()
    own = sorted(n for n, s in symbols.items() if s[2] and n.startswith(('cfw_', 'cicfw_ui_', 'cicfw_lvgl_', 'lv_', '_lv_')))
    libc = check_elf.Elf(t.libc).symbols()
    libm = check_elf.Elf(t.target / 'shle/lib/libm.so.2').symbols()
    missing = [n for n in APP_LIBC if not any(lib.get(n, (0, 0, 0))[2] for lib in (libc, libm))]
    if missing or set(elf.needed()) != {'libc.so.2', 'libm.so.2', 'libsocket.so.2'}:  # libm: for the apps
        raise ValueError(f'cicfw-app: missing {missing}, needs {elf.needed()}')
    abis = app_abis()
    if set(abis) - set(own):
        raise ValueError('cicfw-app does not export: ' + ', '.join(sorted(set(abis) - set(own))))
    listing = sdk / 'lib/app/symbols.txt'
    listing.parent.mkdir(parents=True, exist_ok=True)
    listing.write_text(''.join('%s %d\n' % (n, abis.get(n, 5)) for n in [*own, *sorted(APP_LIBC)]), encoding='ascii', newline='\n')
    return binary


def main():
    from build_ui import build as build_components
    _, lvgl_sdk = build_components()  # compatibility SDK only
    t = Tool()
    out = ROOT / 'out'
    b = out / 'build'
    stubs = b / 'stubs'
    for d in (b, stubs):
        d.mkdir(parents=True, exist_ok=True)

    loader_o = b / 'loader.o'
    t.run('ntosh-gcc-3.3.5', CFLAGS + ['-c', ROOT / 'src/bootstrap/loader.c', '-o', loader_o])
    # One bootstrap for every entry: the manifest name picks the route (CFW -> Settings,
    # Rnn -> plugin through routes.ini). Slot entries are manifests that load this CFW.so.
    boot_o = b / 'bootstrap.o'
    t.run('ntosh-g++-3.3.5', CXXFLAGS + ['-DCF_ROUTES', '-c', ROOT / 'src/bootstrap/bootstrap.cpp',
          '-o', boot_o])
    stub_libs = [stub_lib(t, stubs, so, names) for so, names in PROVIDERS.items()]
    input_o = b / 'input.o'
    t.run('ntosh-gcc-3.3.5', CFLAGS + ['-c', ROOT / 'src/runtime/input.c', '-o', input_o])
    input_map_o=b / 'input_map.o'
    t.run('ntosh-gcc-3.3.5',CFLAGS+['-c',ROOT / 'src/bootstrap/input_map.c','-o',input_map_o])
    input_parcel_o=b / 'input_parcel.o'
    t.run('ntosh-gcc-3.3.5',CFLAGS+['-c',ROOT / 'src/bootstrap/input_parcel.c','-o',input_parcel_o])
    cf_so = link(t, b / 'CFW.so', 'CFW.so', [boot_o, loader_o, input_o,input_map_o,input_parcel_o], stub_libs,
                 exports=('pluginAppInfo', 'cf_create', 'cf_destroy'))

    # Public graphics provider: no LVGL, no dependency on the demo executable.
    from build_gfx import PROVIDERS as GFX_PROVIDERS
    gfx_objs=[]
    for name in ('sdk', 'qnx_backend', 'lmgr', 'pixels'):
        obj=b / ('sdk_' + name + '.o')
        t.run('ntosh-gcc-3.3.5', CFLAGS + ['-std=gnu99', '-D_QNX_SOURCE',
              '-c', ROOT / ('src/gfx/' + name + '.c'), '-o', obj])
        gfx_objs.append(obj)
    gfx_stubs=[stub_lib(t,stubs,name,symbols) for name,symbols in GFX_PROVIDERS.items()]
    gfx_so=link(t,b / 'libcicfw-gfx.so','libcicfw-gfx.so',gfx_objs,gfx_stubs)

    rt_objs = []
    for n in RUNTIME_SOURCES:
        o = b / (Path(n).stem + '.o')
        t.run('ntosh-gcc-3.3.5', CFLAGS + ['-DCF_ROUTES', '-c', ROOT / n, '-o', o])
        rt_objs.append(o)
    rt_so = link(t, b / 'runtime.so', 'runtime.so', rt_objs, [])
    tool_o = b / 'cfwtool.o'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-Os', '-Wall', '-c', ROOT / 'src/tools/cfwtool.c', '-o', tool_o])
    cfwtool = b / 'cfwtool'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', tool_o, '-o', cfwtool])
    t.run('ntosh-strip', [cfwtool])
    diag_objs = []
    for n in ('diagd', 'moip'):
        diag_objs.append(b / (n + '.o'))
        t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', '-Os', '-std=gnu99', '-Wall', '-D_QNX_SOURCE', '-I' + str(ROOT / 'include'),
              '-I' + str(ROOT / 'src'), '-c', ROOT / ('src/diag/' + n + '.c'), '-o', diag_objs[-1]])
    diagd = b / 'cfwdiagd'
    t.run('ntosh-gcc-3.3.5', ['-m4', '-ml', *diag_objs, '-lsocket', '-o', diagd])
    t.run('ntosh-strip', [diagd])
    app_host = build_app_host(t, lvgl_sdk, b)
    pkg = out / 'pkg'
    if pkg.exists():
        shutil.rmtree(pkg)
    flash, hdd = pkg / 'flash/CFW', pkg / 'hdd/cicfw'
    flash.mkdir(parents=True)
    hdd.mkdir(parents=True)
    shutil.copyfile(cf_so, flash / 'CFW.so')
    (flash / 'CFW.xml').write_bytes(descriptor('Settings', 'CFW'))
    shutil.copyfile(ROOT / 'packaging/flash/CFW.manifest', flash / 'CFW.manifest')
    slots = pkg / 'slots'
    slots.mkdir()
    slot = descriptor('Multimedia', '@TITLE@').replace(b'applicationType="Multimedia"', b'applicationType="@MENU@"')
    (slots / 'slot.xml').write_bytes(with_mark_lists(slot, reserved_ids()[3]))
    (slots / 'slot.manifest').write_bytes((ROOT / 'packaging/flash/CFW.manifest').read_bytes()
        .replace(b'<name>CFW</name>', b'<name>@NAME@</name>')
        .replace(b'/usr/Hmi/data/ro/Plugins/CFW/CFW.xml', ENTRY_XML_DIR.encode() + b'@NAME@.xml'))
    if b'Plugins/CFW/CFW.so' not in (slots / 'slot.manifest').read_bytes():
        raise ValueError('slot.manifest must load CFW.so')
    shutil.copyfile(rt_so, hdd / 'runtime.so')
    shutil.copyfile(diagd, hdd / 'cfwdiagd')
    shutil.copyfile(app_host, hdd / 'cicfw-app')
    shutil.copyfile(gfx_so,hdd / 'libcicfw-gfx.so')
    shutil.copyfile(gfx_so,lvgl_sdk / 'lib/sh4/libcicfw-gfx.so')
    shutil.copyfile(lvgl_sdk / 'LVGL-LICENCE.txt', hdd / 'LVGL-LICENCE.txt')
    shutil.copyfile(ROOT / 'packaging/hdd/pkg.sh', hdd / 'pkg.sh')
    usb_files = stage_usb(pkg, cfwtool)

    errors = check_elf.check_bootstrap(flash / 'CFW.so', set(PROVIDERS))
    slot_xml = pkg / 'slots/slot.xml'
    errors += check_xml(flash / 'CFW.xml')
    test_xml = b / 'slot-check.xml'
    test_xml.write_bytes(without_mark_lists(slot_xml.read_bytes(), reserved_ids()[3]).replace(b'@MENU@', b'Multimedia').replace(b'@TITLE@', b'X'))
    errors += ['slot.xml: ' + e for e in check_xml(test_xml)]
    errors += check_elf.check_runtime(hdd / 'runtime.so')
    gfx_elf=check_elf.Elf(hdd / 'libcicfw-gfx.so')
    errors += check_elf.common(gfx_elf)
    if not gfx_elf.symbols().get('cicfw_gfx_query'):
        errors.append('graphics SDK query not exported')
    if not set(gfx_elf.needed()) <= check_elf.SYSTEM_LIBS | set(GFX_PROVIDERS):
        errors.append('unexpected graphics SDK dependencies')
    total, lines = 0, []
    for p in sorted(pkg.rglob('*')):
        if p.is_file():
            data = p.read_bytes()
            if 'flash' in p.parts:
                total += len(data)
            lines.append(f'{len(data):8d}  {hashlib.sha256(data).hexdigest()}  {p.relative_to(pkg).as_posix()}')
    errors += check_usb(usb_files)
    if total > check_elf.FLASH_BUDGET:
        errors.append(f'flash total {total} > {check_elf.FLASH_BUDGET}')
    receipt = ['CIC framework build receipt (build only: NOT a car test)',
               *lines, f'flash total bytes: {total} / {check_elf.FLASH_BUDGET}',
               'checks: ' + ('OK' if not errors else 'FAIL'), *errors]
    (out / 'receipt.txt').write_text('\n'.join(receipt) + '\n')
    print('\n'.join(receipt))
    if not errors:
        import json
        from build_lvgl import write_manifest
        previous=json.loads((lvgl_sdk/'lvgl-sdk.json').read_text())
        write_manifest(lvgl_sdk,previous['revision'],previous['dirty_headers'],
                       previous['contract'],previous['build_inputs'])
        from export_sdk import export
        export()
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
