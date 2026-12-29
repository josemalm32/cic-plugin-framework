# Installing CFW

## Requirements

- BMW CIC HIGH head unit.
- HMI coding with `REMOTE_HMI=aktiv`. Without it the CIC shows no plugin menus at all. CFW does not change coding: set it with
  your usual CIC coding tool.
- A FAT32 USB stick.

## Install or update

1. Download `CFW-<version>-usb.zip` (or build it, see the [README](../../README.md#building)).
2. Extract the **whole** ZIP at the root of the stick. It contains:

   ```text
   copie_scr.sh        installer (encoded)
   LEEME.TXT           short instructions
   CFW/                CFW.so CFW.xml CFW.manifest runtime.so pkg.sh cfwtool cfwsplash cfwdiagd cicfw-app
                       libcicfw-gfx.so LVGL-LICENCE.txt slots.sh slot.xml slot.manifest
   plugins/<id>/       apps (optional): new ones are installed and older ones updated
   ```

3. With the CIC already started, insert the stick. A progress screen appears.
4. If something changed the CIC reboots by itself. If everything was already up to date it does not.
5. Open **Settings > CFW**.

The installer writes its report to `CFWINSTALL.TXT` on the stick. It never touches Android Auto or other BMW plugins.

```mermaid
flowchart TB
    accTitle: USB installer
    accDescr: The installer exports the logs first. With logs_only it ends there, with uninstall it removes CFW. Otherwise it copies the changed files to the HDD, writes CFW to flash after a space check and a backup, installs or updates the apps on the stick and writes their menu entries. The CIC reboots only if something changed.

    stick(["Stick inserted"])
    logs["<b>Export logs</b><br/>to CFWLOGS/ on the stick"]
    mode{"logs_only or uninstall in CFW/?"}
    remove["<b>Remove CFW</b><br/>apps stay unless uninstall_apps is there too"]
    hdd["<b>HDD</b><br/>copy and check the changed files"]
    flash["<b>Flash</b><br/>if CFW differs: back up to CFWBACKUP/, then write"]
    apps["<b>Apps</b><br/>install new ones, update older ones, write entries R00..R15"]
    changed{"Something changed?"}
    reboot(["CIC reboots"])
    same(["No reboot"])
    stop(["Error on screen, flash unchanged"])

    stick --> logs --> mode
    mode -->|neither| hdd --> flash --> apps --> changed
    mode -->|uninstall| remove --> changed
    mode -->|logs_only| same
    hdd -.->|copy failed| stop
    flash -.->|cannot start writing| stop
    changed -->|yes| reboot
    changed -->|no| same
```

An error after the writing has started also stops the installer without a reboot: see [troubleshooting](#troubleshooting).

### What the installer does

1. Exports the previous logs to `CFWLOGS/` on the stick.
2. Copies the changed files to the HDD (`/mnt/hbdebug/cicfw/`) and checks every copy.
3. Before writing to flash, checks the free space (at least 64 KiB) and saves the current flash files in `CFWBACKUP/<n>/` on the
   stick.
4. Writes `CFW.so`, `CFW.xml` and `CFW.manifest` to `/mnt/EFS_RO/Hmi/data/ro/Plugins/CFW/`.
5. Installs the new apps on the stick and updates the installed ones that are older (see [app updates](#app-updates)).
6. Writes the sixteen BMW menu entries, one per installed app and the rest hidden for later ones (see [using CFW](using-cfw.md#app-entries)).
7. Reboots only if something changed: `INSTALLED_REBOOTING` reboots, `UP_TO_DATE_NO_REBOOT` does not.

### App updates

The installer installs the apps on the stick that are not in the CIC and updates the ones with a higher version on the stick. An app
that you removed does not come back by itself. Install it again, or go back to an older version, from **Settings > CFW**. `CFWINSTALL.TXT` reports one line per app folder on the stick:

| Line | Meaning |
|---|---|
| `APP_INSTALLED id version` | new app installed |
| `APP_UPDATED id old -> new` | updated |
| `APP_SAME` | the same version is installed |
| `APP_KEPT` | the installed version is newer, or the versions are not plain numbers |
| `APP_REMOVED_BY_USER` | you removed it: install it from Settings > CFW |
| `APP_NEEDS_CFW` | the app needs a newer CFW |
| `APP_INSTALL_FAILED` | the new app is not installed; the reason is in the next line |
| `APP_UPDATE_FAILED` | the previous version stays active; the reason is in the next line |

### Menu entries on 2009 CICs

HmiMain builds from B0909 to B1008 only list an app in their menus if its connector id is not 0, and two apps with the same id
replace each other. The installer reads the build of the CIC and the ids of the installed plugins, and gives CFW and its sixteen
app entries seventeen free ids in a row, from 138 on. On the other builds the id stays 0 and HmiMain chooses it.

`CFWINSTALL.TXT` shows what it found and what it chose:

| Line | Meaning |
|---|---|
| `PLUGIN_ID 137 CarPlay` | an installed plugin and its id |
| `CONNECTOR_IN_USE 140 Other` | that plugin has an id of CFW: CFW moves to other ids |
| `CONNECTOR_NO_FREE_RANGE` | there are not seventeen free ids in a row: the installer stops and leaves the CIC as it was |
| `CONNECTOR_CLASH 137 CarPlay` | the id in `CFW/connector.txt` reaches one of another plugin; CFW uses it as you asked |
| `HMI_BUILD B0909-500-0920E (file) CONNECTOR 138` | the build of the CIC, where it came from and the id of CFW |
| `HMI_BUILD ? (dsp_newer) CONNECTOR 0` | build not readable; the DSP image is the one of a newer CIC |
| `HMI_BUILD ? (none) CONNECTOR 138` | build not readable and nothing tells a newer CIC: ids of the 2009 ones, which the others also take |

If you install another plugin after CFW, insert the CFW stick again so that the ids are compared again. Do not edit the manifests.

## Uninstalling

To remove one app: **Settings > CFW > Install and manage apps**, choose the app, then **Options > Remove**.

To remove CFW:

1. Extract `CFW-Uninstaller-<version>.zip` to the root of an empty FAT32 stick. It works with any installed version of CFW.
2. To keep the apps and their data for later, delete `CFW/uninstall_apps` from the stick.
3. Insert the stick when the CIC has fully started. It saves the logs to `CFWLOGS/`, removes CFW and restarts the CIC.

Android Auto and other plugins are not touched. `CFWINSTALL.TXT` ends with `UNINSTALLED_REBOOTING`.

## Files on the stick that change what the installer does

Add them to a stick that holds the whole CFW ZIP: the installer on the stick is what reads them. An empty folder or a `.txt` file
with the same name works too for the two uninstall files.

| File | Effect |
|---|---|
| `CFW/logs_only` (empty) | only export logs to `CFWLOGS/`; nothing is installed and the CIC does not reboot |
| `CFW/uninstall` (empty) | remove CFW: flash entries, runtime and menu files. Apps, their data and logs are **kept** |
| `CFW/uninstall` + `CFW/uninstall_apps` | remove CFW and the whole `/mnt/hbdebug/cicfw/` folder, including apps, data and logs |
| `CFW/connector.txt` with a number | connector id of CFW, also if another plugin has it; the app entries take the sixteen next ones. `0` leaves the choice to HmiMain |
| `cicfw-noautostart` (empty, at the root) | apps with autostart do not start while the stick is inserted |

## Logs

CFW logs to `/mnt/hbdebug/cicfw/logs/` when **Settings > CFW > Logging** is on:

- `framework.log` for CFW itself,
- `<app id>/plugin.log` for each app (including the output of its processes).

The switch also applies to apps that are running. An app log that reaches 1 MB is renamed to `plugin.log.1`, which replaces the
earlier one, and a new log starts. All the logs together take at most 5% of the disk: every minute CFW empties the previous logs and then the oldest
ones until the rest fit.

To collect them, put an empty `CFW/logs_only` on the stick and insert it: the logs are copied to `CFWLOGS/` and nothing else
happens. Archive `CFWLOGS/` before the next export, which reuses the same names. Logs can contain personal data.

## Troubleshooting

| Symptom | What to check |
|---|---|
| No CFW entry at all | `REMOTE_HMI=aktiv`; the three files in `Plugins/CFW/`; the `HMI_BUILD` line in `CFWINSTALL.TXT` (see [2009 CICs](#menu-entries-on-2009-cics)) |
| An app entry is missing | at most sixteen app entries; wait a few seconds after installing; `entries/Rnn.xml` exists on the HDD |
| The CIC reboots in a loop after installing an app | put `cicfw-noautostart` on a stick and insert it, then remove or update that app |
| `EFS_FULL_NO_CHANGE`, `BACKUP_FAILED_NO_CHANGE`, `REMOUNT_RW_FAIL_NO_CHANGE` | flash was not touched; the HDD part may already be updated |
| `PLUGIN_WRITE_FAILED` | check the three flash files together; the previous ones are in `CFWBACKUP/` |
| `EFS_FULL_NO_SLOTS` | not enough flash for app entries; apps still open from Settings > CFW |
| `SLOT_LIMIT` | more than sixteen apps; the rest open from Settings > CFW |
| Incomplete log export (`LOG_COPY_FAIL`) | keep the originals on the CIC and export again |

## Going back to a previous version

1. Keep `CFWINSTALL.TXT`, `pkg.status` and the `CFWBACKUP/` folder.
2. Install the complete package of the version you want. Apps and their data are kept.
3. Never mix the flash files of one version with the runtime of another: install the whole package and let the CIC reboot.
