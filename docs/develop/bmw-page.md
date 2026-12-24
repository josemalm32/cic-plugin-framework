# BMW HMI page (`hmi_page`)

A native module can publish one shared BMW screen: a title, a label, a button, a radio option, three tool
icons with help texts and a list. The firmware interprets a fixed XML structure (state 30 in `CFW.xml`); the
module only changes the values at runtime. Added in 0.8.5 without changing the ABI number; 0.9.1 adds a list screen, an
Options menu and a popup ([Templates](#templates-091)).

## Which interface to choose

| Need | Use | Limit |
|---|---|---|
| A plugin menu | state 10: `rows` and `select` | one-column list and a status label |
| BMW screen with extra controls | state 30: `hmi_page` | fixed order, number of controls and icons |
| Full-width BMW list with a title | state 50: `hmi_screen` | one optional label above the list |
| Options menu (OPTION key) of that list | `hmi_options` | three entries and one checkbox |
| Yes/No question | state 60: `hmi_popup` | one text, one or two buttons |
| Own full-screen drawing | state 20: `enter_fullscreen` and a [renderer](graphics-input.md) | the renderer draws and recovers its overlay |
| One BMW entry per app | [per-plugin entries](menu-entries.md) | up to sixteen, generated from the installed apps |

The demo simulates a music player: it opens no audio stream and registers no media source. The page works without
CAN traffic.

<p align="center"><img src="../images/native-player.png" width="70%" alt="Native BMW player page built with CFW"></p>

*Native player page built with `hmi_page` (simulated tracks).*

## Calling it

`CicFwHmiPageV1` lends the strings for the duration of the call. `NULL` empties a field; passing `NULL` as the page
returns to the module list.

```c
#include <stddef.h>
#include "cicfw/module.h"

int show_track(const CicFwHostV1 *h, const char *title, int paused)
{
    CicFwHmiPageV1 p = {0};
    if (!h || h->struct_size < offsetof(CicFwHostV1, hmi_page) + sizeof h->hmi_page ||
        !h->hmi_page || !(h->capabilities & CICFW_HOST_CAP_HMI_PAGE))
        return -1;                                    /* fall back to the normal menu */
    p.title = "Music";
    p.label = title;
    p.button = paused ? "Play" : "Pause";
    p.radio = "Repeat";
    p.checked = 0;
    p.tooltip[0] = "Previous";
    p.tooltip[1] = p.button;
    p.tooltip[2] = "Next";
    return h->hmi_page(h->ctx, &p);
}
```

Rules:

- Call from `select` or from `event` of type `CICFW_MOD_EV_ACTION`, on the HMI thread, with the context received from the host.
  `init`, `rows`, timers and workers are outside the contract.
- Check `struct_size` with `offsetof`, then the pointer, then `CICFW_HOST_CAP_HMI_PAGE` (bit 4). Offer the normal menu when
  support is missing; the demo keeps `min_framework=2` this way. `min_framework=4` alone also accepts 0.8.4.
- Each publication replaces all fields. The first call opens page 30, later calls update the models without navigating again.
- Text limits: 95 UTF-16 units per text (96 with the terminator, BMP only, other characters replaced). List rows allow 64 bytes
  including the terminator, up to 32 rows. Always respect the maximum received.
- `0` means sent, `-1` is a local rejection: missing capability, wrong turn, inactive module, another screen busy, return without a
  page, or failure of the boolean adapter. `updateModel(unsigned, bool)` availability is checked on publish.
- When changing page return `CICFW_SEL_STAY` and adapt `rows`. The radio option needs the module to update `checked` itself. To go
  back from an action pass `NULL`. Do not request fullscreen at the same time.
- Slow work goes outside HmiMain. Do not keep a Parcel passed to a callback.

## Actions and ids

| Control | Id | Action constant |
|---|---:|---|
| Label / separator | 33 / 34 | none |
| Button | 35 | `CICFW_HMI_BUTTON` (113) |
| Radio option | 36 | `CICFW_HMI_RADIO` (114) |
| Page list | 37 | 111 to `select` |
| Tool 1 / 2 / 3 | 38 / 39 / 40 | `CICFW_HMI_TOOL1..3` (115, 116, 117) |
| Return | 10 | event 24 to action 22 |

Models: title 150, label 151, button 152, option text 153 and boolean 157, helps 154 to 156, tool icons 158 to 160 (PIM
references 56992, 57350, 56991). Models 230 to 243 are the data requests. Full table in
[`reserved.h`](../../src/bootstrap/reserved.h). The XML reserves the structure of `toolbarHmiState`, separator and controls.
`PluginApp` exposes `updateModel` for `BasicString`, `DataTableBase` and `bool` only; no public control constructor at runtime was
found. HmiMain also contains image, gauge, input, chart and locationInput components; they are not exposed yet. The checkbox is
available inside the Options menu.

## Templates (0.9.1)

Three more BMW templates, each with its own host pointer, capability bit and `struct_size` in the structure the module
passes. Set `struct_size = sizeof` the structure. Rules, text limits and the result (`0` sent, `-1` unavailable) are those of
`hmi_page`. When a template is missing, show the same content in the module's own list: the demo does this for each of them.

| Function | Capability | Structure | Actions to `event` |
|---|---|---|---|
| `hmi_screen` | `CICFW_HOST_CAP_HMI_SCREEN` (bit 8) | `CicFwHmiScreenV1`: `title`, `label` | list rows go to `select` (111) |
| `hmi_options` | `CICFW_HOST_CAP_HMI_OPTIONS` (bit 16) | `CicFwHmiOptionsV1`: `entry[3]`, `check`, `checked` | `CICFW_HMI_OPTION1..3` (118 to 120), `CICFW_HMI_CHECK` (121) |
| `hmi_popup` | `CICFW_HOST_CAP_HMI_POPUP` (bit 32) | `CicFwHmiPopupV1`: `title`, `text`, `yes`, `no` | `CICFW_HMI_POPUP_YES` (122), `CICFW_HMI_POPUP_NO` (123) |

```c
#define HAS(h, f, cap) ((h)->struct_size >= offsetof(CicFwHostV1, f) + sizeof (h)->f && \
                        (h)->f && ((h)->capabilities & (cap)))

static int show_list(const CicFwHostV1 *h, unsigned checked)
{
    CicFwHmiScreenV1 s = {0};
    CicFwHmiOptionsV1 o = {0};
    if (!HAS(h, hmi_screen, CICFW_HOST_CAP_HMI_SCREEN))
        return -1;                                   /* keep the rows in the module list */
    if (HAS(h, hmi_options, CICFW_HOST_CAP_HMI_OPTIONS)) {
        o.struct_size = sizeof o;
        o.entry[0] = "Sort";
        o.entry[1] = "Delete all";                   /* NULL hides an entry */
        o.check = "Show details";
        o.checked = checked;
        h->hmi_options(h->ctx, &o);
    }
    s.struct_size = sizeof s;
    s.title = "Library";
    s.label = NULL;                                  /* no label above the list */
    return h->hmi_screen(h->ctx, &s);
}
```

**List screen.** A plain `hmiState` (layout 5001) that fills the application pane, with the title in its header, an optional
label and the same list model as the module menu: `rows` and `select` work as on the module page, including `« Volver`. The first call opens state 50,
later calls update the texts. `hmi_page` and `hmi_screen` share the screen reservation: a module shows one or the other,
and `NULL` to either returns to the module list. Do not request fullscreen at the same time.

**Options.** The OPTION key on the list screen opens its Options menu: the BMW system entries first, then up to three
entries and one checkbox. Entries or a checkbox passed as `NULL` are hidden. Like the page radio option, the checkbox does not change by itself: on
`CICFW_HMI_CHECK` flip the value and publish the options again. Options may be published before or after `hmi_screen`.

**Popup.** A confirmation window over the module list, the page or the list screen (not over fullscreen). `yes` is
required; `no` passed as `NULL` hides the second button. After `CICFW_HMI_POPUP_YES` or `CICFW_HMI_POPUP_NO` the runtime
closes the popup and returns to the screen beneath; the module may open another popup from that callback. Leaving the popup
with BACK delivers `CICFW_HMI_POPUP_NO`. `hmi_popup(ctx, NULL)` closes it without an answer.

| Control | Id | Model |
|---|---:|---|
| List screen: title, label, list | 50, 53, 54 | 161, 162, 103 |
| Options entries, checkbox | 55 to 57, 58 | 163 to 165; text 166, boolean 171 |
| Popup: title, text, Yes, No | 60, 63, 64, 65 | 167, 168, 169, 170 |

Navigation: event 52 (action 51) opens state 50; `popupEvent` 62 opens the popup, which the HMI manages as a popup.
Hidden components use `PluginApp::setProperty` with property 3: a hidden Options entry keeps an empty row in the menu, and
without that symbol it stays visible with an empty text.

## Rows with check marks

`hmi_form` draws the check marks of BMW in front of the rows of the list, in the module list, `hmi_page` and `hmi_screen`.
Capability `CICFW_HOST_CAP_HMI_FORM` (bit 256). It is called from `rows()`, which then returns the same number of rows with
their text; the marks last for that paint.

| Kind | Mark |
|---|---|
| `CICFW_ROW_CHECK` | a box, empty or ticked |
| `CICFW_ROW_RADIO` | a tick on the chosen row, nothing on the others |
| `CICFW_ROW_BUTTON` | none; the text is aligned with the others |

Pressing a row calls `select()` as usual. The module changes `checked` and asks for a new paint with `refresh`.

An isolated app sends the rows and their marks together:

```c
CicFwHmiRowV1 rows[] = {{CICFW_ROW_CHECK, on, "Coolant hot"}, {CICFW_ROW_BUTTON, 0, "   From 110 °C"}};
cfw_hmi_form(rows, on ? 2 : 1);
```

On an HmiMain without the marks an isolated app shows `[x]` or `[  ]` in the text. In an app opened from the menu of CFW
instead of its own entry, the column of the marks is wider.

## Notices (0.9.7)

`hmi_notice` shows a short text in the line where BMW shows its Check Control messages. It works from any thread and with
the module off screen, so a background service can use it. Capability `CICFW_HOST_CAP_HMI_NOTICE`; it is absent on HmiMain
builds without a row in `src/runtime/notice_hmi.c`.

```c
CicFwNoticeV1 n = {sizeof n, "Coolant hot: 112 \xc2\xb0""C", 8000, 0};
if (HAS(h, hmi_notice, CICFW_HOST_CAP_HMI_NOTICE)) h->hmi_notice(h->ctx, &n);
```

| Field | Meaning |
|---|---|
| `text` | UTF-8, up to 63 characters, copied during the call |
| `ms` | time on screen, 2000 to 20000 |
| `style` | 0 to 2, one of the three icons of the car's own messages |

Up to four notices wait their turn and the same text waits only once. A message of the car has priority: a notice waits
until it is gone, and is dropped from the screen without touching it if one arrives.

**Fixed text (0.9.8).** With `ms = CICFW_NOTICE_FIXED` the text stays. Another fixed text replaces it in place, at most once
per second, and an empty one removes it. All modules share one fixed text. Notices and messages of the car go over it and it
comes back afterwards. Capability `CICFW_HOST_CAP_HMI_NOTICE_FIXED`. Remove the text in `shutdown`.

The line belongs to the main menu of the CIC: HmiMain hides it when the menu is left and restores it on return.

## Flow from a press to the page

1. A selection in the list arrives through action 111; the runtime extracts the row and calls `select`.
2. The module fills `CicFwHmiPageV1` and calls `hmi_page`. The adapter publishes the boolean and the seven texts.
3. On the first call the active module is reserved in the runtime, `g_native_page` is set and event 32 (navigate) is deferred until
   the mutex is released, so focus can re-enter.
4. An action 113 to 117 arrives at `event`. The module changes its state and republishes the full page.
5. `« Volver` in the list, or `hmi_page(ctx, NULL)`, requests event 24. When the CFW state regains focus the runtime sends
   visibility 0, releases the screen and delivers `CICFW_MOD_EV_FOCUS` with id 1 so the module returns to its menu.

Complete example: [`native_demo.c`](../../examples/native-demo/native_demo.c). Components and variants available in the firmware:
[cic-components](../research/cic-components.md) and the icon guide [cic-resources](../research/cic-resources.md).
