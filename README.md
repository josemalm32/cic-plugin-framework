# CIC Plugin Framework (CFW)

Run your own apps on the BMW **CIC HIGH** head unit (QNX 6.3, SH4).

CFW adds **Settings > CFW** to the CIC. From there you install apps from a USB stick onto the HDD, and each app gets its own
entry in the BMW menu it chooses (Multimedia, Vehicle information, Navigation, ...). Apps can draw native BMW screens, use
their own graphics, start with the car and read the car's control units. Nothing needs a phone, a PC or a server while driving.

<p align="center">
  <img src="docs/images/native-player.png" width="70%" alt="Native BMW HMI page built with CFW">
</p>
<p align="center">
  <img src="docs/images/n57-drive.png" width="49%" alt="Live Monitor: drive page">
  <img src="docs/images/n57-engine.png" width="49%" alt="Live Monitor: engine page">
</p>

*Top: a native BMW page built with CFW. Bottom: [Live Monitor](https://github.com/josemalm32/cic-live-monitor), an app on CFW.*

## Apps for CFW

| App | What it does |
|---|---|
| [BMW Diagnostics](https://github.com/josemalm32/cic-bmw-diagnostics) | read and clear fault codes of every control unit, from the CIC |
| [Live Monitor](https://github.com/josemalm32/cic-live-monitor) | live engine data as BMW lists or full screen: boost, temperatures, DPF, charts |
| [BMW Alerts](https://github.com/josemalm32/cic-bmw-alerts) | notices in the BMW message line: hot coolant or oil, engine warm, DPF regeneration, fixed values |
| [xDrive](https://github.com/josemalm32/cic-xdrive) | switch xDrive off and on, watch the transfer case and clear DSC faults |

Each release has ZIPs that carry CFW and one or more apps, so one stick installs everything. The apps can run at the same time: CFW
shares one diagnosis connection between them.

## Install

1. Code `REMOTE_HMI=aktiv` in the HMI (without it the CIC shows no plugin menus).
2. Extract `CFW-<version>-usb.zip` at the root of a FAT32 stick.
3. Insert it with the CIC running. The CIC reboots when done.
4. The apps on the stick are installed too. Each one appears in its BMW section, for example **Vehicle information**.
   Add, update or remove apps later in **Settings > CFW > Install and manage apps**.

Details: [installing CFW](docs/user/install.md) · [using CFW](docs/user/using-cfw.md)

## How it works

<p align="center"><img src="docs/images/architecture.svg" width="95%" alt="CFW architecture"></p>

| Part | Where | Role |
|---|---|---|
| Bootstrap `CFW.so` | flash, under 16 KiB | connects HmiMain to CFW; one binary serves Settings and every app entry |
| App entries `R00`..`R15` | a 0.5 KiB manifest in flash, XML on the HDD | one BMW menu entry per app |
| Runtime `runtime.so` | HDD | menus, app catalog, installer, native modules, BMW adapter, logs |
| Diagnosis service `cfwdiagd` | HDD, own process | one connection to the control units, shared by all the apps |
| Isolated apps | `app.so` on the HDD, own process | BMW lists and pages, notices, graphics (LVGL), diagnosis; built with a free GCC |
| Native apps | `.so` on the HDD, loaded in HmiMain | BMW lists and pages, events, car data |
| Exec apps | own process on the HDD | own graphics (LVGL), services, diagnosis |

Everything that changes lives on the HDD and is updated without touching flash. More in [architecture](docs/design/architecture.md).

## Write an app

An app is a folder with a `plugin.ini` and its program. There are three types:

| `type` | Runs in | Compiler | Choose it for |
|---|---|---|---|
| `app` | its own process | free SH4 GCC (Docker image in the SDK) | new apps: a crash ends the app, not the BMW interface |
| `native` | HmiMain | QNX 6.3 | code that needs the BMW interface itself |
| `exec` | its own process | QNX 6.3 | existing programs and own renderers |

`python cfw.py new --kind app` from the SDK creates an isolated app ([guide](sdk/docs/apps.md)). A native one starts like this:

```ini
[plugin]
id=my-app
name=My App
version=1.0.0
type=native
lib=my_app.so
menu=VehicleInformation
```

A native module exports `cicfw_module_query` and fills a list, reacts to presses and can open BMW pages or fullscreen:

```c
#include "cicfw/module.h"

static int rows(void *self, char rows[][CICFW_ROW_MAX], int max)
{
    snprintf(rows[0], CICFW_ROW_MAX, "Hello from CFW");
    return 1;
}
```

Start here: [writing a plugin](docs/develop/plugins.md), then [isolated apps](docs/develop/apps.md), [BMW page](docs/develop/bmw-page.md),
[graphics and input](docs/develop/graphics-input.md) and the [agent SDK](docs/develop/agent-sdk.md) (`out/CFW-sdk.zip`, a
template project with tools).

### Car diagnosis from the CIC

Apps use the [shared service](docs/develop/moip-api.md#shared-service), which queues their requests over one connection. A tool can also open
a connection of its own:

```c
#include "cicfw/diag.h"

CicFwMoip m; CicFwDiagFrame reply; unsigned nrc;
if (!cicfw_moip_open(&m, 0, cicfw_clock_ms() + 10000u)) {
    unsigned char req[] = { 0x1A, 0x80 };                    /* KWP identification */
    if (cicfw_diag_query(&m, 0x12 /* DDE */, req, sizeof req, &reply, &nrc, 3000, 5000) == 0)
        /* reply.bytes[0] == 0x5A */;
    cicfw_moip_close(&m);
}
```

Read-only allowlist plus clear-all-DTC, no cable. See the [MOIP API](docs/develop/moip-api.md).

## Building

Requirements: Python 3.10+, a host GCC and the QNX 6.3 SH toolchain (`ntosh-*-3.3.5`, `QNX_HOST`/`QNX_TARGET`, default
`C:/QNX630`).

```powershell
python tools/build_lvgl.py --host   # host LVGL and UI libraries (needed by the tests)
python tools/build_ui.py --host
python tools/run_host_tests.py      # host tests
python tools/build_gfx.py           # graphics provider and installer splash
python tools/build.py               # bootstrap, runtime, USB package, SDK
```

Output in `out/` (not in Git):

| File | Content |
|---|---|
| `out/CFW-<version>-usb.zip` | the installer: extract at the root of a FAT32 stick |
| `out/CFW-sdk.zip` | SDK for app developers |
| `out/pkg/` | flash, HDD and USB trees |
| `out/receipt.txt` | sizes and SHA-256 of every file |

The build checks the SH4 ELF files, the XML descriptors and the flash budget, and never deploys to a car.

## Repository

```text
include/cicfw/       public C headers: app.h, module.h, runtime.h, gfx.h, ui.h, lvgl.h, diag.h, diagc.h
src/bootstrap/       flash bootstrap and loader
src/runtime/         runtime: menus, catalog, modules, BMW adapter, logs
src/app/             host process and supervisor of isolated apps
src/gfx/             graphics provider, LVGL renderer, installer splash
src/diag/            shared diagnosis service, its client, MOIP transport and the moipq tool
src/tools/           cfwtool (installer helper)
packaging/           flash XML and manifest, USB installer, HDD scripts
sdk/                 agent SDK sources (exported to out/CFW-sdk.zip)
examples/            native demo, isolated app demo and emulator labs
tests/host/          host tests
tools/               build and check scripts
docs/                documentation (index: docs/README.md)
```

All documentation: [docs/README.md](docs/README.md) · [Changelog](docs/changelog.md) · Project rules: [AGENTS.md](AGENTS.md)

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md): free to use, modify and share for noncommercial purposes. For commercial use
(sales, paid installations, bundling with a paid product or service) contact [josemalm32](https://github.com/josemalm32).
Attribution and third-party terms: [NOTICE.md](NOTICE.md).
