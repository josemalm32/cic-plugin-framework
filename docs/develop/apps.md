# Isolated apps

`type=app` in `plugin.ini`: an app in C, built with a free GCC and run in its own process. The guide for writing one is
part of the SDK: [Isolated apps](../../sdk/docs/apps.md). This page describes how CFW runs it.

## Parts

| Part | Where | Job |
|---|---|---|
| `app.so` | `apps/<id>/<version>/` | the app; imports only what `cicfw-app` exports |
| `cicfw-app` | `/mnt/hbdebug/cicfw` | host process: loads `app.so`, gives it LVGL, the CFW components and the services |
| supervisor | inside `runtime.so` | starts, watches and ends one host per app; shows its rows and BMW screens |

The host is linked with the QNX compiler and carries its own LVGL. HmiMain never maps app code. The public contract is
[`app.h`](../../include/cicfw/app.h) V1; the messages between supervisor and host are private
([`wire.h`](../../src/app/wire.h)) and both files are always installed together.

## Messages

Two pipes carry fixed 512-byte records, small enough to be written whole. Writes from HmiMain never block: when the pipe
of an app is full the record waits in a queue. What an app asks from the BMW interface is applied on the HMI thread in
its next turn, within about 100 ms, and only while that app is on screen; a page that could not be shown is answered with
`CFW_HMI_LIST`.

While a BMW page or screen of the app is open, its focus changes go to `hmi` as `CFW_HMI_SHOWN` and `CFW_HMI_HIDDEN` and never
to the full screen. A hidden event in the first second is part of the change to the page and is dropped.

`cfw_log` writes to `logs/<id>/plugin.log` with the time in front. The host follows the Logging switch while it runs and renames
a log of 1 MB to `plugin.log.1`.

## Failures

| Case | Result |
|---|---|
| the process ends or crashes | the full screen is closed, the reason goes to the log of the app |
| no answer in 8 s (20 s while starting) | the process is killed; same as a crash |
| crash on screen | a small guard process gives the display back to HmiMain |
| the app ends in any way | its BMW page closes and its fixed notice is removed |
| shutdown or uninstall | `stop` runs; the process is killed if it has not ended in 3 s |

The host runs with a lower priority than HmiMain and rests after each frame as long as the frame took, 300 ms at most.

## Compatibility of the two compilers

CFW uses GCC 3.3.5 of QNX 6.3.2 and the apps a current GCC. Both use the SH4 calling convention with a double-precision FPU
(`-m4 -ml`), and `app.so` carries a SysV hash table because the loader of the CIC knows no other.
`tests/host/test_app_abi.py` compares both compilers.

## Tests

`docker build -t cfw-app-test tests/app` prepares the image that `tools/run_host_tests.py` uses for the ABI and for the life of
an isolated app. [`app-demo`](../../examples/app-demo/app.c) shows every service and can crash or hang on purpose.
