# Isolated apps

An isolated app (`type=app`) is one C library, `app.so`, built with a free GCC. It needs no QNX compiler, headers or
libraries. CFW loads it in a process of its own, so a crash or a hang ends that app only: the BMW screen comes back and
the rest of the CIC keeps working.

## Compiler

Any of these works; `cfw.py` looks for them in this order:

1. The compiler named in `CFW_APP_CC`.
2. `sh4-linux-gnu-gcc` in the `PATH` (Debian and Ubuntu: package `gcc-sh4-linux-gnu`).
3. The Docker image `cfw-sh4-free` (another name with `CFW_APP_DOCKER`):

```text
docker build -t cfw-sh4-free SDK/toolchain
```

## First app

```text
python SDK/cfw.py new --kind app --id demo --name Demo --output PROJECT
python SDK/cfw.py check --project PROJECT --target sh4
python SDK/cfw.py build --project PROJECT --target sh4
python SDK/cfw.py package --project PROJECT
```

The project is `app.c`, `plugin.ini` and, if needed, more `.c` and `.h` files. Files in `assets/` are installed with the app.
`preview` and `--target host` are for the graphical template only.

`plugin.ini` uses `type=app` and `min_framework=5`, or `7` if the app needs what CFW 0.12 added. There is no `lib` or `exec` key. `autostart=1` starts the app when the
CIC starts.

## Structure

The library exports one function, `cfw_app_query`, that returns a [`CfwApp`](../include/cicfw/app.h) with the callbacks
the app wants. The rest stay empty. The [template](../templates/app/app.c) is a complete example.

| Callback | When |
|---|---|
| `start`, `stop` | once at the beginning, once before a normal end |
| `open` | the first time the full screen is shown; builds the LVGL screen |
| `visible` | the full screen appears or goes away |
| `key`, `action` | iDrive keys, and what the default navigation did with them |
| `tick` | about every 20 ms on screen and 100 ms otherwise |
| `select`, `hmi` | rows of the BMW list; buttons of a BMW page, options menu or popup |
| `language`, `data` | CIC language; values of the car asked for in `data_mask` |

All callbacks run on the same thread, one at a time, so an app needs no locks between them. LVGL is used only there.
A callback that takes longer than `CFW_APP_HANG_MS` ends the app.

An app with `CFW_APP_OWN_UI` builds its own LVGL screen, which must be opaque: LVGL draws straight into the frame. After a
slow frame CFW rests as long as it took (300 ms at most), so `tick` may come less often.

`hmi` receives `CFW_HMI_LIST` when the BMW list is the one on screen: the page, screen or full screen closed, also with BACK,
or the page asked for could not be shown. Since CFW 0.12 it also receives `CFW_HMI_SHOWN` and `CFW_HMI_HIDDEN` while a BMW page
or screen of the app is open: something else may cover it, such as the menu or the camera. Values that only that page shows need
not be read while it is hidden. An app sends the rows of a page after the page itself. The rows sent before come back with the list; the app sends them again
if they have changed since.

## Services

| Service | Functions |
|---|---|
| Interface | every `cicfw_ui_*` component and the LVGL 8.3 functions |
| BMW screens | `cfw_hmi_rows`, `_form`, `_page`, `_screen`, `_options`, `_popup`, `_notice`, `_fullscreen` |
| What this CIC can show | `cfw_hmi_features`: pages and notices depend on the HmiMain version |
| Slow work | `cfw_job`: one background thread, jobs in order, the result handed back to the app thread. `cfw_lock` protects data that both use meanwhile |
| Rows with their own Back or Cancel | `cfw_hmi_own_back`: CFW leaves out its own row |
| Car | `cfw_car_query`: fault memory reading and clearing, live values, through the service shared by all apps. The app in use goes first; one in background waits for the gaps. `cfw_car_identify_all` asks every ECU to identify itself; `cfw_car_ready` opens the connection |
| Files | `cfw_file_*` in the data folder, the installed assets or the USB drive |
| Other | `cfw_log`, `cfw_time_ms`, `cfw_unix_time`, `cfw_sleep_ms`, `cfw_exit` |

The C library is reduced to memory, text, characters, numbers, `snprintf` and mathematics: the headers in `include-app/libc`. The exact
list of functions is in `lib/app/symbols.txt`; the build refuses an app that needs anything else, such as
direct access to files, processes, sockets or QNX devices.

## Life of the process

- The process starts when the app is opened, or with the CIC with `autostart=1`. The full screen appears once the app is ready.
- An app without `CFW_APP_BACKGROUND` ends when the user leaves its full screen. With the flag it keeps running and `tick` continues.
- When an app with that flag or `autostart=1` fails, CFW starts it again after 2, 4 and 8 seconds. After the third time, or for any other app,
  the list shows `<name> failed: press to open`.
- A fixed notice (`CICFW_NOTICE_FIXED`) goes away when the app ends.
- `cfw_log` lines go to `logs/<id>/plugin.log` with the time in front, while Settings > CFW > Logging is on.
- Installing another version replaces the running one without restarting the CIC.

The separate process protects the CIC from mistakes. It is not a barrier against malicious code: install only apps you trust.
