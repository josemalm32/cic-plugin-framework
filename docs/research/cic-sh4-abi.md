# CIC SH4 ABI: initial reference

## Local primary source

Sibling repository `../cic-aa-plugin`, observed HEAD
`3beb36b662a29a30fc43fc75e68edef694ede9a4`, branch `feature/c13-e90`.
The tree had local changes; HEAD alone does not identify all the bytes read.
That tree has not been modified.

`src/plugin/AAPlugin.cpp` SHA256:
`9c39ef2026c132b41c8c28156e2f7e8978a47387e057dc04456ba776cfbaaa5a`.

`src/plugin/AAPlugin.manifest` SHA256:
`36dd545c4f91de527627649b39561b39e246fc537637608088d004629f90601e`.

Complementary references: `../04_analysis/PLUGIN_SYSTEM_RECONSTRUCTION.md`,
`../04_analysis/LIBAPPFRAMEWORK_ANALISIS.md` and `../cic-aa-plugin/tools/build.py`.
The analysis documents describe static evidence; they do not replace a car receipt.

## Layout used by the existing plugin

| Offset | Field | Handling |
|---|---|---|
| 0..11 | three opaque words | keep zeros; do not invent names/versions |
| 12 | create | factory function pointer |
| 16 | destroy | destruction function pointer |

The structure exported by the current plugin occupies 20 bytes; the loader
analysis demonstrates consumption of those fields, not the universal size of the BMW SDK.
Pointers and unsigned int are 32-bit; SH4 little-endian.

```cpp
void* create(bmw::IDispatcher&, const char* name,
             const bmw::Bundle& dependencies, const bmw::Bundle& parameters);
void destroy(void* native_app);
```

The native PluginApp constructor receives BasicString<char> by value. The local
declaration of BasicString contains a pointer. Delegate used: object + stub, 8 bytes.
The plugin reserves 128 words for PluginApp: this is oversized storage,
**not proof of the real size of the class**. Do not copy a 34-slot NBT vtable.
The existing destruction invokes the native deleting destructor at vtable[1]; do not use
delete on an incomplete declaration or a different C++ allocator.

`addHandlerWithMap` is missing from the C13/2010 framework; keep capability detection
and the Parcel handlers path (`src/bootstrap/input_parcel.c`). In B1009-500-1019C the action 112 of
`CTerminalUIState::onKeyInputEvent` goes through `CRemoteAppAction` like any button and 0x08ce78c4 writes
the Map fields in the order of its hash buckets, `(id ror 4) % 17`: 13 and 12 (long press, released) as one byte (0 or 255), then 11 as u32; for an event, fields 4 and 23 as one byte. Do not impose that export as a dependency of the loader.
updateModel must not be executed from create before the adapter has been started.

## Use in this repository (`src/cic/cic_plugin_abi.h`)

Only these are declared: PluginApp ctor, `addHandler(unsigned, Delegate)`,
`updateModel(unsigned, const char*)`, ctor/dtor of `BasicString<char>` and
`operator new` (`_Znwj`, libecpp-ne.so.4). Compile-time asserts: 32-bit pointers,
Delegate 8 B, `CicPluginAppInfo` 20 B. Libraries linked through stubs (never
packaged): libCoreFramework.A.so, libAppFramework.A.so, libecpp-ne.so.4; real: libc.so.2.

Relevant libAppFramework data (`../04_analysis/LIBAPPFRAMEWORK_ANALISIS.md`, static):
- `Delegate::empty()` is true if object or stub are 0: the object can be any
  non-null pointer. The trampolines use as object an entry `{kind, id}` of their own.
- `addHandler(id, d)` inserts into a PluginApp map (+72); `invokeCommand` looks it up on
  each dispatch and returns 0 if there is no handler.
- `addDataUpdateHandler(id, d)` (map +120) **is not imported**: it is resolved with
  `dlsym(dlopen(0, 2), ...)` as AAPlugin does with `vehicle.location`; if it is missing, the
  data updates are not registered. check_elf rejects a direct import.
- `PluginApp::start` reads DescFile in HmiMain's startup loop (§8.1): the XML
  must be in flash.

HmiMain does not run plugins' static constructors (lesson from cic-aa-plugin v25):
globals only POD with zero or constant initialization; check_elf rejects `.ctors`.
gcc 3.3.5 forbids converting `void*` to a function pointer: use memcpy.

## Tools

Existing base: `ntosh-g++-3.3.5`, `-m4 -ml -fPIC -Os -fno-exceptions -fno-rtti`.
Do not require C++11/17, std::filesystem, std::thread or a .NET runtime. Verify the link
flags and SONAME against build.py before creating the own build.
Link stubs must never be included in the vehicle package.

## Compatibility

First reference: HmiMain 9283417A according to the plugin header. C13 and other variants
are profiles to be checked, not compatibility automatically inherited from Android Auto.
Calls by address will require an exact profile and verified signatures. V1 should
prefer already used exports and does not need AA-specific video/key hooks.

## Findings from direct comparison with the build

build_plugin also uses -fcheck-new and links with ntosh-ld -EL -shared -z defs,
libc.so.2 and pic/libgcc.a. That method avoids introducing libstdc++ from another environment.
The current build does NOT run ntosh-strip on AAPlugin.so (it does on other libraries).
The 82658 bytes of the local package are not a demonstrated stripped measure; the
16 KiB target for the new bootstrap requires its own build and receipt.

onConnect loads libcicaa from the HDD with dlopen(..., 2), resolves C symbols and keeps the
library loaded. This working pattern is the reference for deferred opening.

The plugin's UiGuard serializes certain updates from workers with a mutex;
it does not move them to the HMI thread. The native video calls use another ProcUnit
executor with checks. The framework's UI-only policy is a new decision: do not
attribute to the existing plugin a single universal dispatcher or copy the ARM post/Runnable.
Validate a CIC dispatcher before applying asynchronous list results.

## State focus and native lists (emulated QNX, 2026-12-03)

Verified in IDEmu (HmiMain E9x, `REMOTE_HMI=aktiv`). No car test.

**Focus.** `PluginApp::addHandler(unsigned comp, unsigned type, const Delegate&)`
(libAppFramework 0xb568, map `Map<Pair<uint,uint>,Delegate>` at +144) with
`comp` = id of the `hmiState` and `type` = 1 is invoked on entering the state. The
bootstrap registers it for the Apps state (10) with the same handler as Open (101, now without a button), so
the runtime is loaded on entry without pressing anything. Pattern taken from the NBT
reference (`SecurityMenu`, only as a hint of semantics). The content of the focus
Parcel was not used; the handler is idempotent (second opening = `open` without `attach`).

**Filling a `raListModel`.** Everything resolved with `dlsym` from the runtime; if a
symbol is missing the HMI is not touched.

| Piece | Symbol / layout |
|---|---|
| Cell map | `Map<unsigned,Variant>`: ctor `_ZN3bmw3MapIjNS_7VariantEEC1Ei(map, 10)`, 24 B; `operator[](const unsigned&)` returns `Variant&` |
| Cell | `Variant` = a pointer to `IObjectContainer`; the pointer is assigned in the empty cell |
| Text | `ObjectContainer<BasicString<ushort>>`: 8 B (`new`), vptr = `_ZTVN3bmw7Variant15ObjectContainerINS_11BasicStringItEEEE` + 8 (exported by HmiMain), `BasicString<ushort>` at +4 (`_ZN3bmw11BasicStringItEC1EPKt`); `type()` = 37; `clone()` does `new(8)` and copies +4 |
| Image | `ObjectContainer<PreinstImageID>`: 12 B (`new`), vptr = `_ZTVN3bmw7Variant15ObjectContainerINS_14PreinstImageIDEEE` + 8, `PreinstImageID` (id and kind, 8 B) at +4 (`_ZN3bmw14PreinstImageIDC1Ej(imageId)`); `type()` = 87 |
| Table | `DataTableBase(Map*, columns)` (libCoreFramework 0x1106c, 14 B): an array of `columns` maps, 24 B each, one per column and keyed by row (`at(row, column)` = `maps[column][row]`, 0x11108) |
| Send | `PluginApp::updateModel(unsigned, const DataTableBase&)` (libAppFramework 0xae92) |

Tested with 1 column and 3 rows of ASCII text widened to UTF-16; the HMI shows
the list. The map is kept (not destroyed after `updateModel`): it has not been
verified whether HmiMain copies the table, nor repeated refresh, nor empty lists.

**Selection.** `<list model="103" action="111">` invokes action 111 with a 6 B Parcel,
big-endian: `u16` action id (`006f`) + `u32` row counted from 0. Observed
with the three rows: `00000000`, `00000001`, `00000002`. Safe reading of the Parcel in
tests: `Parcel::size() const` and `Parcel::operator[](unsigned)`.
