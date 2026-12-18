# tone3000_terrarium preset tools

This guide covers the command line tools in
[`tcpoint/tone3000_terrarium`](https://github.com/tcpoint/tone3000_terrarium)
for both **single-NAM Terrarium firmware builds**. Each preset holds one
A2-Lite NAM capture and optionally a cabinet IR. The four toggle switches
select bits 8, 4, 2, 1 (SW1 is the high toggle bit). The default firmware uses
FS2 to toggle cab IR and selects slots 1–16. Build with `make FS2_BANK=1` to
use FS2 as bit 16 and select slots 1–32; cab IR then stays enabled.

The preset bank and firmware occupy separate flash regions. Changing a preset
flashes the bank at `0x90600000`; it does not change the firmware at
`0x90040000`. Firmware installation is covered in the
[main README](../README.md#flashing).

| Tool | Purpose |
| --- | --- |
| `swap_preset.py` | Replace one slot in an existing 16- or 32-slot bank image. |
| `pack_models.py` | Build a complete bank, list a bank file, read the pedal's directory, or flash a bank. |
| `convert_ir.py` | Prepare an IR as a separate WAV file; optional because the bank tools process WAVs automatically. |
| `app/scripts/nam-to-namb.mjs` | Convert a `.nam` to `.namb` with the web app's converter. |

Run the commands below from the repository root.

## Install

You need Python 3 and a USB-connected Daisy Seed3. Install Python dependencies
in a virtual environment:

```bash
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install pyserial pyusb numpy scipy
```

`pyserial` is used for the pedal's USB serial commands. `pyusb` and a system
libusb backend are used for DFU flashing. `numpy` enables minimum-phase IR
conversion; `scipy` improves resampling for IRs that are not 48 kHz. The last
two are optional if you only use `.namb` captures without a separate IR.

To swap a `.nam` file directly, install Node.js 22.6 or newer. The tool uses the
web app's converter. If Node.js is unavailable, install the `nam2namb`
executable from [nam-binary-loader](https://github.com/tone-3000/nam-binary-loader)
and put it on `PATH`. Preconverted `.namb` files need neither converter.
`pack_models.py` requires `nam2namb` when its inputs are `.nam`; it can build
from `.namb` files without it.

Check the setup:

```bash
python3 swap_preset.py --help
python3 pack_models.py --help
```

The tools take extracted `.nam`, `.namb`, and `.wav` files, not ZIP archives.
You can inspect a downloaded archive with `unzip -l "tones/model.zip"` and
extract it with `unzip "tones/model.zip" -d /tmp/model`.
File names such as `new-amp.nam` in the examples below are placeholders for
your extracted files.

## Replace one preset

Start with a local copy of the bank image that is **currently on the
pedal**. This public repository does not include a preset bank or downloaded
captures. Build a complete bank first (see [Build a whole bank](#build-a-whole-bank-or-prepare-a-wav))
if you do not already have one. The slot number is 1–16 or 1–32, depending on
the bank; the name is shown by `pack_models.py --list` and in the pedal's serial
directory.

```bash
python3 swap_preset.py current-bank.bin 3 "New amp" \
  "/path/to/new-amp.nam" -o tones/my-bank-v1.bin
python3 pack_models.py --list tones/my-bank-v1.bin
```

The tool checks the source bank and the new A2-Lite capture, then copies the
other slots into the output. It refuses to overwrite the source or an
existing output file. The source bank must contain 16 or 32 slots. Use
`--slim 0.0` (the default) to select the A2-Lite submodel of a slimmable
`.nam`. A2-Full captures are rejected by this firmware.

The replacement's IR behavior is explicit:

```bash
# A NAM with a built-in cab, or a capture that needs no separate IR:
python3 swap_preset.py tones/my-bank-v1.bin 4 "Full rig" full-rig.nam \
  -o tones/my-bank-v2.bin

# A head capture with a new cab IR:
python3 swap_preset.py tones/my-bank-v2.bin 15 "New head" head.nam \
  --ir cab.wav -o tones/my-bank-v3.bin

# Change the NAM in slot 16 and retain that slot's existing cab IR:
python3 swap_preset.py tones/my-bank-v3.bin 16 "Other head" other-head.nam \
  --keep-ir -o tones/my-bank-v4.bin
```

With neither `--ir` nor `--keep-ir`, the old separate IR in the selected slot
is removed. `--ir` accepts PCM 16/24/32-bit or float 32-bit WAV; channel 0 is
used if the file has multiple channels. The tool resamples to 48 kHz, makes a
minimum-phase version when `numpy` is installed, and limits it to 4096 taps.
The `--model-id` and `--ir-model-id` options store optional TONE3000 IDs for
the app's bookkeeping; use them only when you know the IDs.

**Use the newest output bank as the input to the next swap.** Keep that file
after flashing. The pedal can report names and IDs over serial, but it cannot
send the complete NAM and IR data back through `--dump`.

## Flash the updated bank

With the pedal running and connected by USB, find its serial port. On Linux it
is usually `/dev/ttyACM0`; on macOS use `/dev/cu.usbmodem...`.

```bash
python3 pack_models.py --dump --port /dev/ttyACM0
```

To create **and flash** a swap in one command, add `--flash --port`:

```bash
python3 swap_preset.py tones/my-bank-v4.bin 2 "Another amp" another-amp.nam \
  -o tones/my-bank-v5.bin --flash --port /dev/ttyACM0
```

The running firmware receives a `D` command on the serial port and restarts
into Daisy DFU mode. The tool then writes the entire updated bank. The other
presets retain their data; the firmware stays in place. If the Seed is
already in Daisy DFU mode, omit `--port` and use `--flash`. The bank tools use
`pydfu.py` and PyUSB for this step; `dfu-util` is not required for preset
flashing.

After the pedal reboots, check the directory:

```bash
python3 pack_models.py --dump --port /dev/ttyACM0
```

It should begin with `version=2 presets=16` or `version=2 presets=32` and show
the new name in the selected slot. `--dump` checks the directory, not the audio.
Try the new preset on the pedal to check its sound and level.

## Build a whole bank or prepare a WAV

Use `pack_models.py` when you want to choose every slot. Pass **16 or 32 entries
in switch order**. Each entry is `NAME:NAM[:IR]`; the optional third file should
be a `.wav` cabinet IR for this firmware. The upstream packer also accepts a
second NAM, but the Terrarium single-NAM firmware does not run it. A shorter
bank would leave the remaining switch positions without their intended
presets. The 32-slot firmware also runs a 16-slot bank in its lower bank; FS2
has no upper bank to select until a 32-slot bank is flashed.

For example, prepare a shell array with one entry for each slot, then build
and list it:

```bash
presets=(
  "Slot 1:model01.namb"
  "Slot 2:model02.namb"
  "Slot 3:model03.namb"
  "Slot 4:model04.namb"
  "Slot 5:model05.namb"
  "Slot 6:model06.namb"
  "Slot 7:model07.namb"
  "Slot 8:model08.namb"
  "Slot 9:model09.namb"
  "Slot 10:model10.namb"
  "Slot 11:model11.namb"
  "Slot 12:model12.namb"
  "Slot 13:model13.namb"
  "Slot 14:model14.namb"
  "Slot 15:head.namb:cab.wav"
  "Slot 16:model16.namb"
)
python3 pack_models.py -o tones/new-16-bank.bin "${presets[@]}"
python3 pack_models.py --list tones/new-16-bank.bin
```

Replace the example file paths with your own. You can flash while building by
adding `--flash --port /dev/ttyACM0` to the `pack_models.py` command; it uses
all entries in the array. For a 32-slot bank, add entries 17–32. If you already
built the image and only need to flash that file, install `dfu-util`, put the
Seed in Daisy DFU mode, and run:

```bash
dfu-util -a 0 -s 0x90600000:leave -D tones/new-16-bank.bin -d ,0483:df11
```

For a full build from `.nam` files without `nam2namb`, convert each capture
using Node.js, then pass the `.namb` files to `pack_models.py`:

```bash
node --experimental-strip-types app/scripts/nam-to-namb.mjs amp.nam > amp.namb
```

`convert_ir.py` is useful when you want to inspect or reuse a prepared IR. The
bank tools already run the same kind of IR preparation when given a WAV:

```bash
python3 convert_ir.py cab.wav prepared-cab.wav
python3 convert_ir.py --help
```

## Common problems

| Message or symptom | What to check |
| --- | --- |
| `source bank has N slots; expected 16 or 32` | Start from the 16- or 32-slot bank image you last flashed. The stock web app makes four-slot banks. |
| `this firmware requires an A2-Lite capture` | Use the A2-Lite submodel; `.nam` conversion defaults to slim factor 0. |
| `.nam conversion failed` | Install Node.js 22.6+ or `nam2namb`, or supply a `.namb` file. |
| `output file already exists` | Choose a new `-o` filename. This protects earlier bank versions. |
| `DFU device not found` | Check the USB cable and that the pedal entered Daisy DFU mode. Try `--port` while it is running. |
| USB permission error | Check access to the serial port and the DFU device. Linux may need `dialout` group membership and a udev rule for `0483:df11`. |

The [Terrarium section of the main README](../README.md#terrarium-version)
lists the original 16 presets and their switch positions.
