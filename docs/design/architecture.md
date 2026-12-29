# Architecture

```mermaid
flowchart TB
    accTitle: CFW architecture
    accDescr: The USB stick installs a small bootstrap and the menu manifests in flash, and the rest on the HDD. HmiMain loads the bootstrap from flash, and the bootstrap loads the runtime from the HDD. The runtime loads native modules inside HmiMain and starts isolated and exec apps as separate processes. A native module can start a renderer of its own. The apps share one diagnosis service, which talks to the control units of the car.

    usb["<b>USB stick (FAT32)</b><br/>installer, CFW, apps"]

    subgraph flash["Flash (EFS_RO)"]
        direction LR
        cfw["<b>CFW</b><br/>under 16 KiB, in Settings even without HDD"]
        entries["<b>R00..R15</b><br/>one BMW menu entry per app"]
        cfw ~~~ entries
    end

    subgraph hdd["HDD (/mnt/hbdebug/cicfw)"]
        direction LR
        files["<b>CFW files</b><br/>runtime, graphics, XML of the entries"]
        apps["<b>Apps and data</b><br/>survive CFW upgrades"]
        files ~~~ apps
    end

    subgraph hmi["HmiMain (HMI thread)"]
        direction LR
        bootstrap["<b>Bootstrap</b><br/>factory, trampolines, loader"]
        runtime["<b>Runtime</b><br/>menu, catalog, installer, log"]
        native["<b>Native modules</b><br/>trusted code only: a crash ends HmiMain"]
        bootstrap -->|on demand| runtime -->|dlopen| native
    end

    subgraph own["Own processes: a crash does not affect HmiMain"]
        direction LR
        isolated["<b>Isolated apps</b><br/>app.so in cicfw-app"]
        exec["<b>Exec apps, renderers</b><br/>LVGL, services"]
        isolated ~~~ exec
    end

    diagd["<b>Diagnosis service</b><br/>cfwdiagd, one session for all apps"]
    ecus(["Control units"])

    usb --> flash & hdd
    flash -->|CFW.so| hmi
    hdd -->|runtime.so, native apps| hmi
    hmi -->|starts| own
    own -->|requests| diagd
    diagd <-->|MOIP| ecus

    click entries href "https://github.com/josemalm32/cic-plugin-framework/blob/main/docs/develop/menu-entries.md" "BMW menu entries" _blank
    click native href "https://github.com/josemalm32/cic-plugin-framework/blob/main/docs/develop/plugins.md" "Writing a plugin" _blank
    click isolated href "https://github.com/josemalm32/cic-plugin-framework/blob/main/docs/develop/apps.md" "Isolated apps" _blank
    click diagd href "https://github.com/josemalm32/cic-plugin-framework/blob/main/docs/develop/moip-api.md#shared-service" "Shared diagnosis service" _blank

    classDef core stroke:#d98a00,stroke-width:3px
    class runtime core
```

Rules: no STL, exceptions or BMW objects cross the public C API. HMI calls stay on the HMI thread; diagnosis and blocking I/O stay
off it. The runtime is never unloaded, and installing or removing apps runs in a separate process (`pkg.sh`). Files on the
HDD: [HDD layout](../develop/plugins.md#hdd-layout).

## Why two layers

The CIC reads a plugin's XML (`DescFile`) when HmiMain starts, before the HDD is guaranteed. So a small, stable
**bootstrap** lives in flash with a reserved **generic** XML, and everything that changes lives on the HDD in a **runtime** that
the bootstrap loads on demand. A broken HDD never blocks the rest of the HMI.

App entries reuse the same bootstrap: each is a flash manifest that loads `CFW.so`, with its XML on the HDD. If the HDD is late,
the entry starts as soon as its XML appears ([menu entries](../develop/menu-entries.md)). The `CFW` entry keeps its XML in flash.

| Layer | Where | Size | Contains | Never contains |
|---|---|---|---|---|
| Bootstrap (`CFW.so`, shared by the `R00..R15` manifests) | flash `EFS_RO` | about 11 KiB, budget 16 KiB | factory, trampolines for reserved ids, loader state machine | diagnosis, graphics, module catalog, PRG |
| Runtime (`runtime.so`) | HDD | about 30 KiB | menu, catalog, install driver, modules, BMW adapter, log | UI engine |
| Native modules | HDD, loaded in HmiMain | per app | rows, selection, events | blocking I/O, LVGL |
| Isolated apps (`cicfw-app` + `app.so`) | HDD, own process | per app | rows, BMW pages, LVGL, diagnosis | BMW classes |
| `exec` apps, renderers | HDD, own process | per app | UI, services, diagnosis | BMW classes |
| Diagnosis service (`cfwdiagd`) | HDD, own process | one for all apps | the MOIP session and its request queue | UI, BMW classes |

Decisions that follow from this:

- The name `CFW` has three letters, like the `AAP` and `CMD` plugins.
- The bootstrap registers every handler (trampoline) in the factory. The runtime never calls `addHandler`.
- `app` and `exec` run in a separate process. `native` shares HmiMain and requires trust: see [Trust](#trust-and-isolation).
  New apps should be `app`: see [isolated apps](../develop/apps.md).
- Own graphics run in a separate process with LVGL on the layer manager, the same path the Android Auto installer splash uses.
- The public SDK is a versioned C API. Implementations may be C++ compatible with the SH4 compiler (no STL, exceptions or RTTI across
  the boundary).
- Android Auto (`cic-aa-plugin`) is not modified; its port would be a native module with the same menu rows.

## Loading

1. HmiMain reads the [manifest](../../packaging/flash/CFW.manifest) and [XML](../../packaging/flash/CFW.xml). The factory
   `cf_create` ([bootstrap.cpp](../../src/bootstrap/bootstrap.cpp)) builds one `bmw::PluginApp` from the dependencies and parameters
   BMW passes, and registers a minimal handler **without touching the HDD**.
2. On first focus (the CFW entry or an app entry), or from the deferred load, the [loader](../../src/bootstrap/loader.c) opens
   `/mnt/hbdebug/cicfw/runtime.so`, resolves `cicfw_runtime_query` and attaches. The runtime resolves the BMW symbols,
   prepares the catalog and receives the capabilities. `open` follows explicitly; later focus calls `open` on the same
   instance and never repeats `attach`.
3. [modules.c](../../src/runtime/modules.c) loads a native module, validates `cicfw_module_query` and gives it a host with a
   per-module context. `init` prepares its state, `rows` generates the list and the runtime applies the [navigation policy](../develop/contracts.md#native-list-navigation) for the active entry.
4. Libraries stay loaded until the process ends.

If the file is missing or `dlopen` fails, a retry is allowed. A loaded but incompatible ELF requires an HmiMain restart. The
runtime must not assume that `open` follows `attach` immediately: background loading calls `attach` from a `PluginApp::post` on the
HMI thread and the first `open` arrives on focus.

## Bootstrap to runtime contract

Defined in [`include/cicfw/runtime.h`](../../include/cicfw/runtime.h). The symbol
`cicfw_runtime_query` returns a `const CicFwRuntimeV1 *` owned by the runtime, valid until the process ends, with no constructors
that have external effects.

| Field | Validation (`cicfw_validate_runtime`) |
|---|---|
| `abi_major` | must equal `CICFW_RUNTIME_ABI_MAJOR` (1), otherwise INCOMPATIBLE |
| `struct_size` | at least `sizeof(CicFwRuntimeV1)`, otherwise INVALID; larger means an extension is accepted |
| `capabilities` | bits the bootstrap does not offer make it INCOMPATIBLE |
| `attach(context, native_app)` | mandatory. Two borrowed handles kept until shutdown. Does not throw or block |
| `open(context)` | mandatory |
| `shutdown(context)` | mandatory; runs on the HMI thread; cancels use of the app before it is destroyed |
| `dispatch(context, kind, id, parcel)` | mandatory; returns 1 when handled |

Statuses: `CICFW_OK` 0, `UNAVAILABLE` -1, `INCOMPATIBLE` -2, `INVALID` -3, `BUSY` -4, `INTERNAL` -5. Event kinds:
`CICFW_EV_ACTION` 1, `DATA_UPDATE` 2, `KEY` 4, `VISIBILITY` 5, `CAPABILITIES` 6. Focus (3) is synthesised by the runtime for modules
returning to their page.

Returning `CICFW_OK` from `attach` is a commitment: the runtime keeps its context and reports later problems as a degraded state.
A failed attach leaves no references or pending work and is not retried until restart.

### Loader state machine

| State | `open` | `dispatch` | `shutdown` |
|---|---|---|---|
| EMPTY | loads; missing file gives UNAVAILABLE and stays EMPTY (retry) | ignored | to SHUTDOWN |
| REJECTED | returns the stored error; no reload (needs restart) | ignored | to SHUTDOWN, no callback |
| ATTACHED | `open(context)` | `dispatch(...)` | `shutdown(context)` once |
| SHUTDOWN | UNAVAILABLE | ignored | no effect |

A missing symbol, a null or incompatible descriptor or a failed attach gives REJECTED. There is no `dlclose`: no ELF is unloaded.

### Events

The bootstrap registers one trampoline per reserved id of `CFW.xml`: actions 110 to 123 and, when the profile exports
`addDataUpdateHandler` (resolved by `dlsym`), data updates 230 to 243. A trampoline forwards `(kind, id, borrowed Parcel)` only in
ATTACHED. The Parcel is opaque outside the BMW adapter and valid only during the call. There is no menu SDK in the bootstrap.

## Runtime to module contract

[`include/cicfw/module.h`](../../include/cicfw/module.h), V1 since framework ABI 2, extended with optional host functions and capability bits since then. See [plugins](../develop/plugins.md) for the
calls and [SDK contracts](../develop/contracts.md) for host extensions, logging and data directories.

Order: `query`, validation (`abi_major`, `struct_size`, mandatory functions), `init`, then `rows` / `select` / `event` any number of times,
then `shutdown`. `shutdown` happens when the plugin is deleted or the runtime closes, never by unloading the ELF.

## Trust and isolation

In V1 every `native` module receives `native_app` as a borrowed opaque pointer and runs inside HmiMain. Load only trusted,
reviewed modules: a fault in `dlopen`ed third-party code is not isolated. Version incompatibilities are shown as unavailable without
invoking callbacks. An isolated app has none of this access: it talks to CFW through pipes and its crash ends only its process. Separation by `CICFW_CAP_NATIVE` belongs to the original design and is not enforced by the current loader.

## Data and ownership

- C API with fixed-width integers and structs carrying an explicit size.
- Opaque handles. No STL container or BMW class crosses the boundary.
- NUL-terminated UTF-8 within field limits; the host copies UI content when it accepts it.
- Whoever allocates frees. Never return a `char *` the other side must free.
- Callbacks receive borrowed data valid only during the call.
- No exceptions between modules, no blocking callbacks, no direct HMI access from workers.

## BMW screens (state inventory)

| State or component | Id | Model | Action or event |
|---|---:|---|---|
| Plugin list state | 10 | fixed title | focus entry to the runtime |
| List / label | 14 / 12 | 103 / 102 | 111 / none |
| Terminal (fullscreen) | 20 | property 26 `2,0,8` | 112; event 23 to action 21 |
| Page with bar | 30 | 150 title | event 32 to action 31 |
| Label / separator | 33 / 34 | 151 / none | none |
| Button | 35 | 152 | 113 |
| Option | 36 | 157 boolean and 153 text | 114 |
| Page list | 37 | 103 | 111 to `select` |
| Tools 1 to 3 | 38 / 39 / 40 | 158..160 icons, 154..156 help | 115 / 116 / 117 |
| Return | 10 | none | event 24 to action 22 |

Ids 101 and 110 are reserved without a visible button. Models 230 to 243 and their types: [`reserved.h`](../../src/bootstrap/reserved.h).
`build.py` fails if `reserved.h` and `CFW.xml` disagree. Which interface fits which need: [hmi-page](../develop/bmw-page.md).

## Shared diagnosis

`cfwdiagd` is a separate process that holds the only MOIP session with the car. Apps are its clients (`diagc.h`): their requests are
queued, the app on screen goes first, equal requests share one answer, and only the read-only allowlist plus clear-all-DTC is
accepted. The HMI thread never waits for a diagnostic answer. See the [MOIP API](../develop/moip-api.md#shared-service).

## Further reading

- [CIC SH4 ABI and provenance](../research/cic-sh4-abi.md) · [Per-plugin XML research](../research/hmi-plugin-resources.md)
- [Comparison with the working AA plugin](plugin-comparison.md) · [References and reuse limits](references.md)
- [Graphics/input SDK](../develop/graphics-input.md) · [Shared LVGL](../develop/lvgl.md) · [Agent kit](../develop/agent-sdk.md)
