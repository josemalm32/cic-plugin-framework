# First plugin with the extracted SDK

Start with [AGENTS.md](../AGENTS.md). Extract the whole SDK, keeping its
structure. There is no need to clone CFW or to have another plugin's private sources.

## Choose the type of app

| | Isolated app | Graphical module |
|---|---|---|
| `new` option | `--kind app` | none (default) |
| Compiler for the CIC | free GCC | QNX 6.3 |
| Runs in | its own process | the BMW interface |
| Preview on the PC | no | yes |

Use an isolated app for new work.

## Isolated app, without QNX

You need Python 3.10 or later and one of these compilers:

- Docker (Windows, Linux or Mac): `docker build -t cfw-sh4-free SDK/toolchain`
- Debian or Ubuntu: `apt install gcc-sh4-linux-gnu`

```text
python SDK/cfw.py new --kind app --id demo --name Demo --output PROJECT
python SDK/cfw.py check --project PROJECT --target sh4
python SDK/cfw.py build --project PROJECT --target sh4
python SDK/cfw.py package --project PROJECT
```

Edit `app.c` and `plugin.ini` in the project. The result is `dist/demo.zip`: extract it at the root of the CFW stick and install it
from **Settings > CFW > Install and manage apps**. The full guide is [Isolated apps](apps.md).

The rest of this page is about the graphical module.

## Tools for the graphical module

You need Python 3.10 or later with its standard library. Do not install Python packages, Node
or CMake to follow this walkthrough. The preview needs a host GCC and the
platform libraries included in the SDK: Linux or Windows. On Windows use
a GCC compatible with the kit's Windows libraries; a Linux binary will not work.
`CFW_HOST_CC` selects the host compiler; `CFW_SH4_CC`, the SH4
compiler. Use paths to executables, not a string of shell options.

For SH4 you need the QNX 6.3 SH little-endian compiler and its sysroot. Set
`QNX_HOST` to the host tools root and `QNX_TARGET` to the target root
of that installation, and check that the compiler tools are accessible.
Do not point these variables to the CFW SDK folder nor to an ARM/NBT toolchain.
The CFW SDK does not distribute the QNX installation nor download tools for you.

PowerShell example with paths chosen by you:

```powershell
$env:CFW_SDK_DIR = 'C:/desarrollo/CFW SDK'
$env:QNX_HOST = 'C:/QNX630/host/win32/x86'
$env:QNX_TARGET = 'C:/QNX630/target/qnx6'
```

`CFW_SDK_DIR` identifies the SDK to the agent and to your scripts; the CLI finds its
own root from `cfw.py`, never from the checkout nor from the current directory.

## Create, verify, build and deliver a graphical module

In the following commands replace `SDK` with the extracted folder and `PROJECT`
with a new output folder. They are path placeholders, not shell variables.

```text
python SDK/cfw.py new --id demo --name Demo --output PROJECT
python SDK/cfw.py check --project PROJECT --target host
python SDK/cfw.py build --project PROJECT --target sh4
python SDK/cfw.py preview --project PROJECT
python SDK/cfw.py package --project PROJECT
```

For example, a path with spaces is written as `python "C:/desarrollo/CFW
SDK/cfw.py" check --project "C:/desarrollo/Mi plugin" --target host`.
`new` validates ID, name and destination; it does not overwrite an existing project.
The name accepts at most 31 UTF-8 bytes and the version 15 safe characters,
the same as the CFW installer; the CLI re-checks the edited metadata.
If it already exists, keep its changes and use another output to generate a base.

Open the project's `AGENTS.md`. Keep its `sdk.lock.json`; edit `app.c` and
`app.h` to create the interface, and `plugin.ini` for its metadata. The template
already supplies the native adapter, renderer, transport and recovery. Set `menu=` in
`plugin.ini` to choose the BMW section of the app's entry (see `AGENTS.md`).

The example uses demo data and teaches frame/status, menu, tabs, confirmation,
card and gauge. Start by modifying its texts and data; review the
[recipes](components.md) and the [lifecycle](lifecycle.md) before adding asynchronous
work. After each change run check and preview; before delivering build
SH4 and package. The host executable ends up in `build/host/preview` (with `.exe` on
Windows); SH4 generates `build/sh4/module.so`, `renderer`, `recovery` and
`provenance.json`. The screenshots are `preview/800x480.png` and `preview/1280x480.png`;
the delivery is `dist/<id>.zip` with `dist/receipt.json`. These paths are relative
to the project. Keep screenshots, results and receipt together with the delivery.

If a step fails, consult [common errors](packaging-recovery.md); do not copy
libraries from another SDK to continue. Physical installation requires a
separate, explicitly authorized task.
