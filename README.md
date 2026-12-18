# tone3000_terrarium

**tone3000_terrarium** is [tcpoint](https://github.com/tcpoint)'s Terrarium
adaptation of the [TONE3000 × Daisy DIY Pedal](https://github.com/tone-3000/t3k-diy-pedal).
It runs [NAM A2-Lite](https://www.tone3000.com/blog/introducing-neural-amp-modeler-nam-architecture-2-a2)
captures on a Daisy Seed3 in a
[PedalPCB Terrarium PCB](https://www.pedalpcb.com/product/pcb351/), with
16 or 32 switch-selected presets, one NAM per preset, and an optional cabinet IR.
The GitHub repository is
[`tcpoint/tone3000_terrarium`](https://github.com/tcpoint/tone3000_terrarium).

The inherited `hardware/` files, images, and kit links below describe the
upstream pedal. The Terrarium wiring and controls are described in this
project's [Terrarium section](#terrarium-version). The local web app now edits
16- or 32-slot banks using files on your computer.

![TONE3000 DIY Pedal and PCB (render)](docs/images/hero.jpg)

- **Release video** with Death By Audio: [watch on YouTube](https://www.youtube.com/watch?v=Rrxt4IpQ4Ic)
- **Announcement:** [Introducing the TONE3000 × Daisy DIY Pedal Kit](https://www.tone3000.com/blog/tone3000-daisy-diy-pedal-kit)
- **Build guide:** [tone3000.com/guides/diy-pedal](https://www.tone3000.com/guides/diy-pedal)
- **Terrarium web editor:** [local setup and use](app/README.md)
- **Upstream companion app (four presets):** [tone3000.com/diy-pedal/app](https://www.tone3000.com/diy-pedal/app)
- **Daisy Seed3:** [daisy.audio/TONE3000](https://daisy.audio/TONE3000)
- **Parts kit:** [Tayda Electronics](https://www.taydaelectronics.com/tone3000-diy-guitar-pedal-kit.html)

Terrarium signal chain: input → noise gate → INPUT level → calibrated A2-Lite
NAM → optional cabinet IR → three-band EQ → OUTPUT level. Bypass is a clean
digital pass-through. See [Gain staging](#gain-staging).

## Terrarium version

The `terrarium.h` port uses the six Terrarium pots as INPUT,
OUTPUT, GATE (top row) and BASS, MID, TREBLE (bottom row), left to right.
The four toggle switches select bits 8, 4, 2, 1 (all off = position 1; all
on = position 16). Footswitch 1 bypasses the effect. Each preset runs **one
A2-Lite NAM** and optionally a cabinet IR. There are two firmware builds:

| Build | FS2 | LED 2 | Presets |
| --- | --- | --- | ---: |
| `make` → `build/t3k_pedal.bin` | Toggles the selected cab IR, which starts enabled | IR state; flashes on clipping | 16 |
| `make FS2_BANK=1` → `build/t3k_pedal_32.bin` | Toggles bit 16, selecting slots 1–16 or 17–32 | Upper bank selected; flashes on clipping | 32 |

LED 1 shows effect/bypass state. In both builds, LED 2 flashes when the input
or output approaches clipping (≥ 0.98 full scale). In the 32-slot build, a
loaded cab IR stays enabled. A 16-slot bank remains usable with either build;
FS2 cannot select an upper bank until a 32-slot bank is flashed.

The 16 captures used for the original pedal setup and their source ZIP members
are listed in [`tones/terrarium-16.json`](tones/terrarium-16.json). Downloaded
captures and the compiled preset bank are kept locally; they are not included
in this repository. The v2 bank format, `pack_models.py`, and this fork's web
app support both 16 and 32 entries. The hosted upstream app still builds four
and would replace a Terrarium bank.

| SW1–SW4 | Slot | Capture | Cab IR |
| --- | ---: | --- | --- |
| 0000 | 1 | Fender Super Reverb | Built in |
| 0001 | 2 | Marshall JCM800 V30 | Built in |
| 0010 | 3 | Matchless HC-30 EF86 | Built in |
| 0011 | 4 | Mesa Dual Rectifier OD808 | Built in |
| 0100 | 5 | Vox AC30 Top Boost | Built in |
| 0101 | 6 | Two-Rock SSS | Built in |
| 0110 | 7 | Soldano SLO-100 | Built in |
| 0111 | 8 | Diezel VH4 III | Built in |
| 1000 | 9 | Friedman Brit50 HG | Built in |
| 1001 | 10 | Friedman Brit50 Plexi | Built in |
| 1010 | 11 | 5150 Stealth Blue | Built in |
| 1011 | 12 | Peavey 5150 Mesa | Built in |
| 1100 | 13 | Randall Satan 50 | Built in |
| 1101 | 14 | ENGL Powerball II | Built in |
| 1110 | 15 | Friedman Smallbox BE | Orange V30 IR |
| 1111 | 16 | Marshall JTM50 | G12-65 IR |

To replace one slot from the command line, start with a local copy of the
bank image you last flashed. `swap_preset.py` copies the other slots
and writes a new bank. The source file is never overwritten. A `.nam` is converted to A2-Lite;
this uses the web app's converter with Node.js 22.6+ (or `nam2namb` if installed).
`.namb` is accepted directly. With no IR option, the replacement has no separate
IR. Use `--ir cab.wav` for a new cab or `--keep-ir` to retain that slot's cab.

```bash
python3 swap_preset.py current-bank.bin 3 "New amp" new-amp.nam \
  -o tones/my-16-presets.bin
python3 pack_models.py --list tones/my-16-presets.bin
python3 swap_preset.py current-bank.bin 15 "New head" head.nam \
  --keep-ir -o tones/my-head-bank.bin --flash --port /dev/ttyACM0
```

`--flash` writes the new bank at `0x90600000`; firmware is stored separately.
For later swaps, use the latest output bank as the input. The tool requires an
existing bank file because the pedal's serial command reports only
names and model IDs, not the complete NAM and IR data.
See the [Terrarium command line guide](docs/terrarium-cli.md) for setup,
single-slot swaps, full-bank builds, flashing, and verification.

Inference uses the A2-Lite Cortex-M7 engine from [tone-3000/embedded](https://github.com/tone-3000/embedded)
(a git submodule at `embedded/`, pinned to a release): dependency-free C with generated Thumb-2/FPv5 kernels for
the A2-Lite WaveNet architecture. The engine's output on the pedal is bit-for-bit identical to
NeuralAmpModelerCore's at float32 rounding level (max abs error 2.4e-7, ESR −135 dB on the engine's golden test).

## Repository layout

| Path | Contents |
| --- | --- |
| `t3k_pedal.cpp`, `t3k_pedal.h`, `eq3band.h`, `Makefile` | Firmware (libDaisy, `BOOT_QSPI` app) |
| `.github/workflows/` | CI: firmware build and release binaries |
| `libDaisy/` | Electrosmith libDaisy (submodule, pinned to a release) |
| `embedded/` | A2-Lite engine and `.namb` reader (submodule) |
| `daisyConvol/` | VZtec's partitioned convolver for cab IRs (submodule, pinned to v0.1.0) |
| `app/` | Terrarium bank editor with 16 or 32 slots and WebUSB flashing — see [`app/README.md`](app/README.md) |
| `swap_preset.py`, `pack_models.py`, `convert_ir.py`, `pydfu.py` | Command-line preset tools and flasher |
| `hardware/` | KiCad project, Gerbers, BOM, enclosure drill/print files, 3D models, renders — see [`hardware/README.md`](hardware/README.md) |
| `docs/images/` | Images used in this README |

## Upstream kit hardware

The `hardware/` directory has everything to build the pedal: the KiCad project and Gerbers, the bill of materials
with Tayda and Electrosmith links, the 1590XX enclosure drill template and faceplate artwork, 3D models of the pedal
and board, and the renders used in the build guide.

The parts come in two orders: the
[kit from Tayda Electronics](https://www.taydaelectronics.com/tone3000-diy-guitar-pedal-kit.html) (the PCB, the
drilled and printed enclosure, and every component) and a [Daisy Seed3](https://daisy.audio/TONE3000) from Daisy
Audio. To source parts yourself, the build guide's
[bill of materials](https://www.tone3000.com/guides/diy-pedal#bill-of-materials) links each one.

| | |
| --- | --- |
| [![Pedal](docs/images/pedal.jpg)](hardware/renders) | [![PCB](docs/images/pcb.jpg)](hardware/pcb) |

![Build animation](docs/images/build-animation.gif)

Off-board wiring is fourteen wires (jacks, DC, footswitch, rotary); pads are labelled on the silkscreen.

![Wiring](docs/images/wiring.jpg)

## Upstream kit controls

The table below describes the inherited TONE3000 kit hardware. For the
Terrarium's controls and switch order, see [Terrarium version](#terrarium-version).

| Control | Function |
| --- | --- |
| Footswitch | Toggles the effect. Bypass is a clean digital pass-through. |
| PWR LED | On when active, off when bypassed. Flashes when the input or output clips (≥ 0.98 full scale). |
| INPUT | Level into the model, 0 to 2× (fully up is +6 dB). Noon is unity. |
| GATE | Noise gate threshold, −80 to −30 dBFS. Fully counter-clockwise disables the gate. |
| OUTPUT | Output level, 0 to 1×. |
| LOW, MID, HIGH | Three-band EQ, same curves as the plugin: low ±20 dB, mid ±15 dB, high ±10 dB. Noon is flat. |
| Rotary selector | Selects preset 1 to 4. The LED at the selected position lights. |
| Input trimmer (RV7, internal) | Analog attenuator ahead of the converter. Fully up is unity (the calibrated position, see below); back it off for hot pickups or a boost in front. |
| USB-C | Companion app connection for presets and firmware. |

## Gain staging

The firmware gain-stages each preset the way the [TONE3000 plugin](https://www.tone3000.com/guides/tone3000-plugin)
does, except that the plugin's *Calibration* setting is a constant here: the whole analog path is known.
The two-NAM hand-off described below applies to the upstream mode; this
Terrarium version runs one NAM per preset.

**Input calibration.** The `+2.2 dBu` reference below comes from the upstream
kit hardware. The Terrarium's analog input level has not been measured against
that reference, so its absolute model drive may differ.
A capture with [calibration data](https://www.tone3000.com/guides/nam-calibration) stores
the level its creator hit the gear with (`input_level_dbu`: the dBu at the gear for 0 dBFS). The pedal's own
figure is **+2.2 dBu**: with RV7 fully up, the input jack feeds a unity buffer straight into the Daisy Seed3's
converter (TI TAC5242, single-ended, 1.0 Vrms full scale), so 0 dBFS = 1.0 Vrms = +2.2 dBu at the jack. Each NAM
block is fed with `2.2 − input_level_dbu` dB of gain, and a calibrated capture responds exactly as the real gear
did to the same guitar. Captures without the data pass at unity. INPUT still adds ±6 dB on top; noon is calibrated.

**Calibrated hand-off.** When block 1 drives a second capture and carries `output_level_dbu`, its output is
scaled by `output_level_dbu − 2.2` dB instead of being normalized, and block 2's input calibration then lands on
the true level of plugging device A into device B (a pedal capture pushes an amp capture as hard as the real pedal
did). Without the data, block 1 is loudness-normalized like a last block.

**Loudness normalize.** The last NAM block is always normalized: the capture's `loudness` metadata is brought to
−18 dB, clamped to ±12 dB (unity without data). Calibration governs drive and feel; normalization governs the
listening level, so overall volume doesn't swing with each capture.

**Cab IR.** The IR is scaled to unity in-band gain: its mean power response over 100 Hz–5 kHz (log-spaced) is
brought to 0 dB, so a cab leaves the loudness of the normalized NAM block essentially unchanged and NAM-only and
NAM → IR presets sit at the same level. This differs from the plugin's IR block on purpose: the plugin
unit-energy-normalizes and then pads cabs by a fixed −18 dB, which lands ~11 dB below unity (a unit-energy cab
kernel has ~+7 dB of in-band gain) and relies on its ±24 dB block and main Out knobs to make that up. The pedal's
OUTPUT only attenuates, so that convention would leave every IR preset ~10 dB under its neighbours. Folded into the
FIR coefficients at load.

Both converters (the app and `pack_models.py` / `nam2namb`) take a capture's metadata from the top level of the
`.nam` file, which is where TONE3000 writes loudness and the calibration levels (per-submodel metadata is
deprecated and ignored). A `make LOGGING=1` build prints every staging decision at preset load.

Upstream hardware headroom note: the TL072 input buffer runs from the original pedal's single +5 V rail and clips at roughly ±1 V peak
(≈ −1 dBu), about 3 dB below converter full scale. RV7 sits after the buffer, so it protects the converter, not
the buffer; a very hot signal (active pickups, a boost in front) can clip the analog stage before the PWR LED
flashes.

## Performance

Measured on the Daisy Seed3 at 480 MHz with a 48-frame block (1 ms deadline), whole audio callback including gate
and EQ, zero overruns:

| Preset | CPU |
| --- | --- |
| A2-Lite | ≈ 42 % |
| A2-Lite + cab IR (4096 taps) | ≈ 54 % |
| A2-Lite → A2-Lite | ≈ 83 % |

Engine code runs from zero-wait ITCM (copied from QSPI at boot), captures and engine instances live in DTCM, the
engine's ring buffers in AXI SRAM behind the D-cache. FPU flush-to-zero and default-NaN are enabled.

Cab IRs run on [daisyConvol](https://github.com/VZtec/daisyConvol) (MIT, git submodule), a zero-latency
non-uniform partitioned FFT convolver: 16-sample blocks (three per callback), partitions of 16 × 16 + 30 × 128
samples for a 4096-sample IR. Its engine and the CMSIS-DSP FFT also run from ITCM, its per-block state and FFT
tables live in DTCM, its stage-1 spectra and delay line (60 KB) in AXI SRAM.

## Building the firmware

Build this Terrarium firmware from this checkout. The upstream release binaries
target the upstream kit. To build from source you need a complete
`arm-none-eabi` toolchain — [DaisyToolchain](https://github.com/electro-smith/DaisyToolchain) or the
[Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) — plus `dfu-util` and
`python3` with `pyserial`.

Once the new repository is published, clone it with its submodules:

```bash
git clone --recurse-submodules https://github.com/tcpoint/tone3000_terrarium.git
cd tone3000_terrarium
make
```

libDaisy, the A2 engine and the IR convolver are git submodules pinned to releases (`libDaisy/` at v9.0.0, the
first release that knows the Daisy Seed3; `embedded/`; `daisyConvol/` at v0.1.0). The first `make` builds
libDaisy's static library, after which only the firmware rebuilds. If you cloned without `--recurse-submodules`,
run `git submodule update --init --recursive`. To build against a libDaisy checkout elsewhere, pass
`LIBDAISY_DIR=/path/to/libDaisy`. `make libdaisy` rebuilds the library, `make clean-all` cleans both.

To move a submodule to a newer release, check out the new tag inside it (`git -C libDaisy checkout vX.Y.Z &&
git -C libDaisy submodule update --init --recursive`), rebuild, and commit the submodule pointer.

`make LOGGING=1` adds a boot log, a one-shot cycle-count benchmark and a once-per-second status line over USB
serial at 115200 baud (the Daisy shows up as `/dev/cu.usbmodem*` on macOS, `/dev/ttyACM*` on Linux). Logging never
blocks: the pedal boots and runs whether or not a terminal is attached.

If `make` can't find the toolchain on `PATH`, pass `GCC_PATH=/path/to/toolchain/bin` (per invocation or exported).
A toolchain without newlib fails immediately with `fatal error: stdint.h: No such file or directory`; install one of
the two above.

## Flashing

The firmware is a `BOOT_QSPI` application, so the Daisy bootloader must be installed first.

The [upstream companion app](https://www.tone3000.com/diy-pedal/app) installs
upstream firmware, so use this project's build for the Terrarium.

**From source:**

1. Put the Daisy into DFU mode (hold **BOOT**, tap **RESET**, release **BOOT**) and run `make program-boot`.
2. Tap **RESET**. While the bootloader LED is breathing (tap **BOOT** once to make it wait indefinitely), run
   `make program-dfu`.

For the 32-slot build, run `make FS2_BANK=1` and
`make FS2_BANK=1 program-dfu` instead. The two builds produce separate
firmware files; switching modes does not change the preset bank.

Once the firmware is running, you don't need the buttons: `make program-dfu PORT=/dev/cu.usbmodemXXXX` sends a reset
command over USB serial and the pedal reboots into the bootloader by itself. The companion app and `pack_models.py
--port` use the same trigger.

## Loading presets

Presets live in a separate QSPI flash region at `0x90600000`, independent of the firmware: reflash the bank to
change tones, never the firmware.

For this Terrarium version, use the local [web app](app/README.md) to import a
16- or 32-slot bank, edit one slot, and download or flash the rebuilt image. Run it
with `cd app && npm ci && npm run dev`, then open `http://localhost:3001` in
Chrome or Edge. It accepts local `.nam`, `.namb`, and cab IR `.wav` files,
including those stored in ZIP archives. It also selects A2 captures and IRs
through the TONE3000 picker after you configure a publishable key. The hosted
upstream app still builds four presets. The [command line guide](docs/terrarium-cli.md)
covers `swap_preset.py` and `pack_models.py` as alternatives.

To browse TONE3000 from the editor, create a **publishable key** (`t3k_pub_…`)
in your TONE3000 account settings and enter it in the web UI. The key identifies
the editor during sign-in; you still sign in to select a tone. It is safe for
browser use, but **never enter a secret key** (`t3k_cs_…`). Local file and ZIP
imports need no key. See [web editor setup](app/README.md#choose-from-tone3000).

`pack_models.py` also supports the upstream pedal's four-preset and two-NAM
formats. Its general syntax is:

```bash
pip install pyusb pyserial
python3 pack_models.py --flash --port /dev/cu.usbmodemXXXX \
    "Plexi:plexi.nam@476289:greenback.wav@12345" \
    "TS > Plexi:ts808.nam:plexi.nam" \
    "Twin:twin.namb"
python3 pack_models.py --list model_bank.bin
python3 pack_models.py --dump --port /dev/cu.usbmodemXXXX   # what's on the pedal right now
```

For the Terrarium, supply 16 or 32 entries and use one NAM per entry; the
32-slot firmware can use either bank size, while the default firmware reaches
only the first 16 slots. The
three-entry command above only illustrates the packer's argument format.

Each argument is `NAME:NAM[:NAM2|IR]`; the second block is a capture (`.nam`/`.namb`) or an IR (`.wav`), told
apart by extension. A file may carry its TONE3000 model id as `path@ID`; the id is stored in the bank so the app's
**Sync from pedal** can find the tone again (without it the app leaves that block empty). `.nam`
files are converted with `nam2namb` from [nam-binary-loader](https://github.com/tone-3000/nam-binary-loader);
`--slim 0.0` selects the A2-Lite submodel of a slimmable `.nam`. IRs are resampled to 48 kHz, made minimum-phase,
truncated to 4096 taps (≈ 85 ms) with a Hann tail and peak normalized.

Only A2-Lite captures are accepted (1 layer array, channels 3, 23 layers, 1871 weights). Every A2 download on
TONE3000 contains A2-Lite, so any A2 capture in the library works; the firmware validates the `.namb` (CRC and
shape) before loading it. Each block is gain-staged from the capture's metadata, see [Gain staging](#gain-staging).

### Bank format (v2)

| Offset | Field |
| --- | --- |
| 0 | Header, 64 bytes: `u32 magic "NAMP"`, `u32 version = 2`, `u32 num_presets`, padding |
| 64 | `num_presets` × 64-byte entries: `char name[32]`, `u32 nam_offset, nam_size`, `u32 nam2_offset, nam2_size`, `u32 ir_offset, ir_num_samples`, `u32 nam_model_id, block2_model_id` |
| … | Blobs (`.namb` bytes, IR `float32[]`), 4-byte aligned; offsets are from bank start |

`nam_size = 0` is an empty preset (audio passes through); `nam2` and `ir` are mutually exclusive. The two model ids
are the TONE3000 model ids of block 1 and block 2 (NAM or IR), `0` when unknown; they are bookkeeping for the app
and the firmware never acts on them (they occupy what earlier v2 banks left reserved, so those banks still load and
simply report `0`). The firmware refuses banks of another version with `bank version N, firmware needs 2: reflash
the presets`.

### USB serial commands

The running firmware listens on its USB CDC port (115200 baud) for single-byte commands:

| Byte | Action |
| --- | --- |
| `D` | Blink twice and reset into the Daisy bootloader (DFU). Used by the app, `make program-dfu PORT=` and `pack_models.py --port`. |
| `B` | Print the bank directory between `T3K-BANK-BEGIN` / `T3K-BANK-END` lines: `version=2 presets=4 current=N`, then one `preset=N nam=0|1 nam_id=ID block2=nam|ir|none block2_id=ID name=...` line per preset. Used by the app's **Sync from pedal** and `pack_models.py --dump`. |

Both work in LOGGING and non-LOGGING builds.

## Troubleshooting

| Symptom | Cause | Fix |
| --- | --- | --- |
| `bank version 1, firmware needs 2` | Presets were flashed by an older app or `pack_models.py` | Reflash the presets with the current app / script |
| `namb: not a .namb file` | The bank entry is not a valid `.namb` | Regenerate the preset and reflash the bank |
| `namb: checksum mismatch` | Corrupt flash or a bad transfer | Reflash the bank |
| `namb: wrong model shape for this engine` | The capture is not A2-Lite | Use the A2-Lite submodel (`--slim 0.0`); the app only offers compatible models |
| `no preset bank at 0x90600000` / `preset is empty` | No presets loaded yet, or the rotary points at an empty slot | Load presets with the app or `pack_models.py`; check the rotary wiring |
| `libDaisy not found at libDaisy` / `fatal error: nam_a2lite.h: No such file` | Submodules not checked out | `git submodule update --init --recursive` |
| `make program-dfu` fails with "No DFU capable USB device" | Pedal not in bootloader mode | Tap RESET then BOOT while the LED breathes, or use `PORT=` |
| LED 2 blinks while playing | Input or output approaching clipping | Lower INPUT or OUTPUT; for a hot guitar signal, check the Terrarium's analog input level |

## About and upstream credit

**tone3000_terrarium** adapts the open-source
[TONE3000 × Daisy DIY Pedal](https://github.com/tone-3000/t3k-diy-pedal)
for the PedalPCB Terrarium. The original kit's firmware, companion app, circuit,
PCB and enclosure are a [TONE3000](https://www.tone3000.com) project. Its firmware grew out of work on
[running NAM on embedded hardware](https://www.tone3000.com/blog/running-nam-on-embedded-hardware) and the A2
architecture. [Daisy Audio](https://daisy.audio/TONE3000) makes the Daisy Seed3 and
[Tayda Electronics](https://www.taydaelectronics.com/tone3000-diy-guitar-pedal-kit.html) bundles the kit. The
[announcement](https://www.tone3000.com/blog/tone3000-daisy-diy-pedal-kit) has the full story, and the
[release video](https://www.youtube.com/watch?v=Rrxt4IpQ4Ic) with Death By Audio shows the pedal in action.

It's an open source community project you build yourself, not a TONE3000 product: TONE3000 doesn't sell, assemble
or warranty these pedals, and build support happens in the community (see
[Need Help](https://www.tone3000.com/guides/diy-pedal#need-help) in the guide):

- [TONE3000 Discord](https://discord.gg/wEV8uEWDnb): build questions; include photos of both sides of the board
- [Daisy forum](https://forum.electro-smith.com): Daisy Seed3, bootloader and USB questions
- [Upstream GitHub issues](https://github.com/tone-3000/t3k-diy-pedal/issues): original kit firmware, app and hardware
- [Tayda Electronics](https://www.taydaelectronics.com/tone3000-diy-guitar-pedal-kit.html): kit, parts and shipping
  questions

## License

MIT. See [LICENSE](LICENSE).
