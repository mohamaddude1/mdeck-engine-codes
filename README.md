<!-- SPDX-License-Identifier: MPL-2.0 -->
# MDeck Engine Codes

Version **0.6.1**. One native NBTFoundry SDK app that scans and clears
fault codes on all **36 ECUs** of a 2019 BMW M5 F90 pre-LCI
(NBTevo_W20204I, 1440x540), in batches of 12 (12+12+12). Twin DME
0x12 (right) / 0x13 (left) are always separate, KAFAS is 0x5D, BDC
0x40, FLM 0x43/0x44. Powertrains with only one DME are handled by
the DME MODE setting (below). The exact registry is `src/ecus.hpp`, generated
by `tools/gen_ecus.py` and checked by `tools/check_registry.py`.

**Status: car proof pending for this community build.** The scan/clear
logic, simulator renders and host tests are exercised on the desktop;
the direct-HSFZ route in particular has not yet been proven from the
head unit in the car (see the ENET note below). Nothing here claims
otherwise.

## Screenshots

Simulator renders (1440x540):

| ![Home](screenshots/01-home.png) | ![Scanning](screenshots/02-scanning.png) |
|---|---|
| *Home — scan and clear entry points* | *Scanning — live progress across all ECUs* |
| ![ECU list](screenshots/03-ecu-list.png) | ![Options](screenshots/14-options.png) |
| *ECU list — per-ECU fault state* | *Options — batch size, units and DME mode* |

## What it does

1. **Scan all 36 ECUs** — UDS `19 02 0C` per ECU on a worker thread,
   live progress, cancel between ECUs. Every ECU is asked every scan;
   silence is "No answer", never "absent" — with one exception, the
   DME2 rule under DME MODE below.
2. **ECU list / detail** — state per ECU, stored codes with status
   byte, F187 part number on the detail screen.
3. **DTC breakdown** — tap a code: hex breakdown, status pill
   (ACTIVE-MIL / SHADOW / HISTORIC / STORED), title, ranked causes,
   drivability note, freeze-frame via UDS `19 04` (a refusal is shown,
   never faked). Sessions auto-save to app data (`dtc_store.json`);
   Saved Logs shows them.
4. **Clear this ECU / batch / all faulted** — confirm dialog first
   (Cancel is the default focus), parked gate (below), then a
   **mandatory re-read** after every clear attempt, whatever it
   returned. Results are classified Cleared (verified) / Still
   faulted / No answer after clear (unknown); the summary shows all
   counts.
5. **Options** — batch size 6/9/12/18/36 (default 12), auto-save,
   freeze-frame on/off, metric/imperial units, and **DME MODE**
   Auto/Twin/Single (default Auto). Persisted to `settings.json`
   and mirrored as manager live-settings (`dme_mode`).

## Single/twin DME (DME MODE)

Some powertrains have one DME (0x12) and no DME2 (0x13); scanning
them as a twin reports a permanent DME2 "No answer". DME MODE
(Options, or the `dme_mode` live-setting) adapts:

- **Auto** (default): DME2 is probed like every ECU. It is marked
  **NOT FITTED - SINGLE DME** only when all of these hold in one
  scan: DME1 (0x12) already answered with a successful codes read,
  DME2 then stays silent (timeout/no-route) on **3 consecutive
  probes**, and a confirmation re-read of DME1 still answers (so the
  route is proven alive; DME1's stored result is not overwritten).
  A not-fitted DME2 is excluded from fault and no-answer counts and
  from clear-all/batch/per-ECU clear, and the single-DME state is
  shown on Home, the ECU list/detail, the scan toast and saved
  snapshots (`dme_layout`). If **both** DMEs are silent, or DME1
  stops answering, the route is unproven: DME2 stays "No answer",
  never single. Any DME2 answer (codes or an NRC) means twin.
  Cost on a single-DME car: two extra DME2 probe timeouts plus the
  DME1 confirmation read per scan that reaches DME2.
- **Twin**: DME2 is expected. One probe; silence stays "No answer"
  and counts as before.
- **Single**: DME2 is marked not fitted immediately and never
  probed (no timeout paid). Switching back to Auto/Twin forgets
  the verdict and the next scan probes DME2 again.

## No fault catalogue is bundled

This repository contains **no manufacturer fault-title catalogue** —
no catalogue data, asset or database, and none is packaged. Fault
titles come from, in order:

- a small verified known-code table in `src/dtc.hpp` (e.g.
  120308/P0299, 11A002 per BMW SI B12 06 16), plus CC0-1.0 generic
  OBD causes for exactly the four OBD codes that table maps
  (P0299/P0300/P0087/U0100, from OBDex; see the licence note in
  `src/dtc.hpp` — those entries stay CC0, the rest is MPL-2.0);
- an optional **user-supplied** `dtc-catalog.tsv` you place in the app
  assets or data directory yourself, one fault per line:
  `[ECU:]CODE<TAB>title<TAB>causes`, `#` comments allowed, at most 256
  entries. You supply your own data and are responsible for your
  rights to it; `dtc-catalog.*` is gitignored so it cannot be
  committed by accident. Startup logs `catalog=N` (0 = none supplied,
  the shipped default);
- otherwise a generic subsystem/failure byte decode, labelled as
  generic guidance, never a diagnosis.

## Why direct HSFZ, and the risk that comes with it

The signed bridge diag policy is capped by NBT Manager at **12 rules
and 160 characters**, and a signed policy **cannot rotate**: the ECU
set is fixed at packaging time. At `codes+clear` per ECU that covers
at most 12 ECUs, so a bridge-only app either needs several split
packages (the legacy `release/split/` args, 8 ECUs each at
`read+codes+clear`) or cannot reach all 36 ECUs in one app at all.

This app therefore talks **directly to the central gateway over HSFZ**
(TCP 6801) as tester **0xF4** (`src/hsfz_transport.hpp`): UDP 6811
ident discovery, then fallback hosts `gateway-ip.txt`,
192.168.16.105, 169.254.16.117, 169.254.21.3, tester-present
validation, alive-check replies, NRC 0x78 pending handling and bounded
timeouts. That is, plainly, a **network route around the bridge diag
policy cap**, and it should be reviewed as such:

- The app can address any ECU the gateway routes to, not only the 12
  in its signed policy. The signed policy in `release/package.args`
  (bridge 1.20; `show,controller` uses; `diag,touch,car-data,status,
  live-settings` optional; 12 fallback rules) does not constrain the
  HSFZ route.
- What constrains it instead is the app itself: it sends only
  read/codes/clear UDS services (`19 02`, `19 04`, `14 FF FF FF`,
  `22 F187`, tester-present). No coding, routines, control or writes.
  `tools/check_registry.py` fails if runner/control/write/routine/
  drive capabilities appear in the package args.
- Clearing requires the confirm dialog **and** the car-data parked
  gate: known speed > 0 or gear other than P/N blocks the clear
  before a byte is sent (unknown speed/gear never blocks alone), and
  every clear is verified by the mandatory re-read.
- If maintainers judge the direct-HSFZ route unacceptable, the
  fallback is already in the same package: when no gateway answers,
  the app uses bridge diag for the signed 12-ECU subset only
  (01 10 21 22 codes-only; 12 13 18 19 29 40 5D 63 codes+clear) and
  labels it "Bridge fallback: 12 ECUs only". A bridge-only variant is
  a packaging decision, not a rewrite.

**Honest ENET requirement, unproven until the car:** on G-series the
gateway Ethernet is off while the OBD port is empty, and the in-car
side has refused TCP 6801 in other testing, so direct HSFZ from the
head unit may need an ENET cable/adapter plugged into OBD to wake the
gateway switch. If it still does not answer, the labelled 12-ECU
bridge fallback is what runs.

## Build / test / simulator

Clone the NBTFoundry SDK beside this repo as `../sdk` (pinned commit
in `release/sdk.ref`: `0ea6d572efcde40a8f32a22d41b224fd50cd980b`), or
override `NBT_SDK_DIR`. The NBT toolchain (1.3.0) defaults to the
SDK's install location (`make toolchain` in the SDK); override
`NBT_TOOLCHAIN` to use an existing checkout.

```sh
make test        # host tests + registry/policy exactness + part tests
make sim         # simulator screenshot renders -> screenshots/*.png
make host        # interactive desktop simulator: ./build/clear-codes-host --sim
make qnx         # build/mdeck-clear-codes-qnx (QNX 6.5 ARMv7 payload)
make qnx-split   # legacy split part binaries (see release/split/)
make check       # test + qnx + kdMain/static-init checks
make package-staging   # unsigned payload set + SHA256SUMS (not installable)
make package MANAGER_DIR=../manager APP_KEY=/path/to/your-key.pem SEQ=1
                 # signed build/mdeck-engine-codes-0.6.0-seq1.nbt
```

Overrides work the same way, e.g.
`make qnx NBT_SDK_DIR=/path/to/sdk NBT_TOOLCHAIN=/path/to/nbt-toolchain-1.3.0`.
Signing inputs have no defaults: `MANAGER_DIR`, `APP_KEY` (your own
key) and `SEQ` are all required for `make package`. The payload is
`build/mdeck-clear-codes-qnx`; the app id is `mdeck-engine-codes`.

The car build never fakes diagnostics: the mock car is compiled only
into the desktop host/simulator builds, and mock freeze-frame values
are labelled MOCK. Health check (`NBT_LAUNCH=check`) exits 0 without
window/diag.

## Licence

MPL-2.0 (see `LICENSE`), except the four CC0-1.0 generic OBD entries
noted above. The icon and header badge are original MDeck artwork
(`release/ICON-LICENSE.md`); no BMW or NBTFoundry logos or trademarks
are used. BMW, M5 and F90 are used descriptively to name the target
car only.

## v0.6.1 HSFZ wake / all-36 scan reliability

From a car log where discovery was silent, no gateway candidate
answered TCP, and the scan silently covered only the bridge 12
(one failed attempt also blacked HSFZ out for 30 s): scans now run
HSFZ wake rounds (discovery bursts, known gateway IPs incl. in-car
160.48.199.16, tester F4/F5/F1 rotation), gateway error frames are
per-ECU no-answer/busy instead of poisoning the scan into the
fallback, silent/busy ECUs get a "Retrying" second pass, and the
UI honestly reports the validated gateway or "Bridge only 12/36 -
plug ENET into OBD" with an `X/36 answered ... INCOMPLETE` scan
toast. Clear safety unchanged; no catalogue bundled. See
`release/notes/0.6.1.md`.
