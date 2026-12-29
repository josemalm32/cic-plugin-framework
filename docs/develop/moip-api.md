# MOIP diagnosis API

Query the car's ECUs from code running **inside the CIC**, through the head unit's own MOIP service on
`127.0.0.1:10200`. No HSFZ, no cable, no ENET gateway, no laptop. Header: [`include/cicfw/diag.h`](../../include/cicfw/diag.h).
Implementation: [`src/diag/moip.c`](../../src/diag/moip.c). Command-line tool: [`moipq`](#moipq-command-line-tool).

```mermaid
sequenceDiagram
    accTitle: MOIP diagnosis session
    accDescr: The client offers its version and reports ready. The server answers with its version, the registry and the network status. Once the registry is there and the network is on, the client registers the diagnosis model and waits two seconds. Then it sends a request and gets processing notices, a response or a MOST error.

    participant C as Client (your thread)
    participant S as MOIP server<br/>127.0.0.1:10200

    Note over C,S: cicfw_moip_open
    C->>S: version offer 1.2<br/>0008 06DB 0001 0002
    C->>S: DevDeviceRegReady<br/>0004 0109
    S-->>C: server version 1.x<br/>0008 06DB 0001 0002
    S-->>C: registry snapshot, lists 06/F7<br/>FB 02, FktID 0A01, op 0C
    S-->>C: network status 04 = on<br/>0004 0304
    Note over C: waits for both
    C->>S: REG_MODEL 06/F7<br/>0008 0100 0506 F7 00
    Note over C: waits 2 s, session open

    Note over C,S: cicfw_diag_query
    C->>S: request, KWP 1A 80 to ECU 12<br/>len 02DB 0000 06 F7 0050 00 00 | F7 12 1A 80
    opt still working, consumed silently
        S-->>C: processing<br/>... 06 F7 0050 0B 00
    end
    alt response
        S-->>C: OpType 0C with ECU, tester, positive reply<br/>... 06 F7 0050 0C 00 | 12 F7 5A 80 ...
    else MOST error (0F or 09)
        S-->>C: code and info<br/>... 06 F7 0050 0F 00 | 04 02
        Note over C: closes the session
    end
```

**Allowlist only.** Reads plus clear-all-DTC reach the wire; everything else is refused before the socket is
touched (see [Allowlist](#allowlist)).

## At a glance

| Topic | Value |
|---|---|
| Endpoint | TCP `127.0.0.1:10200` (`CICFW_MOIP_PORT`) |
| Identity on the bus | diagnosis model `06/<tester>`, default tester `F7` (`CICFW_DIAG_TESTER`) |
| Payload | raw KWP2000 or UDS, up to 128 bytes per request, 512 per reply |
| Threading | blocking I/O, **never on the HMI thread**; one session belongs to one thread |
| Time base | absolute `cicfw_clock_ms()` deadlines, `uint32` with wrap-around |
| Dependencies | libc and sockets only; builds on SH4, Linux and Windows |
| Export | static C source. Not yet exported in `runtime.so` or the SDK zip |

## Shared service

A MOIP session serves one client. When more than one app may ask, use the shared service: `cfwdiagd`, installed by CFW in
`/mnt/hbdebug/cicfw/`, owns the only session and apps talk to it on loopback. Header:
[`include/cicfw/diagc.h`](../../include/cicfw/diagc.h). Compile `src/diag/client.c` and `src/diag/moip.c` into the app and ask for
`min_framework=6`. An isolated app uses `cfw_car_query` instead.

```c
static const unsigned char coolant[] = {0x2c, 0x10, 0x00, 0x05};
CicFwDiagClient c;
CicFwDiagStep step = {coolant, sizeof coolant};
CicFwDiagReply r;
cicfw_diagc_init(&c);
if (cicfw_diagc_query(&c, 0x12, &step, 1, 2000, 1500, &r) == 0)
    use(r.bytes, r.size, r.age_ms);   /* at most 2 s old */
cicfw_diagc_close(&c);
```

| Topic | Behaviour |
|---|---|
| Start and end | the first client starts the process; it ends after 60 s without clients |
| Session | tester `FA` first, so it does not disturb apps with their own `F7` session; released after 15 s without requests |
| Queue | one request to the car at a time; in order of arrival among those of the same priority |
| Priority | requests of the screen go first. One with `client.background = 1` goes when the screen has been quiet for 50 ms, or once it has waited 300 ms. An equal request of the screen raises the one that waits |
| Pace | at least 10 ms between requests, and 100 ms between two in background |
| Isolated apps | `cfw_car_query` sets the priority: first while the app is on full screen or up to 30 s after a press on its BMW list or page, background otherwise |
| Equal requests | clients asking the same while it waits or runs get the same answer |
| Stored answers | returned when younger than `max_age_ms`; `cached` and `age_ms` tell it. `0` always asks the car |
| Failures | a timeout or a lost session is reported as such, never replaced by an old value. A silent ECU is not asked the same again for 2 s, unless a client of the screen asks with `max_age_ms = 0` |
| Missed reply or MOST error | the session stays open. Before the next request that ECU identifies itself, so a late reply is never taken for another value. After six requests in a row without an answer, over 5 s or more, the session is opened again |
| Connection | `cicfw_diagc_ready` opens it and gives a text for the log. A query opens it too |
| ECUs of the car | `cicfw_diagc_identify_all` sends `1A 80` to `EF` or `22 F1 50` to `DF` and returns every reply |
| Sequences | up to three steps run with nothing in between, e.g. clear a dynamic block, define it and read it. A refused clear does not end it |
| Dynamic blocks | `21 F0..FF` and `22 F2xx/F3xx` are read only for the client that defined the block last; any other gets NRC `31` without a request to the car |
| Never shared | tester present, clear, and a lone read of a dynamic block. A clear empties the stored answers |
| Allowlist | the same, checked by the client and again by the service |
| Clients | up to 12 connections |

Results: `0` positive, `1` negative (`nrc`), `2` the ECU did not answer, `-1` refused, cancelled or no service.
With `-1`, `nrc` is the reason and the bytes a text for the log:

| `nrc` | Meaning |
|---|---|
| `CICFW_DIAGC_NO_SERVICE` | refused, cancelled, or `cfwdiagd` cannot be reached |
| `CICFW_DIAGC_MOST` | MOST error; only this request failed |
| `CICFW_DIAGC_LOST` | the connection to the car ended during the request; the next one opens it again |
| `CICFW_DIAGC_OPEN` + 1, 2, 3 | no connection: failed, network off, registry not ready |

## Which control units answer

Measured on an E90 (2009, N57 engine, CIC HIGH).

| Tester | Target | Result |
|---|---|---|
| F4 | JBE `00`, CAS `40`, KOMBI `60` | `1A 80` positive in 49 / 82 / 162 ms; `22 F1 50` NRC `12`; two requests per session work |
| F4 | DDE `12`, EGS `18`, DSC `29` | 3 s timeout: PT-CAN is **not** reached with F4 |
| **F7**, **FA** | DDE `12` | `1A 80` positive in about 100 ms; `22 F1 50` NRC `12` (the DDE is KWP) |
| EF, EE, EC, DF | anything, even the JBE | no reply at all |

The registry of this car lists models `06/36, 62, 63, 92, A0, F2, F4, F7, FA`. The JBE forwards requests of
the diagnosis models F7 and FA to PT-CAN, so no gateway table or coding change is needed.

| ECU | Bus | Protocol |
|---|---|---|
| JBE `00`, CAS `40`, KOMBI `60` | K-CAN | KWP2000 (`1A 80` ok, `22 F1 50` NRC 12) |
| DDE `12` (D73N57B0) | PT-CAN | KWP2000; live values `2C 10 <id16>` answered `6C 10 <data>` |

## Quick start

```c
#include "cicfw/diag.h"

/* On a worker thread, never the HMI thread. */
int read_dde_identity(unsigned char ident[CICFW_DIAG_MAX], unsigned *len)
{
    CicFwMoip moip;
    CicFwDiagFrame reply;
    unsigned nrc = 0;
    static const unsigned char req[] = { 0x1A, 0x80 };      /* KWP read ECU identification */
    int rc;

    if (cicfw_moip_open(&moip, 0, cicfw_clock_ms() + 10000u))   /* tester F7, default port */
        return -1;
    rc = cicfw_diag_query(&moip, 0x12 /* DDE */, req, sizeof req, &reply, &nrc,
                          3000 /* response ms */, 5000 /* pending ms */);
    if (rc == 0) {                                        /* positive: 5A 80 ... */
        memcpy(ident, reply.bytes, reply.size);
        *len = reply.size;
    }
    cicfw_moip_close(&moip);
    return rc;
}
```

`cicfw_diag_query` opens the session by itself if it is closed, so for one-off reads you can skip
`cicfw_moip_open`: `memset(&moip, 0, sizeof moip); moip.sock = -1;` is enough (tester 0 selects the default `F7`). Keep the session open for repeated reads: the
first open costs about 2 s because of the registration settle.

## Types

```c
typedef struct { unsigned source, target, size; unsigned char bytes[CICFW_DIAG_MAX]; } CicFwDiagFrame;
```

`source` and `target` are bus addresses (ECU and tester); `bytes` hold the service payload only.

```c
typedef struct {
    long sock;            /* -1 when closed */
    unsigned tester;      /* model instance = tester address */
    int listed;           /* 06/<tester> was in the registry at open */
    int network;          /* -1 unknown, 0 off, 1 on */
    int snapshot;         /* full registry seen */
    int gateway;          /* 06/<tester> is present in the registry */
    int registered;       /* REG_MODEL sent */
    unsigned most_error;  /* last MOST error code, 0 = none */
    unsigned most_info;
    unsigned char models[32]; /* bitmap of the 06/xx instances in the registry */
    unsigned char rx[2048];
} CicFwMoip;
```

Treat the struct as opaque except for `network`, `listed`, `tester`, `most_error` and `most_info`, which are
useful for diagnostics. A session is about 2.1 KiB: keep it in static or heap storage on small stacks.

## Session functions

| Function | Purpose |
|---|---|
| `int cicfw_moip_open(m, port, deadline)` | Connect, handshake, register as `06/F7`, settle 2 s. `port` 0 means 10200 |
| `int cicfw_moip_open_as(m, port, tester, deadline)` | Same, with another tester instance (`1`..`FE`) |
| `int cicfw_moip_open_auto(m, port, route, each_ms, note, note_size)` | Find the tester that reaches the ECUs of this car and open it. See [automatic route](#automatic-route) |
| `int cicfw_moip_open_routes(m, port, prefer, routes, each_ms, note, note_size)` | The same, and `routes` tells what was found: `main` (the tester in use), `other` (reaches body ECUs but not the engine, or 0) and `engine` (whether `12` answered) |
| `int cicfw_moip_send(ctx, target, tester, req, size, deadline)` | Send one allowlisted request. `0` sent, `-1` refused or I/O. `tester` must equal the session's |
| `int cicfw_moip_receive(ctx, frame, deadline)` | Next diagnosis frame. `1` frame, `0` timeout, `-1` I/O, network off or MOST error (`most_error` set: only that request failed, the session is still usable) |
| `void cicfw_moip_close(ctx)` | Close the socket. Safe on an already closed session |
| `int cicfw_diag_query(m, target, req, size, reply, nrc, response_ms, pending_ms)` | Open if needed, send, wait for the reply of `target`, handle pending |
| `int cicfw_diag_collect(m, target, req, size, frames, max, response_ms, idle_ms)` | Send once and gather replies from any source (functional addressing) |
| `cicfw_u32 cicfw_clock_ms(void)` | Monotonic milliseconds used by every deadline |

`ctx` is a `CicFwMoip *`. `send`, `receive` and `close` have the exact shape of `N57TransportOps`, so an app
with its own UDS/KWP layer attaches a session with a three-line adapter (N57 Monitor does this through
`n57_session_attach`) and keeps its profile, job steps and decoding.

### Open results

| Code | Meaning |
|---|---|
| `0` | Open, registered, settle finished |
| `-1` | I/O or protocol error, bad tester, socket could not be created |
| `-2` | The CIC network is off (status `05` or `02`) before the deadline |
| `-3` | The registry never listed `06/<tester>` before the deadline (only for the default tester) |

Give open at least 8 to 10 s: network status and the registry snapshot arrive after the handshake, and the
2 s settle after `REG_MODEL` is included. Registering **before** status `04` made the socket drop on the first
transmit in the car, so `open` waits for it.

### Query results

`cicfw_diag_query` returns:

| Code | Meaning | Session |
|---|---|---|
| `0` | positive reply (`req[0] + 0x40`) in `reply` | stays open |
| `1` | negative reply `7F <service> <nrc>`, `*nrc` set | stays open |
| `2` | timeout | closed |
| `-1` | request refused, I/O error, MOST error or registration lost (see `most_error`) | closed |

A reply `7F <service> 78` (response pending) is not a result: the wait is extended by `pending_ms`
and the query continues. Frames from other ECUs or for other testers are skipped. At most 256 frames are
inspected per call.

`cicfw_diag_collect` stores positive and negative replies in arrival order and returns the number stored
(`0` means silence, `-1` refusal or fatal error). It stops when `max` frames are held, when `idle_ms` pass
without a new frame after the first, or when `response_ms` pass with none. Pending frames extend the wait
by 5 s but are not stored. Use it for functional requests (for example a broadcast target such as `0xDF`).

### Receive loop for custom protocols

```c
if (cicfw_moip_send(&moip, 0x12, moip.tester, req, n, cicfw_clock_ms() + 1000u)) goto fail;
for (;;) {
    int r = cicfw_moip_receive(&moip, &frame, cicfw_clock_ms() + 3000u);
    if (r <= 0) break;                        /* timeout or error */
    if (frame.source != 0x12) continue;       /* not our ECU */
    /* frame.bytes[0..size) is the reply */
    break;
}
```

`receive` consumes processing notifications silently and returns `-1` on a MOST error frame. After `-1` read
`moip.most_error` and `moip.most_info` (cleared by the next `send`). If `most_error` is set, only that request failed and the
session is still usable. Otherwise close and reopen.

## Allowlist

`cicfw_diag_allowed(req, size)` returns 1 when the request may be sent. Maximum 128 bytes.

| Service | Accepted form | Notes |
|---|---|---|
| `1A` | `1A xx` (2 bytes) | KWP read ECU identification (`1A 80`) |
| `21` | `21 xx` (2 bytes) | KWP read data by local id |
| `22` | `22` + one or more 2-byte DIDs | UDS read data by identifier |
| `17` | 1 to 3 bytes | KWP read status of DTC |
| `18` | 2 to 4 bytes | KWP read DTC by status (`18 02 FF FF`) |
| `19` | `19 01/02/04/06/0A ...` | UDS read DTC information |
| `3E` | `3E 00/80/01/02` | tester present |
| `2C 10` | `2C 10 <id16>` up to 16 ids | KWP DDE live values, answered `6C 10 <data>` |
| `2C F0` | `04` clears the block, then `{02 position size id16 01}` defines it | KWP dynamic block in ECU RAM, read with `21 F0` |
| `2C 01` / `2C 03` | on `F2xx` / `F3xx` only | UDS dynamic DID in ECU RAM: `03` clear (4 bytes), `01` define by DID (multiples of 4 after the header). Used by BMW `STATUS_BLOCK` jobs |

Everything else is refused, notably `10`, `11`, `27`, `2E`, `2F`, `30`, `31`, `34` to `37`, `3B` and `85`.

**Clear DTC.** `14 FF 00` and `14 FF FF` (KWP, 3 bytes) and `14 FF FF FF` (UDS, 4 bytes) are always accepted: clear all
groups. Specific groups (`14 12 34 56`) are refused. `cicfw_diag_clear_allowed()` tests that shape alone;
`cicfw_diag_allowed()` stays read-only. Clearing erases the ECU's fault memory and freeze frames, so read and
store the DTCs first.

## Tester instances

`cicfw_moip_open` registers as `06/F7`. Another instance can be chosen with `cicfw_moip_open_as` or
`moipq -t XX`. Only the default is reported by the registry check: for any other tester a missing registry
entry is still tried, and the result `-3` is reserved for the default.

| Tester | Reaches |
|---|---|
| F7, FA | K-CAN and PT-CAN (DDE, engine) |
| F4 | K-CAN only (JBE, CAS, KOMBI) |
| EF, EE, EC, DF | nothing seen |

### Automatic route

`cicfw_moip_open_auto` does not assume that the car offers `06/F7`. It opens `F7`, `FA`, `F4` and then every other
`06/E0`..`06/FE` instance of the registry, and sends read-only identification to `12`, `40` and `10`:

- When the registry offers only one of `F7` and `FA`, that one goes first.
- A tester is used at once when `12` (engine) answers; a negative reply counts.
- When only a body ECU answers, `F2` is tried next and the search goes on for the engine. The first tester that got a reply is
  used if no other one reaches it.
- `*route` receives the tester. Keep it and pass it again: later opens skip the search.
- With no reply at all the first tester that opened is used, `*route` stays `0` and the next call searches again.
- `note` receives one line with the registry instances and the result per tester, meant for the app log.

A search costs about 2.5 s per tester that answers and 5 s per silent one. `moipq -a` runs it from the command line.

Open question: concurrency with BMW's own users of `06/F7` and `06/FA`. Two clients on the same instance have
not been tested.

## Wire protocol

All frames start with a big-endian 16-bit total length (including the length field).

| Direction | Frame | Meaning |
|---|---|---|
| client to server | `0008 06DB 0001 0002` | version offer 1.2 |
| client to server | `0004 0109` | DevDeviceRegReady |
| server to client | `0008 06DB <major> <minor>` | server version; the major must be 1 |
| server to client | `0004 03xx` | network status: `04` on, `05` or `02` off |
| server to client | `len 02DB 0000 02 00 0A00/0A01 0C 00 ...` | registry (FB `02`, FktID `0A01` full snapshot, `0A00` change) listing `06/<tester>` |
| client to server | `0008 0100 0506 <tester> 00` | REG_MODEL: register diagnosis model `06/<tester>` |
| client to server | `len 02DB 0000 06 <tester> 0050 00 00 | <tester> <ecu> <service...>` | request: FktID `0050`, OpType `00` Start |
| server to client | `... 06 <tester> 0050 0C 00 | <ecu> <tester> <reply...>` | response, OpType `0C` (or `0D`) |
| server to client | `... 06 <tester> 0050 0B 00` or `0A` | processing: accepted, still working |
| server to client | `... 06 <tester> 0050 0F 00 | <code> <info>` | MOST error |
| server to client | `... 06 <tester> 0050 09 ... | <code> <info>` | MOST error (at offset 14) |

Request layout, byte by byte (the example is `1A 80` to ECU `12` from tester `F7`):

<p align="center"><img src="../images/moip-frame.svg" width="95%" alt="MOIP request frame layout"></p>

`cicfw_moip_build_request(out, cap, tester, target, req, size)` returns the frame length (14 + size) or `-1`
if `target == tester`, an address exceeds `FF` or the buffer is too small. `cicfw_moip_parse(buf, len, tester, ev)`
decodes one frame into a `CicFwMoipEvent` (`VERSION`, `STATUS`, `REGISTRY`, `DIAG`, `PROCESSING`, `ERROR`, or
`OTHER`). Both are pure and exported for tests and tools. `parse` returns `-1` for a frame whose length field
does not match.

### Session state machine

1. Connect (non-blocking, `deadline`), send the version offer and `DevDeviceRegReady`.
2. Read events until the registry snapshot is seen **and** network status is `04`. With the default tester the
   registry must also list `06/F7` (`listed`).
3. Send `REG_MODEL`; `registered = 1`.
4. Read events for 2 s (settle). A network drop in this window fails the open.
5. Exchange requests. While a session is open every incoming frame updates `network`, `gateway` and
   `most_error`; losing the network makes `receive` return `-1`. Losing the registry entry does not: the server also reports it
   when an earlier session of the same client goes away. Unusual registry notices are skipped and replies over 512 bytes truncated.

## `moipq` command-line tool

One MOIP session, several read-only queries to one ECU. Built by `python tools/run_host_tests.py` for the host
and usable from a USB test build on the CIC.

```text
moipq [-p port] [-a | -t tester-hex] <ecu-hex> <request-hex> [request-hex ...]
```

```text
$ moipq 00 1A80 22F150
MOIPQ tester=F7 open=0 ms=<open time> network=1 listed=1
MOIPQ ecu=00 req=1A80 result=0 ms=<round trip>
MOIPQ data=5A8000000930574005400DD057452011110C
MOIPQ ecu=00 req=22F150 result=1 ms=<round trip> nrc=12
MOIPQ data=7F2212
```

The `1A 80` data shown is the JBE answer captured in the car (18 bytes); times depend on the bus load, the first query after open being the slowest.

| Exit code | Meaning |
|---|---|
| 0 | positive |
| 1 | negative reply (NRC) |
| 2 | timeout |
| 3 | refused, bad hex or I/O |
| 4 | open or reopen failed |

The exit code is that of the last request. A refused request prints `refused` and never reaches the wire.

## Jobs from a PRG

The CIC does not interpret EDIABAS PRG files. A PRG-to-job table is generated on the PC with EdiabasLib and
shipped as data: see [Live Monitor](https://github.com/josemalm32/cic-live-monitor) (`tools/kwp_catalog.py` for KWP,
`tools/diag_catalog.py` for UDS) and its profile format.

## Limits and open points

- Static C only: not exported through `runtime.so` or `CFW-sdk.zip`. N57 Monitor ships its own copy of the transport.
- One request at a time per session; replies are matched by source ECU and tester.
- `7F xx 78` handling is capped per call by `pending_ms`; a stuck ECU ends as timeout (`2`).
- Not supported: two sessions on the same tester instance (use the [shared service](#shared-service)), ignition-off wake-up, long sessions.
- MOIP tester `F7` and `FA` are shared with BMW services; keep sessions short and close them when done.
