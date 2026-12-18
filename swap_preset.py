#!/usr/bin/env python3
"""Replace one slot in an existing 16- or 32-preset Terrarium bank.

The source bank is read from a file; the other slots, including their
converted NAM and IR data, are copied into a new bank. Nothing is sent to the
pedal unless --flash is given.

Example:
  python3 swap_preset.py old.bin 3 "New amp" new.namb -o updated.bin
  python3 swap_preset.py old.bin 15 "New head" head.namb --keep-ir -o updated.bin --flash --port /dev/ttyACM0
"""

import argparse
import math
import os
import shutil
import struct
import subprocess
import sys
import zlib

import pack_models


BANK_LIMIT = 0x1C0000  # QSPI bank region, from 0x90600000 to 0x907BFFFF
MAX_PRESETS = 32


def read_new_model(path, slim):
    if not path.lower().endswith('.nam'):
        return pack_models.read_model(path, slim)

    # The app's converter is bundled here, so a C++ nam2namb installation is
    # unnecessary on hosts with a recent Node.js that can strip TS types.
    node = shutil.which('node')
    if node:
        script = os.path.join(os.path.dirname(__file__), 'app', 'scripts', 'nam-to-namb.mjs')
        proc = subprocess.run([node, '--experimental-strip-types', script, path, str(slim)],
                              capture_output=True)
        if proc.returncode == 0:
            return proc.stdout
        node_error = proc.stderr.decode('utf-8', errors='replace').strip()
    else:
        node_error = 'Node.js is not installed'

    # Older Node versions cannot import the app's TypeScript directly; use the
    # original packer converter if one is available.
    try:
        pack_models.find_nam2namb()
    except SystemExit:
        raise ValueError(f'.nam conversion failed: {node_error}; install Node.js 22.6+ or nam2namb')
    return pack_models.nam_to_namb(path, slim)


def validate_namb(data, label):
    """Check the same A2-Lite shape and CRC that the firmware requires."""
    if len(data) < 102 or struct.unpack_from('<I', data)[0] != pack_models.NAMB_MAGIC:
        raise ValueError(f'{label}: not a .namb file')
    version, = struct.unpack_from('<H', data, 4)
    total, weights_offset, count = struct.unpack_from('<III', data, 8)
    stored_crc, = struct.unpack_from('<I', data, 24)
    if version != 1 or total != len(data) or weights_offset % 4:
        raise ValueError(f'{label}: invalid .namb header')
    if weights_offset > total or count > (total - weights_offset) // 4:
        raise ValueError(f'{label}: .namb weights extend past the file')
    crc = zlib.crc32(data[:24] + data[28:])
    if crc != stored_crc:
        raise ValueError(f'{label}: .namb CRC mismatch')
    if data[80] != 3 or data[84] != 1 or data[86] != 1 or data[87] != 0:
        raise ValueError(f'{label}: unsupported NAM architecture')
    channels, bottleneck, head_kernel = struct.unpack_from('<HHH', data, 94)
    if (count, channels, bottleneck, head_kernel, data[101]) != (1871, 3, 3, 16, 23):
        raise ValueError(f'{label}: this firmware requires an A2-Lite capture')
    sample_rate, = struct.unpack_from('<d', data, 36)
    if sample_rate != 48000:
        raise ValueError(f'{label}: expected a 48 kHz capture')


def read_bank(path):
    raw = open(path, 'rb').read()
    if len(raw) < pack_models.HEADER_SIZE or len(raw) > BANK_LIMIT:
        raise ValueError('source bank has an invalid size')
    magic, version, count = struct.unpack_from('<III', raw)
    if magic != pack_models.BANK_MAGIC or version != pack_models.BANK_VERSION:
        raise ValueError('source file is not a version 2 preset bank')
    if count not in (16, MAX_PRESETS):
        raise ValueError(f'source bank has {count} slots; expected 16 or {MAX_PRESETS}')
    data_start = pack_models.HEADER_SIZE + count * pack_models.ENTRY_SIZE
    if len(raw) < data_start:
        raise ValueError('source bank has a truncated directory')

    def blob(offset, size, label):
        if offset == size == 0:
            return None
        if not offset or not size or offset % 4 or offset < data_start or size > len(raw) - offset:
            raise ValueError(f'{label}: invalid bank offset or size')
        return raw[offset:offset + size]

    presets = []
    for i in range(count):
        base = pack_models.HEADER_SIZE + i * pack_models.ENTRY_SIZE
        name_bytes = raw[base:base + 32].split(b'\0', 1)[0]
        name = name_bytes.decode('ascii', errors='replace')
        off1, size1, off2, size2, off_ir, taps, id1, id2 = struct.unpack_from('<8I', raw, base + 32)
        nam = blob(off1, size1, f'slot {i + 1} NAM')
        nam2 = blob(off2, size2, f'slot {i + 1} NAM 2')
        if nam2:
            raise ValueError(f'slot {i + 1} contains a second NAM; this tool targets the single-NAM firmware')
        if taps > pack_models.MAX_IR_TAPS:
            raise ValueError(f'slot {i + 1}: IR exceeds {pack_models.MAX_IR_TAPS} taps')
        ir = blob(off_ir, taps * 4, f'slot {i + 1} IR')
        if nam:
            validate_namb(nam, f'slot {i + 1}')
        if ir and not all(math.isfinite(x) for (x,) in struct.iter_unpack('<f', ir)):
            raise ValueError(f'slot {i + 1}: IR has a non-finite sample')
        presets.append((name, nam or b'', None, ir, id1, id2))
    return presets


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('bank', help='existing 16- or 32-preset bank image')
    parser.add_argument('slot', type=int, help='slot to replace (1 to bank size)')
    parser.add_argument('name', help='display name for the new preset')
    parser.add_argument('nam', help='A2-Lite .nam or .namb file')
    parser.add_argument('-o', '--output', required=True, help='new bank image; source is never overwritten')
    ir = parser.add_mutually_exclusive_group()
    ir.add_argument('--ir', help='new cabinet IR WAV file')
    ir.add_argument('--keep-ir', action='store_true', help='reuse the IR already in this slot')
    parser.add_argument('--slim', type=float, default=0.0, help='slim factor for .nam conversion (default: 0)')
    parser.add_argument('--model-id', type=int, default=0, help='TONE3000 ID of the new NAM, if known')
    parser.add_argument('--ir-model-id', type=int, default=0, help='TONE3000 ID of the new IR, if known')
    parser.add_argument('--flash', action='store_true', help='flash the new bank after writing it')
    parser.add_argument('--port', help='running pedal serial port; triggers DFU with --flash')
    args = parser.parse_args()

    if not 1 <= args.slot <= MAX_PRESETS:
        parser.error(f'slot must be between 1 and {MAX_PRESETS}')
    if not args.name.strip() or len(args.name.encode('ascii', errors='replace')) > 31:
        parser.error('name must be 1 to 31 characters')
    if args.model_id < 0 or args.model_id > 0xFFFFFFFF or args.ir_model_id < 0 or args.ir_model_id > 0xFFFFFFFF:
        parser.error('model IDs must be unsigned 32-bit integers')
    if args.port and not args.flash:
        parser.error('--port requires --flash')
    source = os.path.abspath(os.path.expanduser(args.bank))
    output = os.path.abspath(os.path.expanduser(args.output))
    if source == output:
        parser.error('output must differ from the source bank')
    if os.path.exists(output):
        parser.error('output file already exists; choose a new name')

    try:
        presets = read_bank(source)
        if args.slot > len(presets):
            raise ValueError(f'slot must be between 1 and {len(presets)} for this bank')
        nam = read_new_model(os.path.expanduser(args.nam), args.slim)
        validate_namb(nam, 'new NAM')
        old = presets[args.slot - 1]
        if args.keep_ir:
            if old[3] is None:
                raise ValueError(f'slot {args.slot} has no IR to keep')
            ir_data, ir_id = old[3], old[5]
        elif args.ir:
            samples, rate = pack_models.read_wav_mono_f32(os.path.expanduser(args.ir))
            processed = pack_models.process_ir(samples, rate)
            ir_data = struct.pack(f'<{len(processed)}f', *processed)
            ir_id = args.ir_model_id
        else:
            ir_data, ir_id = None, 0
        presets[args.slot - 1] = (args.name.strip(), nam, None, ir_data, args.model_id, ir_id)
        result = pack_models.build_bank(presets)
        if len(result) > BANK_LIMIT:
            raise ValueError(f'updated bank is {len(result)} bytes, over the {BANK_LIMIT}-byte limit')
        # A fresh parse verifies every offset and payload before anything is written or flashed.
        # Write exclusively so an existing bank cannot be replaced by accident.
        with open(output, 'xb') as f:
            f.write(result)
        try:
            if read_bank(output) != presets:
                raise ValueError('written bank did not match the requested presets')
        except Exception:
            os.unlink(output)
            raise
        print(f'replaced slot {args.slot}: {old[0]} -> {args.name.strip()}')
        print(f'wrote {len(result)} bytes to {output}; other {len(presets) - 1} slots preserved')
        if args.flash:
            if args.port:
                pack_models.trigger_dfu(args.port)
            pack_models.flash(output, 0x90600000)
    except (OSError, ValueError) as exc:
        parser.exit(1, f'error: {exc}\n')


if __name__ == '__main__':
    main()
