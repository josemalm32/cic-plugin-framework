#!/usr/bin/env python3
"""Compila y ejecuta los tests host (gcc nativo, C89 estricto). No toca el vehículo."""
import pathlib
import subprocess
import sys
import os

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "out" / "host"

TESTS = {
    "test_input": ["tests/host/test_input.c", "src/runtime/input.c"],
    "test_requests": ["tests/host/test_requests.c", "src/runtime/requests.c"],
    "test_logquota": ["tests/host/test_logquota.c", "src/runtime/logquota.c"],
    "test_focus": ["tests/host/test_focus.c", "src/runtime/focus.c"],
    "test_autoguard": ["tests/host/test_autoguard.c", "src/runtime/autoguard.c"],
    "test_camguard": ["tests/host/test_camguard.c", "src/runtime/camguard.c"],
    "test_input_map": ["tests/host/test_input_map.c", "src/bootstrap/input_map.c", "src/runtime/input.c"],
    "test_input_parcel": ["tests/host/test_input_parcel.c", "src/bootstrap/input_parcel.c", "src/runtime/input.c"],
    "test_gfx_sdk": ["tests/host/test_gfx_sdk.c"],
    "test_loader": ["tests/host/test_loader.c", "src/bootstrap/loader.c"],
    "test_gfx_pixels": ["tests/host/test_gfx_pixels.c", "src/gfx/pixels.c"],
    "test_gfx_lmgr": ["tests/host/test_gfx_lmgr.c", "src/gfx/lmgr.c", "src/gfx/pixels.c"],
    "test_gfx_qnx": ["tests/host/test_gfx_qnx.c"],
    "test_gfx_swap": ["tests/host/test_gfx_swap.c", "src/gfx/lmgr.c", "src/gfx/pixels.c"],
    "test_routes": ["tests/host/test_routes.c", "src/runtime/menu.c",
                    "src/runtime/catalog.c", "src/runtime/plugin_ini.c"],
    "test_plugins": ["tests/host/test_plugins.c", "src/runtime/plugin_ini.c",
                     "src/runtime/catalog.c", "src/runtime/menu.c", "src/runtime/cic_hmi.c"],
    "test_modules": ["tests/host/test_modules.c", "src/runtime/modules.c",
                     "examples/native-demo/native_demo.c"],
    "test_moip_diag": ["tests/host/test_moip_diag.c", "src/diag/moip.c"],
    "moipq": ["src/diag/moipq.c", "src/diag/moip.c"],
    "test_notice": ["tests/host/test_notice.c", "src/runtime/notice.c", "src/runtime/cic_hmi.c"],
    "test_sound": ["tests/host/test_sound.c", "src/runtime/sound.c"],
    "cfwdiagd": ["src/diag/diagd.c", "src/diag/moip.c"],
    "diagc_tool": ["tests/host/diagc_tool.c", "src/diag/client.c", "src/diag/moip.c"],
}

FLAGS = ["-std=c89", "-pedantic", "-Wall", "-Wextra", "-Werror", "-O1",
         "-I", str(ROOT / "include"), "-I", str(ROOT / "src")]


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    rc = 0
    for name, srcs in TESTS.items():
        exe = OUT / (name + ".exe")
        extra = ["-std=gnu99"] if name in ("test_gfx_qnx", "test_gfx_swap", "test_gfx_sdk") else []
        if name == "test_routes":
            extra = ["-DCF_ROUTES"]
        if name == "test_plugins":
            extra = ["-Wno-pedantic"]  # cic_hmi.c convierte dlsym a punteros a función
        libs = ["-lws2_32"] if os.name == "nt" and name in ("test_moip_diag", "moipq") else []
        if name in ("test_moip_diag", "moipq"):
            extra = ["-std=gnu99"] if os.name != "nt" else []
        if name in ("cfwdiagd", "diagc_tool"):
            extra = ["-std=gnu99"]
            libs = ["-lws2_32", "-static"] if os.name == "nt" else ["-lpthread"]
        if name == "test_autoguard":
            extra = ["-std=gnu99"]
        if name == "test_notice":
            extra = ["-Wno-pedantic"]
        if name in ("test_gfx_qnx", "test_gfx_swap") and os.name == "nt":
            libs = ["-static"]  # clock_gettime: no winpthread DLL in PATH
        cmd = ["gcc", *FLAGS, *extra, *[str(ROOT / s) for s in srcs], "-o", str(exe), *libs]
        if subprocess.call(cmd) != 0:
            print(f"BUILD FAIL {name}")
            rc = 1
            continue
        if name in ("moipq", "cfwdiagd", "diagc_tool"):
            continue
        if subprocess.call([str(exe)], cwd=ROOT) != 0:
            rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_moip_fake.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_diagd.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_gfx_tools.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_gfx_launcher.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_hmi_lab.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_installer.py')]) != 0:
        rc = 1
    if subprocess.call([sys.executable, str(ROOT / 'tests/host/test_lvgl_sdk.py')]) != 0:
        rc = 1
    for name in ('test_sdk_export.py','test_agent_sdk.py','test_agent_sdk_lifecycle.py','test_sdk_docs.py','test_app_abi.py','test_app_isolation.py'):
        if subprocess.call([sys.executable,str(ROOT/'tests/host'/name)]) != 0:rc=1
    sdk=ROOT/'out/sdk';platform='windows' if os.name=='nt' else 'linux'
    lib=sdk/'lib'/platform
    env=os.environ.copy();env['PATH']=str(lib)+os.pathsep+env.get('PATH','')
    env['LD_LIBRARY_PATH']=str(lib)+os.pathsep+env.get('LD_LIBRARY_PATH','')
    flags=['gcc','-std=gnu99','-Wall','-Wextra','-Werror','-I'+str(sdk/'include')]
    libraries=([str(lib/'libcicfw-ui.dll.a'),str(lib/'libcicfw-lvgl8.dll.a')] if os.name=='nt' else
               [str(lib/'libcicfw-ui.so.1'),str(lib/'libcicfw-lvgl8.so.1'),'-lm'])
    ui_test=OUT/('test_ui_shared.exe' if os.name=='nt' else 'test_ui_shared')
    if subprocess.call([*flags,str(ROOT/'tests/host/test_ui.c'),*libraries,'-o',str(ui_test)]) != 0:
        rc=1
    elif subprocess.call([str(ui_test)],env=env) != 0:rc=1
    mismatch=OUT/('test_ui_contract.exe' if os.name=='nt' else 'test_ui_contract')
    lvgl=[str(lib/'libcicfw-lvgl8.dll.a')] if os.name=='nt' else [str(lib/'libcicfw-lvgl8.so.1'),'-lm']
    if subprocess.call([*flags,str(ROOT/'tests/host/test_ui_contract.c'),str(ROOT/'src/ui/ui.c'),
                        *lvgl,'-o',str(mismatch)]) != 0:rc=1
    elif subprocess.call([str(mismatch)],env=env) != 0:rc=1
    return rc


if __name__ == "__main__":
    sys.exit(main())
