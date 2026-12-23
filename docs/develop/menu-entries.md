# BMW menu entries

How CFW puts **Settings > CFW** and one entry per app into the BMW menus. For what the user sees, read
[using CFW](../user/using-cfw.md).

## Choosing the section

An app picks its BMW section with `menu=` in its [`plugin.ini`](plugins.md#pluginini):

```ini
[plugin]
id=native-demo
name=Demo native
version=1.1.0
type=native
lib=native_demo.so
min_framework=2
menu=VehicleInformation
```

Sections (case-sensitive): `Multimedia` (default, also for empty or `Apps`), `VehicleInformation`, `Settings`, `Navigation`,
`Radio`, `Phone`, `OnlineServices`, `Addressbook`. The entry icon is the one BMW uses for that section
([components](../research/cic-components.md)).

| Field | Effect on the entry |
|---|---|
| `id` | stable key of the app folder, the entry and `routes.ini` |
| `name` | entry title, up to 31 bytes |
| `menu` | BMW section |
| `type`, `lib`, `exec` | a native app opens directly; an exec app shows `Open <name>` |
| `min_framework` | the entry refuses to open an app that needs a newer CFW |

## What is on the CIC

```text
/mnt/EFS_RO/Hmi/data/ro/Plugins/          (flash)
  CFW/CFW.so  CFW/CFW.xml  CFW/CFW.manifest     Settings > CFW, and the bootstrap of every entry
  R00/R00.manifest                               app entry 0: loads CFW/CFW.so
  ...
  R15/R15.manifest                               app entry 15

/mnt/hbdebug/cicfw/                       (HDD)
  entries/R00.xml ... R15.xml                    XML of each app entry
  routes.ini                                     R00=<app id>, R01=<app id>, ...
```

- **One binary.** Every manifest loads the same `CFW.so`. HmiMain maps it once and calls its factory once per manifest. Each call
  keeps its own state, and the manifest name chooses the route: `CFW` is Settings, `Rnn` is the app listed for it in `routes.ini`.
- **Small flash footprint.** An app entry is one manifest of about 0.5 KiB. The flash budget of `CFW.*` is 16 KiB.
- **All sixteen manifests are always in flash**, used or not. HmiMain reads manifests only while it starts; an entry without XML
  stays out of the BMW menus.
- **XML on the HDD.** The XML of `CFW` stays in flash, so Settings works even without the HDD. The XML of an app entry is on the HDD.
  If HmiMain starts before the HDD is mounted, the entry starts later, on the HMI thread, as soon as its XML is there (the same
  technique as the CarPlay plugin of bmw-cic-mmi: `PluginApp::start` and `activate` are wrapped per entry).
- **Entries change while the CIC runs.** One thread looks at the XML files every second. An XML that appears starts its entry; one
  that goes away disables it (`PluginApp::deactivate`), and the entry is active again when the XML comes back.
- **The title and the section are fixed until HmiMain starts again.** HmiMain reads them once per entry and has no way to change
  them later. A removed app leaves a grey row until then.
- **Up to sixteen entries** (`R00`..`R15`). More apps are still reachable from Settings > CFW > Manage > Options > Open.

## How entries are generated

The USB installer and the package worker (`pkg.sh`, run by Settings after install, update or removal) share
[`slots.sh`](../../packaging/hdd/slots.sh):

1. Read `plugin.ini` of every app installed on the HDD (`apps/<id>/active`).
2. Map `menu=` to a section.
3. Choose the entry number. An installed app keeps the one it has in `routes.ini`. A new app gets, in this order: the grey row it
   left when it was removed, an entry without a title yet, any other free one.
4. Fill the templates `slot.xml` and `slot.manifest` with `cfwtool tmpl` (the CIC has no `sed`) using the section and `name=`.
5. Write `routes.ini` and `entries/Rnn.xml` to the HDD and delete the XML of removed apps. Write the `Plugins/Rnn/Rnn.manifest`
   that are missing to flash and to the alternate `hbuser` tree.

Entries are regenerated from the installed apps every time; they are never backed up. The titles HmiMain has read since it started
are kept in `/tmp/cfw_row_Rnn`. Settings asks for a restart only when a manifest was written or when an entry gets another title or
section. Installing 0.9 or later also removes the `Rnn.so` and `Rnn.xml` flash files of earlier versions.

| Line in `CFWINSTALL.TXT` or `menu.log` | Meaning |
|---|---|
| `SLOT`, `SLOTS_INSTALLED`, `SLOTS_SAME` | entries written or unchanged |
| `ENTRY_XML_REMOVED` | the entry of a removed app was disabled |
| `ENTRY_TITLE` | the entry has another title or section: shown after a restart |
| `SLOT_REMOVED` | an entry manifest was deleted from flash |
| `EFS_LOW_ONLY_USED_SLOTS` | less than 96 KiB free in flash: only the entries in use get a manifest, so a new app needs a restart |
| `SLOT_LIMIT` | more than sixteen apps |
| `EFS_FULL_NO_SLOTS` | less than 64 KiB plus 2 KiB per entry free in flash; entries skipped |

## How the runtime is shared

All entries load the same `runtime.so`. The first attach prepares the catalog and the module environment, the following ones
share it. When the focus moves to another entry, `cf_hmi_bind` points the models at that entry's BMW object; actions of the other
entries are ignored. Only the `CFW` entry runs the background start used by [autostart](plugins.md#autostart-autostart1).

- A native app opens on focus, also right after installation. iDrive BACK leaves it; no extra launcher row is added.
- An exec app starts only when **Open** is pressed, so returning to the entry never spawns a second process.
- The app id is resolved and the minimum framework version is checked every time the entry opens.
