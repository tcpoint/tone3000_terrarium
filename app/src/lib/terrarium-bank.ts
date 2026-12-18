import type { BankPreset } from './bank';

const MAGIC = 0x504d414e; // NAMP
const NAMB_MAGIC = 0x4e414d42;
const BANK_VERSION = 2;
const HEADER_SIZE = 64;
const ENTRY_SIZE = 64;
const NUM_PRESETS = 16;
const MAX_PRESETS = 32;
const MAX_BANK_SIZE = 0x1c0000;
const MAX_IR_TAPS = 4096;

export const TERRARIUM_PRESETS = NUM_PRESETS;

export const emptyTerrariumBank = (count = NUM_PRESETS): BankPreset[] =>
  Array.from({ length: count }, () => ({
    name: '(empty)', namb: new Uint8Array(0), namb2: null, ir: null,
    namModelId: 0, block2ModelId: 0,
  }));

export const isFilled = (preset: BankPreset) => preset.namb.length > 0;
export const switchBits = (slot: number, count = NUM_PRESETS) =>
  (slot - 1).toString(2).padStart(count === MAX_PRESETS ? 5 : 4, '0');

// Matches the firmware's .namb header, CRC, and fixed A2-Lite shape checks.
export function validateA2LiteNamb(data: Uint8Array): void {
  if (data.length < 102) throw new Error('Capture is too small to be a .namb file.');
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength);
  if (v.getUint32(0, true) !== NAMB_MAGIC) throw new Error('Capture is not a .namb file.');
  const total = v.getUint32(8, true);
  const weightsOffset = v.getUint32(12, true);
  const weights = v.getUint32(16, true);
  if (v.getUint16(4, true) !== 1 || total !== data.length || weightsOffset % 4 !== 0 ||
      weightsOffset > total || weights > (total - weightsOffset) / 4) {
    throw new Error('Capture has an invalid .namb header.');
  }
  let crc = 0xffffffff;
  for (let i = 0; i < total; i++) {
    if (i >= 24 && i < 28) continue;
    crc ^= data[i];
    for (let bit = 0; bit < 8; bit++) crc = crc & 1 ? (crc >>> 1) ^ 0xedb88320 : crc >>> 1;
  }
  if ((crc ^ 0xffffffff) >>> 0 !== v.getUint32(24, true)) throw new Error('Capture checksum does not match.');
  if (v.getFloat64(36, true) !== 48000 || data[80] !== 3 || data[84] !== 1 ||
      data[86] !== 1 || data[87] !== 0 || weights !== 1871 ||
      v.getUint16(94, true) !== 3 || v.getUint16(96, true) !== 3 ||
      v.getUint16(98, true) !== 16 || data[101] !== 23) {
    throw new Error('The Terrarium requires a 48 kHz A2-Lite capture.');
  }
}

/** Read a complete 16- or 32-slot bank, retaining each binary payload byte for byte. */
export function readTerrariumBank(data: Uint8Array): BankPreset[] {
  if (data.length < HEADER_SIZE + NUM_PRESETS * ENTRY_SIZE || data.length > MAX_BANK_SIZE) {
    throw new Error('Bank file has an invalid size.');
  }
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength);
  if (v.getUint32(0, true) !== MAGIC || v.getUint32(4, true) !== BANK_VERSION) {
    throw new Error('Expected a version 2 NAMP bank.');
  }
  const count = v.getUint32(8, true);
  if ((count !== NUM_PRESETS && count !== MAX_PRESETS) ||
      data.length < HEADER_SIZE + count * ENTRY_SIZE) {
    throw new Error('Expected a complete 16- or 32-slot Terrarium bank.');
  }
  const dataStart = HEADER_SIZE + count * ENTRY_SIZE;
  const blob = (offset: number, size: number, label: string): Uint8Array | null => {
    if (offset === 0 && size === 0) return null;
    if (!offset || !size || offset % 4 !== 0 || offset < dataStart || size > data.length - offset) {
      throw new Error(`${label} has an invalid offset or size.`);
    }
    return data.slice(offset, offset + size);
  };
  const presets: BankPreset[] = [];
  for (let i = 0; i < count; i++) {
    const base = HEADER_SIZE + i * ENTRY_SIZE;
    const end = data.indexOf(0, base);
    const nameEnd = end < 0 || end >= base + 32 ? base + 32 : end;
    const name = String.fromCharCode(...data.subarray(base, nameEnd));
    const offNam = v.getUint32(base + 32, true), sizeNam = v.getUint32(base + 36, true);
    const offNam2 = v.getUint32(base + 40, true), sizeNam2 = v.getUint32(base + 44, true);
    const offIr = v.getUint32(base + 48, true), taps = v.getUint32(base + 52, true);
    if (offNam2 || sizeNam2) throw new Error(`Slot ${i + 1} contains a second NAM, which this firmware does not run.`);
    if (taps > MAX_IR_TAPS) throw new Error(`Slot ${i + 1} has an oversized IR.`);
    const nam = blob(offNam, sizeNam, `Slot ${i + 1} NAM`) ?? new Uint8Array(0);
    if (nam.length) validateA2LiteNamb(nam);
    const irBytes = blob(offIr, taps * 4, `Slot ${i + 1} IR`);
    let ir: Float32Array | null = null;
    if (irBytes) {
      ir = new Float32Array(taps);
      const iv = new DataView(irBytes.buffer, irBytes.byteOffset, irBytes.byteLength);
      for (let j = 0; j < taps; j++) {
        const sample = iv.getFloat32(j * 4, true);
        if (!Number.isFinite(sample)) throw new Error(`Slot ${i + 1} IR has a non-finite sample.`);
        ir[j] = sample;
      }
    }
    presets.push({
      name: name || '(empty)', namb: nam, namb2: null, ir,
      namModelId: v.getUint32(base + 56, true),
      block2ModelId: v.getUint32(base + 60, true),
    });
  }
  return presets;
}
