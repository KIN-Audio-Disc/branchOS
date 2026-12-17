# kin-wireless

**kin-wireless holds the two engines that manage KIN's invisible connections.** One
deals with Bluetooth LE connections and messages; the other deals with distance
estimates from an LE-UWB chip. Both are host-neutral C: they can be tested on a laptop
long before a radio is involved.

It is for engineers who want connection logic they can reason about, and for anyone
curious about how a small device keeps a link alive without allocating memory or reading
a clock.

## What you can do with it

- **Understand BLE connections.** [minible](minible/README.md) owns connection
  lifecycle, HCI event normalisation, the ATT/GATT numeric path, bond-event projection
  and recovery *detectors*. A disconnect clears the slot, arms advertising restart, and
  the next connect reuses it — the case behind the old Apollo510D Lite second-connection
  failure has a named test.
- **Work with ranging state.** [miniuwb](miniuwb/README.md) frames commands and walks
  `UNINIT → IDLE → ANCHOR/TAG → SHUTDOWN`, with bounded sessions, a peer table and an
  event ring. Its `distance_q16_mm` is an arithmetic projection from caller-supplied
  ticks (default scale 262144), not a measured distance or a PHY-accuracy claim.
- **Keep callers in control.** Both engines take caller-owned storage; they never
  allocate, read time, retain pointers or perform I/O. The caller supplies `now_ms` and
  performs any returned action.
- **Check the byte-level contract.** Each engine has `abi/abi.json` as its single
  authority; generated headers and golden fixtures are written only by
  `tools/gen_abi.py` and `tools/gen_golden.py`, whose `--check` modes fail on drift
  ([minible](minible/README.md), [miniuwb](miniuwb/README.md)).

## How it fits the KIN family

[branchOS](../branchOS) links these engines into the device image and owns the radio,
HAL and persistence around them. [leafOS](../leafOS) is the UI core they serve;
[kin-system](../kin-system) logs their state. Input is in [kin-motion](../kin-motion),
display and sound in [kin-graphics](../kin-graphics) and [kin-audio](../kin-audio).

## Quick start

Requires CMake 3.24 or newer, Ninja and Python 3. From the repository root:

```sh
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-tests --output-on-failure --no-tests=error
```

The authority checks can also be run directly:

```sh
python3 minible/tools/gen_abi.py --check
python3 miniuwb/tools/gen_golden.py --check
```

## Proof

The three root commands are the gate in
[.github/workflows/gates.yml](.github/workflows/gates.yml):
[CMakeLists.txt](CMakeLists.txt) configures and builds both engines in their own roots,
then runs each suite through the root test preset. Those suites include the
`abi-authority` and `golden-authority` rows, so a hand-edited generated header or golden
is a gate failure. The gate proves host-side logic only — no radio driver, antenna or
live device is exercised here.

## Repository map

- `minible/abi/abi.json` — the single authority for enums, limits, struct widths and
  golden bytes; `minible/abi/generated/` is written from it and never hand-edited.
- `minible/src/` — lifecycle, HCI, ATT, bond and recovery modules; `minible/tests/`
  holds the CTest suite and generated fixtures.
- `miniuwb/abi/abi.json` — schema 1, version 0.1.0, additive-only enums, framing
  and six named golden regressions.
- `miniuwb/src/` — ABI names, lifecycle, framing, range convergence and recovery.

Hand-editing a generated header or golden is a gate failure, not a shortcut: the
`--check` rows re-derive them from the JSON authority.

## Provenance and version authority

Migrated from `kin-engines` at commit `34a44cdd51ae10f39dd3c4fbb1e5a448641e6a25`
(`34a44cdd`); the split decision is recorded in
`KIN-AGENTS/docs/ADR/0003-family-repos.md`. ABI numbers, limits and struct widths come
from each engine's `abi/abi.json`, never from prose; consumer pins are updated
separately.

## Licence

AGPL-3.0 for original code — see [LICENSE](LICENSE) and [NOTICE](NOTICE). Third-party
components, if any, keep their own terms.
