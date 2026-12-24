# Using CFW

CFW adds one entry to the CIC settings and one entry per installed app in the BMW section that app chooses.

| Entry | Where | What it shows |
|---|---|---|
| **CFW** | Settings | install and manage apps, logging switch, restart offer |
| **One per app** (up to sixteen) | the section the app asks for: Multimedia, Vehicle information, Navigation, Radio, Phone, ... | the app itself |

## Settings > CFW

| Screen | Rows | On press |
|---|---|---|
| CFW | `Install and manage apps`, `Logging: On/Off`, `Restart CIC (apply changes)` when a change needs it (see [below](#when-a-restart-is-needed)) | open Manage; toggle logging; restart (asks for a second press) |
| Manage | `+ Name` for each app on the USB that is not installed, then the installed apps (a dot when the USB carries a different version), `« Back` | `+`: install; installed app: Options |
| Options | `Open <name>`, `Update to <version>` (only with a different version on the USB), `Remove <name>`, `« Back` | open, update, remove, back |

Texts follow the CIC language (Spanish or English).

### Installing an app

A stick with CFW and apps needs no menu: the [USB installer](install.md#app-updates) installs them. To add an app to a CIC that already has CFW:

1. Copy the app folder to `plugins/<id>/` on a USB stick (an app release ZIP already has this layout; it can share the stick with
   the CFW package).
2. Insert the stick and open **Settings > CFW > Install and manage apps**.
3. Select `+ Name`. The row shows `Working...` until it finishes.
4. The app appears in its BMW section a few seconds later. The CIC does not restart.

### When a restart is needed

CFW shows `Restart CIC (apply changes)` only when:

- a **native** app that was already open since the last boot was updated or installed again in another version,
- an update changes the name of the app or its BMW section,
- a BMW menu entry had to be written to flash, for example because the flash was almost full before.

The [USB installer](install.md#app-updates) installs new apps and updates the installed ones by itself when the stick has CFW.
Without it, updating works the same way from **Options > Update to**. Removing an app keeps only its data folder.

Versions are compared for equality only: a different version on the USB is offered as an update, whether it is newer or older.

## App entries

Each installed app gets its own entry in the BMW section named in its `plugin.ini` (`menu=`):

- A **native** app opens its page directly. iDrive BACK leaves it.
- An **exec** app (own process, own graphics) shows `Open <name>`; the program starts only when you press it.
- The row of a removed app turns grey and disappears the next time the CIC starts.

Entries are refreshed after every install, update or removal. A changed title or section is shown after a restart.
An app can always be opened from **Settings > CFW > Manage > Options > Open**, even without its own entry.

## Apps that start by themselves

Apps marked `autostart=1` start about 10 seconds after the CIC boots, without opening their menu (for example, a service that
connects to a phone).

If a broken app makes the CIC reboot:

- Isolated apps (`type=app`, such as BMW Alerts) run apart from the BMW interface. They always start, also after short trips.
- For the other apps CFW stops autostarting after two boots in a row that did not last two minutes, and the CFW label warns
  about it. Installing, updating or deleting any app clears that counter.
- An empty file `cicfw-noautostart` at the root of an inserted USB stick disables autostart while the stick is in.

## Common messages

| Message | Meaning |
|---|---|
| `Name (requires CFW N)` / `CFW update required` | the app needs a newer CFW: update CFW |
| `App update required` | the app is too old for this CFW: update the app |
| `Restart required` | a loaded native app was updated: restart the CIC |
| `Incomplete CFW installation. Reinsert USB.` | some CFW files are missing: run the CFW installer again |
| `Runtime unavailable on HDD` | the HDD is not ready or `runtime.so` is missing: wait, or reinstall CFW |

More: [installation and troubleshooting](install.md).
