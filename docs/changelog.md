# Changelog

The version text is `CF_VERSION_TEXT` in [runtime.c](../src/runtime/runtime.c). The minimum ABI a plugin asks for in
`plugin.ini` (`min_framework`) is compared with `CF_FRAMEWORK_ABI`. Both are independent from the major ABIs of the
[runtime](../include/cicfw/runtime.h) and the [module](../include/cicfw/module.h) contracts, which are still V1.

## 0.12.7 — an engine that goes silent while other ECUs answer

- The shared diagnosis service counts the lost reads of each ECU apart. The answer of any other ECU used to hide that the engine had
  stopped answering, and the session was never opened again.
- It first opens the session again with the same tester. If the reads are still lost it looks for the route again and starts with the
  other tester (`F7` or `FA`).
- With `Settings > CFW > Logging` on, the service writes `logs/cfwdiagd/plugin.log`: tester, ECU and MOST error of the first lost
  request, and each time it opens a session. It is copied to `CFWLOGS` with the others.

## 0.12.6 — live values that went away after some minutes

- MOST error `04/0C` no longer ends the request that is waiting. It is about a reply that came back to the gateway of the CIC, not
  about our request, and it could belong to the reply before. Taken as a failure, it made each read fail, while the identification
  of the ECU went on working, until the CIC was restarted.

## 0.12.5 — values that stop while driving

- The shared diagnosis service also opens its session again when the ECU still identifies itself but every read of it fails. In
  0.12.4 each identification counted as an answer, so it never did.
- If the reads fail after that too, it looks for the route again and starts with the other tester (`F7` or `FA`).

## 0.12.4 — diagnosis that comes back by itself

- When the ECUs answered and then only errors or silence arrive, the shared diagnosis service opens its session again after a few
  requests, and looks for the route again if that is not enough. The values used to stay blank until the CIC was restarted.

## 0.12.3 — engine of the E60 family, menu on 2009 CICs

- The engine ECU is found on cars where another tester than `F7`, `FA` or `F4` reaches it. The search used to end when any body
  ECU answered, so on the E60 family the engine was reported as not answering.
- When the engine and the body answer through different testers, the shared diagnosis service keeps one session with each.
- When the build of the CIC cannot be read from its file, the USB installer takes the one Android Auto found, or tells a newer CIC
  by its BMW DSP image. Without any sign of a newer one it uses the connector ids that the 2009 CICs need to show the menu entries.
  `connector.txt` is no longer needed there.
- `CFWINSTALL.TXT` says why the build could not be read and what the choice was based on.

## 0.12.2 — installer and shared diagnosis

- When the USB installer or the package worker is interrupted while it writes, the flash goes back to read-only.
- On older HmiMain builds without seventeen free connector ids in a row, the USB installer stops before it changes anything. It
  used to take ids of another plugin.
- `CFW-Uninstaller-<version>.zip` removes CFW and its apps: extract it to an empty stick and insert it.
- `CFW/uninstall` and `CFW/uninstall_apps` also work as a folder or with a `.txt` ending.
- Uninstalling opens the flash once for all the folders, and the installer also finds a stick that the CIC mounted under another name.
- An app whose diagnosis service had ended gets its value at the first request, without an error in between.
- An ECU that keeps asking for more time is left after 30 seconds, so the other apps get their turn.
- A dynamic block that the ECU refused to define no longer counts as defined: the values of another app cannot be read as own.
- A change of the date of the CIC no longer holds the diagnosis connection or the log check.
- From the reviews of [@AdamOnDrive](https://github.com/AdamOnDrive) and, the connector ids, [@Pandza](https://github.com/Pandza).

## 0.12.1 — what an app costs

- With Logging on, the log of an isolated app that is on the screen has a `cpu:` line every 5 s: how busy the CIC is, the kernel,
  the app and its job, how long the turns of the app took, the RAM of the app and what the CIC has left.
- The graphics provider no longer writes surfaces, buffers and pixel values to the log on every opening. Failures and the chosen
  `overlay path:` stay.

## 0.12.0 — isolated apps with diagnosis and BMW pages

- An isolated app can ask every ECU to identify itself at once (`cfw_car_identify_all`), open the connection to the car
  (`cfw_car_ready`) and learn why a request failed: the reason and its text come in the reply.
- An app with a full screen can also use BMW pages: coming back to such a page no longer raises the full screen over it. The app
  is told when its page is in front or covered (`CFW_HMI_SHOWN`, `CFW_HMI_HIDDEN`), and a page in front counts as in use for
  the diagnosis service.
- `cfw_hmi_own_back`: rows with their own Back or Cancel do not get another one from CFW.
- `cfw_lock` and `cfw_unlock` for data shared with a job that is still running.
- Apps that draw their own LVGL screen draw straight into the frame, without a copy.
- After a slow frame the app host rests as long as the frame took, so the CIC keeps half of the CPU.
- Framework ABI 7: apps that need any of this ask for `min_framework=7`.

## 0.11.6 — connector ids next to other plugins

- The USB installer reads the connector id of every installed plugin (BMW, Android Auto, CarPlay and any other) and lists them in
  `CFWINSTALL.TXT` as `PLUGIN_ID`. On HmiMain builds from B0909 to B1008, CFW and its entries take ids that no other plugin has.
- If a plugin has one of the ids of CFW, CFW moves; the other plugin is never changed. The ids stay the same while they are free.
- An id set in `CFW/connector.txt` is used as it is; the report says if another plugin has one of them.

## 0.11.5 — menu entries on 2009 CICs and iDrive on 2010 CICs

- CFW and its apps appear in the menus of HmiMain builds from B0909 to B1008 (B0909-500-0920E, B1003-500-0947B). Those builds
  leave out an app whose connector id is 0. The USB installer reads the build and gives CFW and each entry an id of its own.
  `CFW/connector.txt` sets another first id. See [installing](user/install.md#menu-entries-on-2009-cics).
- The iDrive controller works in fullscreen apps on B1009 builds (C13): the key came after its two flags, not before them.

## 0.11.4 — the overlay returns after repeated reverse gear

- Reverse gear engaged again soon after the overlay came back was taken for the MENU key, and the overlay stayed hidden. Now it
  returns after 3 s without a camera or PDC view. If the view comes back at once a second time, the overlay stays hidden.
- The guard's own hiding no longer counts as a focus loss, which could show the overlay again and again.
- A module that ignores the hidden event while it starts gets it again, so it does not stay over the camera or PDC view.

## 0.11.3 — new apps install from the USB

- The USB installer also installs the apps on the stick that are not in the CIC. Before it only updated the installed ones.
- An app removed from Settings > CFW does not come back with the next USB: install it from that menu.
  See [installing](user/install.md#app-updates).

## 0.11.2 — isolated apps always start by themselves

- Two short trips in a row left the apps with `autostart=1` without starting until another app was installed. Isolated apps
  no longer count for that protection nor are blocked by it. It stays for native modules, which run inside the BMW interface.
- The time a boot must last is measured on a thread of its own, not by the BMW interface.

## 0.11.1 — less to send to the screen

- The graphics provider writes only the hidden screen buffer, which is the one the next update shows. It wrote both. A new page
  needs half the data before it appears, and moving gauges about a third less. Apps get it without being rebuilt.
- If the buffers do not swap as expected the provider writes both, as before. The app log states it as `overlay buffers:`.
- The provider no longer logs the buffer of every frame.

## 0.11.0 — shared diagnosis for every app

- `cfwdiagd` keeps its connection when an ECU misses a reply or the CIC reports a MOST error, so the next request does not wait
  for a new one. Before the next read of that ECU it asks for its identification, which discards a late reply.
- New in `diagc.h`: `cicfw_diagc_ready` (is there a connection, and why not), `cicfw_diagc_identify_all` (which ECUs are there, in one
  request), the reason of a failure in `nrc`, and `limit_ms`.
- A dynamic block belongs to the client that defined it: another one never reads its values by mistake. A refused clear of the
  block does not end a sequence.
- `2C F0` (KWP block read with `21 F0`, ECU memory only) is accepted by the allowlist.
- On a car that offers only one of the testers `F7` and `FA` the search starts with it. With the ignition off the route is looked for
  again every 30 s.
- Framework ABI 6: native apps that use the shared service ask for `min_framework=6`. Isolated apps keep 5.
  See [MOIP API](develop/moip-api.md#shared-service).

## 0.10.1 — priority and pace of the shared diagnosis

- `cfwdiagd` sends the requests of the app in use first. The ones in background use the gaps and wait 300 ms at most for their turn
  behind the screen.
- Pause of 10 ms between requests to the car, and of 100 ms between two in background.
- An isolated app needs no change: CFW knows whether it is in use. Other clients set `background` in `CicFwDiagClient`.
  See [MOIP API](develop/moip-api.md#shared-service).

## 0.10.0 — isolated apps

- `type=app`: an app in C built with a free GCC, without the QNX toolchain, that CFW runs in its own process. A crash or a hang
  ends that app only. Contract [`app.h`](../include/cicfw/app.h) V1, host `cicfw-app`, framework ABI 5.
  See [isolated apps](develop/apps.md).
- SDK: `cfw.py new --kind app`, compiler image in `toolchain/`, template and list of available functions.
- An isolated app is told when its BMW list is on screen again (`CFW_HMI_LIST`) and what the CIC can show (`cfw_hmi_features`).
  Its BMW page and its fixed notice go away when it ends.
- Rows with the check marks of BMW: `cfw_hmi_form` in isolated apps and `hmi_form` in the module host, capability
  `CICFW_HOST_CAP_HMI_FORM`. See [BMW page](develop/bmw-page.md#rows-with-check-marks). Updating asks for a restart once.
- The controller no longer stops on the empty status line under the list.
- `exec` and `native` apps do not change and do not need a rebuild.
- A new app appears in the BMW menus without restarting the CIC. The row of a removed app turns grey. A restart is asked for only
  when a loaded native app or the title or section of an entry changes. See [menu entries](develop/menu-entries.md).
- An app keeps its entry number when others are installed or removed.
- Logs: every `cfw_log` line carries the time, a log of 1 MB is renamed to `plugin.log.1`, and the Logging switch reaches running
  isolated apps. An app also starts when its log cannot be written. All the logs together take at most 5% of the disk; the previous and oldest
  are emptied first.

## 0.9.8 — fixed notices

- `hmi_notice` with `CICFW_NOTICE_FIXED`: a text that stays in the BMW message line and is updated in place, capability
  `CICFW_HOST_CAP_HMI_NOTICE_FIXED`. Notices and messages of the car go over it and it comes back afterwards.

## 0.9.7 — shared diagnosis and BMW notices

- Shared diagnosis service `cfwdiagd` and its client `diagc.h`: several apps ask the ECUs at the same time through a single
  MOIP session. Requests are queued, equal requests that are waiting share one answer, and an answer that is recent enough
  for the client is returned without asking the car. See [MOIP API](develop/moip-api.md#shared-service).
- `hmi_notice` in the module host, capability `CICFW_HOST_CAP_HMI_NOTICE`: a short message in the line where BMW shows its
  Check Control messages. Messages of the car always have priority. HmiMain 9283417A, B1107-501-1121A and B1107-501-1123S.
- `cicfw_moip_open_prefer`: the automatic route with FA tried first.
- The ABI does not change; apps do not need a rebuild.

## 0.9.6 — keys and focus on 2009/2010 CICs

- Fullscreen apps open on HmiMain builds without `addHandlerWithMap` (C13 B1009-500-1019C, B1003-500-0947B and other
  B0909/B1003/B1009 builds). There the iDrive keys, the focus and the page visibility are read from the Parcel handlers,
  so `KEY`, `VISIBILITY` and the BMW page templates are published as on newer builds. Before, an app such as Live Monitor
  answered "Update CFW: missing graphics, keys or focus".
- The ABI does not change; apps do not need a rebuild.

## 0.9.5 — back after camera and PDC

- An app comes back after the camera or PDC view also when the view moved the CIC to its main menu first. Its page is
  opened again, so the iDrive reaches it. The app's own menu page in front after the view no longer closes it.
- An app opened during the view is shown when the view ends.
- MENU during the view: the page may come back once; if the view returns over it, the app stays hidden.
- Camera/PDC guard on HmiMain B1107-501-1123O.

## 0.9.4 — overlay colours

- Direct writes keep the byte order that GF uses in the screen buffer, read back from two known pixels on the first frame.
  In 0.9.3 a black background came out red. The app log states it as `overlay pixel:`.

## 0.9.3 — faster overlay

- Graphics provider: only the pixels that changed are sent to the screen, so a page change no longer sends the whole
  background. The ABI does not change; apps get it without being rebuilt.
- On the first frame the provider times CPU writes to the screen buffer against the GF blit and keeps the faster. The app
  log states it as `overlay path:`.

- Diagnosis SDK (`diag.h`): a session no longer ends because of a registry notice, a MOST error of one ECU or a reply over
  512 bytes, which is truncated. `cicfw_diag_collect` skips MOST errors. Rebuild the app to get it.

## 0.9.2 — installed apps update from the USB

- The USB installer updates the apps that are **already installed** when `plugins/<id>/` on the stick has a higher version, then
  restarts the CIC. It never installs a new app, never goes back to an older version and keeps the previous one if an update
  fails. `CFWINSTALL.TXT` has one `APP_...` line per app. See [installing](user/install.md#app-updates).

## 0.9.1 — BMW list screen, Options menu and popup

- `hmi_screen`: full-width BMW list screen (`hmiState`, state 50) with title, optional label and the module rows.
- `hmi_options`: Options menu of that screen with three entries and a checkbox (actions 118 to 121).
- `hmi_popup`: Yes/No confirmation window over the module list, page or list screen (actions 122 and 123; BACK answers No).
- Each template has a capability bit (8, 16, 32), a host pointer after `hmi_page` and a structure with `struct_size`. Without
  them a module keeps the content in its own list. The bits need the 0.9.1 flash XML, so install CFW 0.9.1 from USB.
- Diagnosis: `cicfw_moip_open_auto` finds the tester that reaches the ECUs of the car and reports the `06/xx` instances
  of the MOIP registry, for cars that do not offer `06/F7`. `CicFwMoip` gains `models`. See [MOIP API](develop/moip-api.md#automatic-route).
- The native demo shows the three templates and their list fallback. See [BMW page](develop/bmw-page.md).
- The first open of an app entry repaints the module rows once the capabilities arrive, so rows that depend on them (such as
  "Probar HMI BMW") appear without reopening the entry.
- The focus that HmiMain sends to the app list while a BMW state or the popup opens no longer counts as a return to the list.

## 0.9.0 — manifest-only menu entries

- Each app entry `R00`..`R15` is now only a flash manifest that loads `CFW.so`. Its XML lives on the HDD in
  `/mnt/hbdebug/cicfw/entries/`.
- Up to **sixteen** app entries (was four). Each costs about 0.5 KiB of flash (was about 12 KiB).
- The bootstrap keeps one state per entry and starts an entry on the HMI thread as soon as its XML is on the HDD, even if the
  HDD mounts after HmiMain.
- Installing 0.9 removes the `Rnn.so` and `Rnn.xml` flash files left by earlier versions.
- See [menu entries](develop/menu-entries.md).

## 0.8.16 — app language

- Native apps receive the last known CIC language (model 238) when they open, reopen or autostart, before their rows are drawn.
  Read it with `parcel_bytes`. Until it is known the module keeps its own default.

## 0.8.15 — logging switch

- **Settings > CFW > Logging** turns logging on and off (file `/mnt/hbdebug/cicfw/logs.on`, off by default).
- Framework and native plugin messages follow the switch at once. Child processes pick it up when they start: reopen a running
  app to change its output. Existing log files are kept.

## 0.8.14 — fullscreen focus

- While an app enters fullscreen, a repeated open of the same route within one second is ignored. A key, a hide, an explicit exit
  or a route change ends this guard.

## 0.8.13 — menu cleanup

- The installer and the package worker remove empty menu folders with `cfwtool` (the CIC has no `rmdir`).
- A failed menu sync on USB stops with code 88 before reporting success or rebooting.

## 0.8.12 — HMI data and menu sync

- Native modules can [subscribe to HMI data](develop/hmi-data.md) in the background.
- BMW entries follow the apps installed on the HDD. Settings refreshes them after install, update and removal, also without USB.
  Restart the CIC to reload the labels.
- Installation compares the staged copy with the USB before activating it. Settings waits for the worker, checks the result and
  rescans the installed version. The USB log export includes the package phases and menu details.

## 0.8.11 — direct native entries

- A native app opens directly from its BMW entry, also right after installation. iDrive BACK leaves it.
- Nonempty lists opened from an app entry get no extra launcher exit.
- Settings keeps **Open** and the optional [Back policy](develop/contracts.md#native-list-navigation).
- License changed to PolyForm Noncommercial 1.0.0.

## 0.8.10 — module Back rows

- Added `CICFW_MOD_EV_BACK_POLICY` and `CICFW_BACK_PROVIDED` for modules that draw their own Back or Cancel row. V1 layout
  unchanged.

## 0.8.9 — disk check, focus and camera guard

- Disk space check and disk report in the installer.
- CIC language read with `readUInt32`.
- The bootstrap also registers the page visibility event (event 11, field 23): the overlay comes back after a phone call even if
  the focus event never returns.
- Camera/PDC guard: while an app owns the screen, reverse camera and PDC views hide it and give it back afterwards.
- A key pressed while the overlay was hidden by a focus loss brings it back.

## Earlier versions

| Version | Framework ABI | What changed |
|---|---:|---|
| 0.8.8 | 4 | lean production installer: no example apps, no shared LVGL/UI on the USB (existing copies kept on upgrade) |
| 0.8.7 | 4 | follows the CIC language (model 238); bilingual installer |
| 0.8.6 | 4 | one BMW entry per app in its own section, **Settings > CFW**, `routes.ini`; no Apps container |
| 0.8.5 | 4 | shared BMW page (`hmi_page`), demo, resource analysis |
| 0.8.4 | 4 | central logging for framework, plugins and child processes |
| 0.8.3 | 3 | `present_rect` and one staging buffer per VFB |
| 0.8 | 3 | agent SDK, shared UI components |
| 0.7 | 3 | shared LVGL, exportable SDK |
| 0.6 | 3 | public graphics interface, normalised input, visibility, lifecycle |
| 0.5 | 2 | installer splash with progress, version check of installed plugins |
| 0.4 | 2 | deferred loading with autostart, first USB installer |
| 0.3 | 2 | native modules, demo, restart offer after install or update |
| 0.2 | 1 | catalog, USB installation, update, removal |
| 0.1 | 0 | portable loader, SH4 bootstrap, reserved events, native list |

## Upgrading a plugin

1. **Dependencies.** An `exec` app runs in its own process. A native module needs framework ABI 2 or higher and loads in HmiMain
   ([plugins](develop/plugins.md)). Change the app version whenever its content changes: versions are compared for equality only.
2. **Extensions.** Graphics (0.6) needs ABI 3; process logging (0.8.4) needs 4; the BMW page (0.8.5) also needs
   `CICFW_HOST_CAP_HMI_PAGE`. Always check `struct_size` and the optional function, and keep a path without the extension.
3. **Graphics.** Follow [graphics and input](develop/graphics-input.md), [LVGL](develop/lvgl.md) and the
   [agent SDK](develop/agent-sdk.md).
4. **Data.** Updating activates the new folder and deletes the old one. Keep persistent data in `data_dir`, never in the install
   folder.
5. **Loaded libraries.** Changing the active version does not unload a mapped native library: restart the CIC.

### Graphics in production (0.8.8+)

CFW installs the graphics provider and the native runtime. A plugin that uses LVGL carries its own **static** copy in its renderer
and ships the licence; the shared LVGL and UI libraries are not on the production USB. Never link LVGL into the native adapter or
the recovery process. The agent kit's graphical template still links the shared UI libraries for host previews.
