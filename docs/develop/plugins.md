# Writing a plugin

A plugin is a folder with a `plugin.ini` and either an executable or a native library. It lives on a USB
stick under `plugins/<id>/` and is installed from **Settings > CFW > Install and manage apps** onto the HDD.

## Design rules

- A minimal plugin declares id, name, version and, optionally, requirements.
- The runtime installs, updates and uninstalls from its own menu.
- Install when the id is new. Update when the version is **different** (versions are opaque, never ordered).
  The previous version is deleted once the new one is active.
- The CFW label only shows errors; progress is a menu row.
- Android Auto must be able to become a plugin with the menu it has today.

## `plugin.ini`

Single-section INI. INI was chosen over JSON because the runtime is dependency-free C inside HmiMain and a
small parser is easy to bound.

```ini
[plugin]
id=lvgl-demo          ; required. [a-z0-9-], 1..31, equal to the folder name
name=Demo LVGL        ; required. Entry text (ASCII/Latin-1), 1..31
version=1.0.0         ; required. Opaque text 1..15 [A-Za-z0-9._-], compared for equality only
type=exec             ; optional. exec (default) | native | app
exec=run.sh 15        ; type=exec: command relative to the plugin folder
lib=module.so         ; type=native: library relative to the plugin folder
min_framework=1       ; optional. Minimum framework ABI (integer)
autostart=1           ; optional, native and app only. Load at power-on (default 0)
menu=VehicleInformation ; optional. BMW section of the app's own entry (see below)
```

`menu` values: `Multimedia` (default, also for empty or `Apps`), `VehicleInformation`, `Settings`,
`Navigation`, `Radio`, `Phone`, `OnlineServices`, `Addressbook`. Unknown values fall back to Multimedia.
See [menus](menu-entries.md).

Rules: `key=value` lines; `;` or `#` start a comment; whitespace around key and value is trimmed; unknown
keys are ignored (forward compatibility); a missing or invalid required key makes the plugin **invalid** and
not installable. Maximum file size 2 KiB. Only a local basename is accepted for `exec` and `lib`: absolute
paths, `..` and duplicates are rejected.

### Compatibility

- `min_framework` is a minimum: `min_framework=1` keeps working on runtime 2, 3, 4. If it is higher than the
  runtime's ABI the plugin is not offered from the USB, and when already installed it shows
  `Name (requiere CFW N)`, is not opened or autostarted, and the label asks to update CFW.
- Raise the framework ABI only for compatible additions. Updating CFW with the installer never touches `apps/`.
- An incompatible change to the native contract needs a new `CICFW_MODULE_ABI_MAJOR`: old natives stay in the list
  and say `requiere actualizar la app` when opened. `exec` plugins do not depend on that ABI.

## Types

| Type | Runs | Use | Risk |
|---|---|---|---|
| `app` | `app.so` in its own process, managed by CFW ([isolated apps](apps.md)) | new apps: LVGL, BMW rows and pages, car data, diagnosis; built with a free GCC | isolated: a crash or a hang ends the app only |
| `exec` | own process launched by the runtime | LVGL apps, tools, services | isolated: if it dies HmiMain keeps going |
| `native` | `.so` loaded in HmiMain by the runtime | apps that need menu rows, fullscreen, events or car data | a bug can restart the CIC: trusted code only |

### Native module

The library exports `cicfw_module_query` and returns `CicFwModuleV1` (see [`module.h`](../../include/cicfw/module.h)).
ABI 2 introduced V1, 3 added graphics and input, 4 centralised logs and child processes. Always check
`host->struct_size` and the capability bits before using an extension.

| Function | Called |
|---|---|
| `init(host, &self)` | autostart or first opening (also after deleting and reinstalling the same version) |
| `rows(self, rows, max)` | each repaint of its page. Return only the rows owned by the module |
| `select(self, row)` | return `CICFW_SEL_STAY` for internal navigation or `CICFW_SEL_BACK` to leave the module |
| `event(self, kind, id, parcel)` | actions 112 to 123, normalised keys and visibility, data 230..243, `FOCUS` on return from fullscreen |
| `shutdown(self)` | when the plugin is deleted or the runtime closes |

On a dedicated native entry, CFW adds no launcher exit to a nonempty list.
Use iDrive BACK to exit. When opened through management, the module can suppress
the runtime exit using `CICFW_MOD_EV_BACK_POLICY` (0.8.10+).
See the [callback example and compatibility rules](contracts.md#native-list-navigation).

Host services (`CicFwHostV1`): `refresh` (any thread), `enter_fullscreen` / `leave_fullscreen` (only from callbacks),
`set_message` (label, errors only), `log`, `parcel_bytes`, `dir`, `native_app` (`bmw::PluginApp *`, for modules such as AA
that talk to the BMW framework), and the extensions `capabilities`, `gfx_library`, `request_leave_fullscreen`, `data_dir`,
`spawn_logged`, `hmi_page` and, from 0.9.1, `hmi_screen`, `hmi_options` and `hmi_popup` (the [BMW page](bmw-page.md)).

Rules:

- All module calls arrive on the HMI thread, never concurrently. Only `refresh` may come from another thread.
- The `.so` is never unloaded (no `dlclose` in HmiMain). Updating an already loaded native shows
  `Restart required` until HmiMain restarts. A native app that was not loaded yet needs no restart.
- One instance per app. Rows go into the reserved list 103; fullscreen is the reserved terminalUI 20. The module
  never receives arbitrary BMW ids.

Example: [`examples/native-demo`](../../examples/native-demo/native_demo.c) (counter, fullscreen, keys, BMW page). The build
leaves it in `out/pkg/usb/plugins/native-demo`.

## Autostart (`autostart=1`)

For services that must run without opening the menu (Android Auto autoconnect). The bootstrap creates a thread in the
factory that waits 10 s and uses `PluginApp::post` to request a runtime load on the HMI thread without `open`. If the HDD
is missing it retries every 5 s, up to 36 times. After the first capability notice from the bootstrap (even if zero),
the runtime opens native modules and isolated apps with `autostart=1`; opening one that is already started reuses the instance.

Safeguards against a restart loop from a broken module:

- An empty file `cicfw-noautostart` at the USB root disables autostart while the USB is visible at `/fs/usb0` or `/fs/usb1`.
  Manual opening stays available.
- `cicfw/autostart.fail` counts the boots with autostarted **native** modules that did not stay up for 2 min. After 2 in a row
  they are not autostarted and the CFW label warns. Installing, updating or deleting any plugin (`pkg.sh`) clears the counter.
- It is one global counter and does not identify which module failed. Search `autostart` in `framework.log` and match the id
  with the plugin log. If the thread that measures the time cannot start the counter is removed so the system is not locked out.
- Isolated apps (`type=app`) neither count nor are blocked: their process has its own limit of restarts.

## HDD layout

```text
/mnt/hbdebug/cicfw/
  runtime.so
  libcicfw-gfx.so  libcicfw-lvgl8.so.1  libcicfw-ui.so.1  LVGL-LICENCE.txt
  pkg.sh                      installer driver (separate process)
  cfwdiagd                    shared diagnosis service, started on demand
  routes.ini                  Rnn=<plugin id>, written with the menu entries
  entries/Rnn.xml             XML of each BMW app entry
  pkg.status  pkg.lock        last operation state and lock
  autostart.fail              boot counter
  apps/<id>/active            one line: active version
  apps/<id>/<version>/        literal copy of /plugins/<id> from the USB (plugin.ini + payload)
  data/<id>/                  persistent storage, independent of versions
  logs/framework.log
  logs/<id>/plugin.log        plugin.log.1 is the previous one: a log is renamed when it reaches 1 MB
                              all of logs/: at most 5% of the disk; .1 files, then the oldest, are emptied
```

The folder name must equal `id` and `active` must equal `version`; an inconsistent installation is discarded by the catalog.
An `exec` binary needs the execute permission. Store persistent data in `data_dir`, never in the install directory.

## Operations

Done by `pkg.sh` in a separate process launched by the runtime. The HMI thread never copies or deletes. One operation at a
time (`pkg.lock`).

- **Install / update `<id>`:** copy `USB/plugins/<id>` to `apps/<id>/<version>.tmp`, rename to `apps/<id>/<version>`, write
  `active.tmp` and rename to `active`, delete the other version folders. A cut before the `active` rename leaves the previous
  version active; `.tmp` leftovers are removed on the next operation on that id.
- **Uninstall `<id>`:** a running `exec` is terminated first, then `apps/<id>` is deleted. A loaded `native` receives
  `shutdown` and stays mapped until HmiMain restarts.
- **Status:** `pkg.status` holds one line `ok|error <op> <id> <detail>`, checked against the requested operation and the installed catalog when the worker exits. The worker verifies staged files against USB before activation, synchronizes changes and releases the lock. Wait for the confirmation before rebooting. The USB installer exports `pkg.log` (phases), `pkg.err` (copy and verification errors) and `menu.log` (BMW menu synchronization).
- **USB lookup:** `/fs/usb0/plugins`, then `/fs/usb1/plugins`.

## Menu rows

The rows of Settings > CFW and of each app entry are described in [using CFW](../user/using-cfw.md). While `pkg.sh` works, Manage
shows `Working...` and refuses new operations; the runtime polls `pkg.lock` with `PluginApp::post` and repaints when it ends.
Apps that are invalid or need a newer CFW are not listed. The BMW entry of a new app is created by the package worker after
installation ([menu entries](menu-entries.md)).

## Flash reserve for native modules

The flash XML is read only when HmiMain starts, so `CFW.xml` reserves ids up front (`src/bootstrap/reserved.h`):

| Element | Id | Use |
|---|---|---|
| `terminalUI` | 20 | fullscreen with iDrive input (property 26 = `2,0,8`, like AA) |
| `raAction` of the terminalUI | 112 | keys and rotation to the runtime |
| `hmiAction` to 20 / to 10 | 21 / 22 | enter terminalUI / return |
| `actionEvent` | 23 / 24 | fired by the runtime with `triggerEvent` for 21 / 22 |
| Bar state, navigation action, event | 30 / 31 / 32 | [BMW page](bmw-page.md) |
| Page actions | 113 to 117 | button, option and three tools |
| Page models | 150 to 160 | texts, boolean and icons |
| List screen, Options, popup | states 50 / 60, events 52 / 62 | [BMW page](bmw-page.md), "Templates" |
| Options and popup actions | 118 to 123 | three entries, checkbox, Yes, No |
| Template models | 161 to 171 | texts and checkbox boolean |

Details of the contract in [architecture](../design/architecture.md) and [SDK contracts](contracts.md). See also
[version history](../changelog.md) for the ABI each extension arrived with.
