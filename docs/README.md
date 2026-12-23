# CFW documentation

## Use it

| Document | What you find |
|---|---|
| [Installing CFW](user/install.md) | requirements, USB installer, logs, uninstall, troubleshooting, going back |
| [Using CFW](user/using-cfw.md) | Settings > CFW, installing apps, app entries, autostart, messages |

## Write apps

| Document | What you find |
|---|---|
| [Writing a plugin](develop/plugins.md) | `plugin.ini`, `exec`, `native` and `app` types, module API, autostart, HDD layout |
| [Isolated apps](develop/apps.md) | `app` type: C with a free compiler, one process per app |
| [BMW menu entries](develop/menu-entries.md) | choosing a section, how entries are generated and shared |
| [BMW page](develop/bmw-page.md) | native BMW screens from a module (`hmi_page`, list screen, Options menu, popup) |
| [HMI data](develop/hmi-data.md) | background subscriptions to BMW data models |
| [Contracts](develop/contracts.md) | bootstrap, runtime and module contracts; Back navigation; logging |
| [Graphics and input](develop/graphics-input.md) | own graphics in a separate process, iDrive input, focus |
| [Shared LVGL](develop/lvgl.md) | LVGL 8.3 contract and SDK |
| [Standalone LVGL demo](develop/lvgl-standalone.md) | the `cicfw-gfx` renderer and the installer splash |
| [Agent SDK](develop/agent-sdk.md) | `CFW-sdk.zip`: template, components and tools |
| [MOIP diagnosis](develop/moip-api.md) | talk to the car's control units from the CIC |

## Design

| Document | What you find |
|---|---|
| [Architecture](design/architecture.md) | flash bootstrap, HDD runtime, modules and processes |
| [Comparison with Android Auto](design/plugin-comparison.md) | what CFW takes from the working AA plugin |
| [References](design/references.md) | external projects and reuse limits |

## Firmware research

| Document | What you find |
|---|---|
| [CIC SH4 ABI](research/cic-sh4-abi.md) | plugin ABI of HmiMain on SH4 |
| [Per-plugin XML](research/hmi-plugin-resources.md) | how HmiMain reads plugin descriptors |
| [Native components](research/cic-components.md) | BMW states, controls and rules |
| [Icons and graphics](research/cic-resources.md) | CIC icon gallery and how to use them |
| [Emulator labs](research/emulator-labs.md) | IDEmu fixtures used during development |

[Changelog](changelog.md)
