# SDK kit for apps and agents

CFW distributes `out/CFW-sdk.zip`: public headers, compiled libraries,
Python tools and Markdown documentation. The agent starts with `AGENTS.md`
inside the extracted ZIP, generates an app and works on `app.c` / `app.h`.
The template supplies the native/renderer/recovery coordination.

It has two templates. `cfw.py new --kind app` makes an [isolated app](apps.md), built with a free GCC and without QNX: use it for new
work. The default one makes a graphical module, which needs the QNX toolchain.

The six common components live in `libcicfw-ui.so.1`, on top of the shared LVGL:
frame with title/status, menu, tabs, confirmation, card and indicator.
Signatures: [ui.h](../../include/cicfw/ui.h). Content and callbacks belong to the plugin.

## Building and checking the SDK

From the framework root:

```text
python tools/build_ui.py --host
python tools/build.py
python tools/run_host_tests.py
python tools/validate_agent_sdk.py --sdk-zip out/CFW-sdk.zip --output ../agent-sdk-validation
```

The validation output must be new: the checker does not overwrite directories.
Host GCC and Python 3.10+ for tests/previews; QNX 6.3 SH4 toolchain for the framework
and the graphical modules. `QNX_HOST`/`QNX_TARGET` identify the QNX installation;
the compiler is not redistributed.

`build_ui.py --host` generates Windows or Linux libraries depending on the host machine.
Run it on Linux as well to deliver that platform. The SH4 build keeps
the already-compiled platforms only if their inputs are still consistent.
After adding a platform or updating documents, run
`python tools/export_sdk.py` to regenerate the complete kit and its hashes.

## Contracts and verification scope

- `sdk.json`: complete inventory of the kit; the app's `sdk.lock.json` pins its hash.
- `lvgl-sdk.json`: graphics inventory. `ui-sdk.json`: UI provider inputs.
- Existing module ABI V1 and LVGL contract preserved. UI has its own contract
  and SONAME `libcicfw-ui.so.1`; it is only loaded in renderer processes.
- `new/check/build/preview/package` do not deploy to USB, flash or vehicle.
- Preview and component tests: real LVGL and UI on host; CIC graphics
  simulated in the process tests. SH4 build: architecture, imports and paths
  are checked.

CFW and each plugin are installed separately.
