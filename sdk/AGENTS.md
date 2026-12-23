# CFW SDK: entry point for agents

This directory is the complete public SDK. You can develop a plugin with its
headers, libraries and tools without access to the CFW repository, firmware,
private BMW sources or LVGL engine sources.

## Two kinds of app

- **Isolated app** (`new --kind app`): `type=app`, built with a free GCC, no QNX files, own process. Prefer it for new work.
  Everything it needs is in [Isolated apps](docs/apps.md) and [app.h](include/cicfw/app.h).
- **Graphical module** (`new`, default): `type=native`, needs the QNX toolchain. The rest of this file is about it.

## Read in this order

1. [Quick start](docs/quickstart.md): requirements and first project.
2. [Components](docs/components.md): API and compiled reference recipes.
3. [Lifecycle, input and focus](docs/lifecycle.md), including [native navigation](docs/lifecycle.md#native-list-navigation).
4. [Build, tests and preview](docs/build-preview.md): required evidence.
5. [Package and error recovery](docs/packaging-recovery.md): verifiable delivery.
6. [Task template](docs/agent-task.md): specify the work before editing.

The current signatures are in [ui.h](include/cicfw/ui.h),
[module.h](include/cicfw/module.h), [lvgl.h](include/cicfw/lvgl.h) and
[gfx.h](include/cicfw/gfx.h). Do not redefine their structures nor invent services.
The [graphical template](templates/graphical/app.c) shows the components together.

## Minimal walkthrough

`SDK` is the extracted folder containing this file and `cfw.py`; `PROJECT` is
a new directory. Replace both paths and quote them if they contain spaces.
Run the commands from any directory:

```text
python SDK/cfw.py new --id demo --name Demo --output PROJECT
python SDK/cfw.py check --project PROJECT --target host
python SDK/cfw.py build --project PROJECT --target sh4
python SDK/cfw.py preview --project PROJECT
python SDK/cfw.py package --project PROJECT
```

## What to edit and what to keep

Edit `app.c`, `app.h` and `plugin.ini` of the generated project for its content,
behavior and metadata. First read its own `AGENTS.md`. The native adapter,
renderer, transport and recoverer are infrastructure supplied by the SDK:
keep their coordination of processes, focus and exit. A change to that
infrastructure requires an explicit task and its lifecycle tests.

`plugin.ini` keys: `id`, `name` (entry title, max. 31 UTF-8 bytes), `version`,
`type=native`, `lib=module.so`, `min_framework`, optional `autostart` and `menu`.
`menu` is the BMW section where CFW 0.8.6 creates the app's own entry:
`Multimedia` (default), `VehicleInformation`, `Settings`, `Navigation`, `Radio`, `Phone`,
`OnlineServices` or `Addressbook`. The entry is created by the CFW USB installer (max. 4
apps per car); without it the app is opened from Ajustes > Ajustes CFW. Older CFW
versions ignore `menu` and list the app under Apps.

`sdk.json` inventories and verifies all distributed files except itself;
`sdk.lock.json` in each project pins the SHA256 of that manifest. Keep the
exact SDK used to build. `lvgl-sdk.json` additionally describes the inventory
of graphics headers/libraries. Do not disable integrity to work around errors.

## Mandatory limits

- Use the public C ABI: no STL, exceptions, BMW objects or C++ memory
  ownership crossing the module contract. Do not copy private backends.
- UI and LVGL live exclusively in the renderer and its UI thread. The module
  hosted in HmiMain and the recoverer do not depend on UI/LVGL.
- Do not block HmiMain nor the UI thread with network, files, diagnostics or waits.
  Use separate work and deliver data snapshots to the renderer.
- BACK always reaches the common navigation. Real visibility governs focus;
  do not invent a MENU key to replace it.
- Do not recompile nor copy the LVGL engine into the plugin; link the SDK libraries.
  Do not unload a library with pending callbacks, jobs or instances.
- Local/demo data by default. A diagnostic access needs explicit scope and permission;
  the SDK does not grant permissions nor provide PRG or firmware.
- Do not include credentials, keys, firmware or private data in sources or ZIP.
  Compiling or packaging never authorizes deploying to USB, flash or vehicle.

## Done means

Deliver the code, 800×480 and 1280×480 preview, result of the input cases,
SH4 build and package with a verifiable receipt. Distinguish what was verified on host, what was
compiled for SH4 and any real test authorized and performed. Host and SH4
do not prove operation in the car. List the pending verifications.
