# V1 contracts

The loader, the runtime and the native modules are implemented. The current C contracts are in
`include/cicfw`. The service proposals below do not imply availability. See the
[BMW page extension](bmw-page.md), the [architecture](../design/architecture.md) and the [status](../changelog.md).

## Bootstrap -> runtime

Implemented in `include/cicfw/runtime.h` (not frozen until the car
gates are passed). C symbol `cicfw_runtime_query` (`CICFW_RUNTIME_QUERY_SYMBOL`),
with no constructors with external effects; returns `const CicFwRuntimeV1 *` owned
by the runtime, valid until the end of the process:

| Field | Type | Validation rule (`cicfw_validate_runtime`) |
|---|---|---|
| `abi_major` | uint32 | == `CICFW_RUNTIME_ABI_MAJOR` (1), otherwise INCOMPATIBLE |
| `struct_size` | uint32 | >= sizeof(CicFwRuntimeV1), otherwise INVALID; larger = extension accepted |
| `capabilities` | uint32 | bits not offered by the bootstrap -> INCOMPATIBLE |
| `attach(context, native_app)` | CicFwStatus | mandatory |
| `open(context)` | CicFwStatus | mandatory |
| `shutdown(context)` | void | mandatory |
| `dispatch(context, kind, id, parcel)` | int32 (1 = handled) | mandatory |

Statuses: `CICFW_OK` 0, `UNAVAILABLE` -1, `INCOMPATIBLE` -2, `INVALID` -3, `BUSY` -4,
`INTERNAL` -5. Event types: `CICFW_EV_ACTION` 1, `CICFW_EV_DATA_UPDATE` 2,
`CICFW_EV_KEY` 4, `CICFW_EV_VISIBILITY` 5 and `CICFW_EV_CAPABILITIES` 6.
The runtime consumes capabilities event 6 itself. Module event 6 is a separate callback for list navigation.
Focus 3 is synthesized by the runtime for modules when returning to their page.

`attach(context, native_app)` receives two borrowed handles, kept until shutdown.
Only the runtime adapter interprets native_app as a BMW object. context identifies
the bootstrap instance, not a pointer to public BMW structures.
attach does not throw exceptions nor start blocking work. Returning `CICFW_OK` is the
commitment: from there the runtime keeps its context and reports problems through
a degraded state. A failed attach must not leave references or pending work;
the loader does not call it again until restart. query does not register callbacks or tasks;
the loader keeps loaded until the end of the process even an ELF whose descriptor it rejects.
shutdown runs on the HMI thread and cancels use of the app before destroying it.

Loader state machine (`src/bootstrap/loader.c`, tests in `tests/host/`):

| State | Open | dispatch | shutdown |
|---|---|---|---|
| EMPTY | loads; if file missing -> UNAVAILABLE and stays EMPTY (retry) | ignored (0) | -> SHUTDOWN |
| REJECTED | returns the saved error; no reload (restart) | ignored | -> SHUTDOWN, no callback |
| ATTACHED | `open(context)` | `dispatch(...)` | `shutdown(context)` once |
| SHUTDOWN | UNAVAILABLE | ignored | no effect |

Missing symbol, null/invalid/incompatible descriptor or failed attach -> REJECTED.
There is no dlclose: no ELF is unloaded.

Events: the bootstrap registers in the factory a trampoline for each reserved ID of
`CFW.xml` (`src/bootstrap/reserved.h`): actions 110-117 and, if the profile exports
`addDataUpdateHandler` (resolved by dlsym), data updates 230-243. The trampoline
forwards `(kind, id, borrowed Parcel)` only in ATTACHED. The runtime does not call
addHandler; the Parcel is opaque outside the CIC adapter and valid only during the call.
There is no menu SDK inside the bootstrap. The runtime's own descriptor is not
pluginAppInfo and does not use its opaque words for versioning.

Background loading: the bootstrap calls `attach` without `open` (`cicfw_loader_attach`)
from a `PluginApp::post` on the HMI thread; the first `open` arrives on focusing Ajustes CFW or the app's entry (Apps up to 0.8.5).
The runtime must not assume that `open` follows `attach` immediately.

## Runtime -> module

Implemented in `include/cicfw/module.h` (V1 since framework ABI 2, extended up to ABI 4).
C symbol `cicfw_module_query` -> `CicFwModuleV1 {abi_major, struct_size, init,
shutdown, rows, select, event}`. The runtime provides `CicFwHostV1 {refresh,
enter_fullscreen, leave_fullscreen, set_message, log, parcel_bytes, dir,
native_app}` as a prefix. It is followed by capabilities, gfx_library, request_leave_fullscreen, data_dir, spawn_logged, hmi_page, hmi_screen, hmi_options, hmi_popup, hmi_notice, hmi_form and sound. Verify struct_size before reading each extension. Details and rules in [plugins](plugins.md), "Types".

### Sound connections (framework ABI 8)

The car routes the navigation voice and the microphone only while its connection master holds a connection, and only HmiMain can
ask for one, on its HMI thread. `host->sound(ctx, want)` says what the module needs from now on and returns what it has, from any
thread and without waiting. Check `struct_size` and `CICFW_HOST_CAP_SOUND`.

| Value | Connection | Device the module opens (io-audio) |
|---|---|---|
| `CICFW_SOUND_VOICE` | `0x58`, navigation voice to the speakers | FABNavi, playback 0 |
| `CICFW_SOUND_MIC` | `0x2E`, microphone to speech | FACBMIC, capture 0, voice 1 of 4 |
| `CICFW_SOUND_NONE` | none: gives back the one it had | |

```c
while (speaking) {                       /* thread of the module, about every 50 ms */
    if (host->sound(host->ctx, CICFW_SOUND_VOICE) == CICFW_SOUND_VOICE) write_block();
    else keep_the_sound_for_later();     /* never write to the device now */
}
close_device();
host->sound(host->ctx, CICFW_SOUND_NONE);
```

- One connection at a time. The module on screen goes first. The microphone is only for the module on screen; the voice is also served in
  background, to one module until it no longer needs it.
- CFW looks every 100 ms, asks once and reads the answer from the connection table of HmiMain. After three refusals it asks again only
  when the request changes.
- A connection that is taken away is reported 0.5 s before it goes. One that is no longer needed is kept for 0.2 s.
- If the car or another plugin already has the connection, CFW waits for it to be free.
- CFW gives the connection back when the module or the app ends, also when it crashes.
- The addresses are in `src/runtime/sound_hmi.c` and `src/runtime/hmi_thread.c`, one row for each HmiMain build. The code behind them is
  compared before use; on any other build the capability is absent.

The music of the car is not one of these connections.

### Logging (framework ABI 4)

- `host->log(ctx, text)` enqueues a line in
  `/mnt/hbdebug/cicfw/logs/<id>/plugin.log`. The framework chooses the ID from
  the loaded module and writes in the background. A log that reaches 1 MB is
  renamed to `plugin.log.1` and a new one starts.
- `host->spawn_logged(ctx, path, argv)` appends the child's stdout and stderr to the
  same file. It is invoked from a worker and returns an awaitable PID.
  The worker may keep the function and its context until it finishes
  cleaning up its children. The field is checked by `struct_size`.
- `exec` plugins opened from their entry or from Ajustes CFW also write to their file.
  The runtime writes to `/mnt/hbdebug/cicfw/logs/framework.log`.
- The installer keeps the structure in `CFWLOGS/` on the USB. With
  `CFW/logs_only`, inserting only does that copy. A second copy updates
  the same destinations. The files on the CIC accumulate sessions.

Order: query -> validation (abi_major, struct_size, mandatory functions) -> init
-> (rows/select/event)* -> shutdown. shutdown on deleting the plugin or on closing the
runtime, without unloading the ELF. All calls to the module on the HMI thread, never
concurrently; `refresh` is accepted from any thread. The rows are published in the
reserved list 103 and the full screen is the reserved terminalUI 20: the module
does not receive arbitrary BMW IDs. One instance per app.

## Native list navigation

The entry used to open a module determines who supplies the exit. Opening a
native module displays its rows. It does not invoke the first row's action.

| Entry | What the driver sees | How to leave |
|---|---|---|
| Dedicated BMW entry (R00–R15), installed native module, CFW 0.8.11+ | The module list on focus and after installation completes on this entry | Physical iDrive BACK |
| Settings > CFW > Manage > Options > Open | The module list with a runtime exit unless the module supplies navigation | Select the runtime exit to return to CFW |
| Dedicated entry, missing module | Install if the matching USB package is available, otherwise a settings hint | iDrive BACK |
| Dedicated entry, executable plugin | Open, requiring an explicit selection | iDrive BACK |

A module that cannot load may still show Open for retry. A higher required
framework ABI blocks launch. An already loaded library from a different
version can require a CIC restart. Keep setup and recovery in Settings > CFW.

### Handling Back in a native list

Build the rows for the current page in `rows`. Keep an action for each
visible row and update the page in `select`. Return `CICFW_SEL_STAY` after
internal navigation so CFW repaints. `CICFW_SEL_BACK` leaves the module for
the runtime menu. It does not simulate the physical BACK button.

Since 0.8.10, before appending its exit to a nonempty list, CFW can call
`event(self, CICFW_MOD_EV_BACK_POLICY, id, NULL)`. The ID is the number of
module rows just rendered. Check the visible actions from that render.
For example, a module that puts Back or Cancel first can use this branch
inside its event callback, before handling other events.

```c
if (kind == CICFW_MOD_EV_BACK_POLICY) {
    /* first_action is recorded by rows() for the current list. */
    return id && (page->first_action == ACTION_BACK ||
                  page->first_action == ACTION_CANCEL)
        ? CICFW_BACK_PROVIDED : 0;
}
```

Only `CICFW_BACK_PROVIDED` suppresses the extra row. A generic handled
result of 1, an absent callback or an empty list keeps the runtime exit.
The callback is a synchronous query on the HMI thread. Do not navigate,
start work or request a refresh from it. On a dedicated nonempty list
0.8.11 skips both the query and the extra row. Always build your own
internal navigation independently of receiving this event.

Older releases before 0.8.10 append their exit even on subpages.
The event adds no fields to V1. Keep the existing ABI checks and ignore
unknown events. Test both launch paths, including a confirmation page
where Cancel returns to the previous list without executing the action.

## Trust and isolation

In V1 all `native` modules receive `native_app` as a borrowed opaque
pointer. They run inside HmiMain. Load only trusted modules.
The separation by `CICFW_CAP_NATIVE` and HmiMain profile belongs to the initial
design and is not a check of the current loader.

## Data and ownership

- C API with fixed-width integers and structures with explicit size.
- Opaque handles; no STL container or BMW class crosses the boundary.
- NUL-terminated UTF-8 text within the field limits; host copies when accepting UI content.
- Whoever allocates memory frees it on their side. Do not return a char* that the other side must free.
- Callbacks receive borrowed data valid only during the call.
- Distinct statuses: OK, unavailable, incompatible, invalid, busy and internal error.
- No exceptions between modules; non-blocking callbacks and no direct access to the HMI.

## HDD catalog

`apps/<id>/<version>/plugin.ini` uses a small INI format (see [plugins](plugins.md)):
id, name, version, type, `exec`/`lib` and `min_framework`. Only a local basename is accepted;
absolute paths, `..`, duplicates and oversized metadata are rejected.
`apps/<id>/active` selects the version. The native ELF is loaded by autostart or on opening the app.
Metadata and activation files have limits before reading/allocating memory.
The specific limits are frozen with fixtures from the catalog task.

V1 offers no hot unload. Incompatible versions appear as unavailable
without invoking their callbacks. Failures during dlopen of a valid ELF and third-party code
are not isolated; only reviewed in-house modules.

## Planned services

External process communicating over local IPC. The UI module never waits for a diagnostic
response on the HMI thread. Protocol with version, maximum length and request ID;
results with monotonic timestamp, status and unit. A timeout invalidates the value.
Diagnosis already works this way: `cfwdiagd` and its client `diagc.h`, see the [MOIP API](moip-api.md#shared-service).

### SDK3 extension (CFW 0.6)

`module.h` keeps major ABI V1 and adds fields at the end of the host: KEY/VISIBILITY
capabilities, graphics provider path, asynchronous exit request and
stable per-plugin data directory. Check `struct_size` before reading them.
KEY4 events carry a borrowed `CicFwKeyEventV1` (not Parcel); VISIBILITY5
carries id0/1 and NULL. The C ABI V1 library `gfx.h` lives on the HDD, only for renderer
processes. Contracts and limits: [SDK3 graphics/input](graphics-input.md).

## Deferred opening (contrast with Android Auto)

Factory: build the app and register a minimal handler, without accessing the HDD. First
press: load/validate/attach and then explicit open(context). Later presses
call open on the same instance; they do not repeat attach. If there was no
file or dlopen failed, a retry is allowed. A loaded incompatible ELF requires
a restart. The runtime does not depend on receiving a focus event prior to its loading.
