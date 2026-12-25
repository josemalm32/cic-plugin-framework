# Project rules

- Read the README and the design before implementing. Distinguish host/SH4 capabilities from those tested in the vehicle.
- Use the CIC SH4 ABI documented here and check it against its sources; do not copy NBT ARM layouts.
- Do not modify cic-aa-plugin or its installation to develop this framework.
- Do not claim in-vehicle compatibility because a build or host tests pass.
- The flash loader does not include diagnostics, graphics, module catalog or PRG.
- Do not pass STL, exceptions, BMW objects or C++ memory ownership through the public API.
- Do not unload libraries while callbacks, tasks or instances still reference them.
- HMI calls run on the validated HMI thread; diagnostics and blocking I/O go outside it.
- Do not include firmware, PRG, credentials or user keys in Git.
- Do not deploy to the vehicle as part of a build. Emit reviewable packages and receipts.
- Every user-visible change updates in the same commit: `docs/changelog.md`, the contracts if a signature
  changes and the relevant guide (`docs/develop/moip-api.md` for `diag.h`). Documentation index: `docs/README.md`.
- A new function in `app.h` needs its line in `tools/app_abi.txt` with the new `CF_FRAMEWORK_ABI`; published functions are never
  changed or removed.
- Documentation describes behaviour and usage. Keep test logs and validation notes out of the docs.
- Keep `reserved.h` and `CFW.xml` in sync (build.py verifies it).

## SDK and plugins developed by agents

- To create an app, use the exported SDK `out/CFW-sdk.zip` and start with its
  `AGENTS.md`; it includes tools, a complete template and guides. The plugin does not
  need the CFW checkout or the LVGL engine sources.
- Kit sources: `sdk/`; public API: `include/cicfw/`. The kit's documentation
  paths are resolved inside the extracted SDK. Maintenance: `docs/develop/agent-sdk.md`.
- Apps edit their callbacks/content; UI components are owned by CFW.
  UI/LVGL only in renderers, never in the native adapter or in the recovery process.
- Kit changes require regenerating the SDK, verifying its complete manifest,
  creating a new project outside the checkout and testing the documented commands.
- Do not bypass a project's pin by editing its lock: use its exact SDK or perform an
  explicit, verifiable update. Never overwrite a generated project.
