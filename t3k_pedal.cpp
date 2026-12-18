// t3k_pedal — A2-Lite firmware for a Daisy Seed3 on a PedalPCB Terrarium.
//
// Inference uses the A2-Lite Cortex-M7 engine from tone-3000/embedded (git
// submodule at embedded/): dependency-free C with generated Thumb-2/FPv5
// kernels.  Engine code runs from ITCM, captures and engine instances live in
// DTCM, and the ring buffers in AXI SRAM, as the engine's README recommends.
//
// Four toggles select 16 positions; FS2 either toggles IR or selects the upper
// bank. Each preset runs one A2-Lite NAM, optionally followed by a cabinet IR.
//
// Signal chain (gain staging mirrors the TONE3000 plugin, with the pedal's
// known analog levels standing in for the plugin's calibration setting):
//
//   input -> noise gate -> INPUT knob
//     -> [input calibration] NAM [loudness normalize]
//     -> [cab IR, normalized to unity in-band gain]
//     -> 3-band EQ -> OUTPUT knob
//
//   input calibration   gain = kInputLevelDbu - capture input_level_dbu, so
//                       a capture with calibration data is hit at the level
//                       its creator used. Captures without it pass at unity.
//   loudness normalize  capture loudness ->
//                       -18 dB target, clamped to ±12 dB (unity without data).
//
// Terrarium controls:
//   INPUT_GAIN, OUTPUT_VOLUME, BASS, MID, TREBLE, NOISE_GATE_THRESHOLD knobs
//   FOOTSWITCH = bypass toggle
//   Noise gate is always active; its threshold is set entirely by the
//   NOISE_GATE_THRESHOLD knob (fully CCW = off).
//   SWITCH_1 through SWITCH_4 = 16-position binary preset select
//   LED_STATUS = lit when active, off when bypassed
//   LED_2 = cabinet IR state, blinks on clipping

#include "daisy_seed.h"
#include "terrarium.h"
#include "eq3band.h"
#include <cmath>
#include <cstring>

extern "C"
{
#include "nam_a2lite.h"
}
#include "namb_reader.h"

#include "daisyconvol/daisyconvol.h"
#include "daisyconvol_daisy/seed.h"

using namespace daisy;
using namespace terrarium;

#ifdef LOGGING
#define LOG(fmt, ...) hw.PrintLine(fmt, ##__VA_ARGS__)
#else
#define LOG(fmt, ...) \
    do                \
    {                 \
    } while(0)
#endif

// ── Preset bank ───────────────────────────────────────────────────────────
//
// The bank lives at 0x90600000, past the firmware's QSPI region.  The
// companion app and pack_models.py target this address.
//
// Layout (all little-endian):
//   Header (64 bytes):
//     u32 magic        0x504D414E "NAMP"
//     u32 version      2
//     u32 num_presets
//     u32 reserved[13]
//   PresetEntry[num_presets] (64 bytes each):
//     char name[32]        null-padded ASCII
//     u32  nam_offset      block 1: offset from bank start to the .namb
//     u32  nam_size        block 1: .namb byte count (0 = empty preset)
//     u32  nam2_offset     block 2 as NAM: .namb offset (0 = none)
//     u32  nam2_size       block 2 as NAM: .namb byte count
//     u32  ir_offset       block 2 as IR: float32 sample offset (0 = none)
//     u32  ir_num_samples  block 2 as IR: sample count
//     u32  nam_model_id    TONE3000 model id of block 1 (0 = unknown)
//     u32  block2_model_id TONE3000 model id of block 2, NAM or IR (0 = unknown)
//   data blobs (4-byte aligned)
//
// The model ids are bookkeeping for the companion app (the 'B' serial command
// below reports them so the app can rebuild its preset state from a plugged-in
// pedal); the firmware never acts on them.

static constexpr uint32_t MODEL_BANK_ADDR    = 0x90600000UL;
static constexpr uint32_t MODEL_BANK_MAGIC   = 0x504D414E; // "NAMP"
static constexpr uint32_t MODEL_BANK_VERSION = 2;

// Maximum IR length supported.  At 48 kHz: 4096 samples ≈ 85 ms.  Must match
// DAISYCONVOL_MAX_IR in the Makefile and MAX_IR_TAPS in pack_models.py and the
// app; longer IRs in the bank are truncated at load.
static constexpr uint32_t kMaxIrLen = 4096;

struct ModelBankHeader
{
    uint32_t magic;
    uint32_t version;
    uint32_t num_presets;
    uint32_t reserved[13];
};
static_assert(sizeof(ModelBankHeader) == 64,
              "ModelBankHeader must be 64 bytes");

struct PresetEntry
{
    char     name[32];
    uint32_t nam_offset;     // block 1 .namb offset from bank start
    uint32_t nam_size;       // block 1 .namb size in bytes (0 = empty preset)
    uint32_t nam2_offset;    // block 2 .namb offset (0 = no second NAM)
    uint32_t nam2_size;      // block 2 .namb size in bytes
    uint32_t ir_offset;       // block 2 IR float32 data offset (0 = no IR)
    uint32_t ir_num_samples;  // block 2 IR length in float32 samples
    uint32_t nam_model_id;    // TONE3000 model id, block 1 (0 = unknown)
    uint32_t block2_model_id; // TONE3000 model id, block 2 (0 = unknown)
};
static_assert(sizeof(PresetEntry) == 64, "PresetEntry must be 64 bytes");

// ── Hardware objects ──────────────────────────────────────────────────────

static DaisySeed hw;

enum Knob {
    INPUT_GAIN_KNOB = Terrarium::KNOB_1,
    OUTPUT_VOLUME_KNOB = Terrarium::KNOB_2,
    BASS_KNOB = Terrarium::KNOB_4,
    MID_KNOB = Terrarium::KNOB_5,
    TREBLE_KNOB = Terrarium::KNOB_6,
    NOISE_GATE_THRESHOLD_KNOB = Terrarium::KNOB_3,
};

constexpr float kInputLevelDbu = 2.2f;

// Knobs
constexpr Pin PIN_KNOB_1     = seed::D16;
constexpr Pin PIN_KNOB_2     = seed::D19;
constexpr Pin PIN_KNOB_3     = seed::D17;
constexpr Pin PIN_KNOB_4     = seed::D20;
constexpr Pin PIN_KNOB_5     = seed::D18;
constexpr Pin PIN_KNOB_6     = seed::D21;

// ADC channel order follows Petal; Terrarium::Knob maps the physical pots to it.
static constexpr Pin kKnobPins[6] =
{
    PIN_KNOB_1,
    PIN_KNOB_2,
    PIN_KNOB_3,
    PIN_KNOB_4,
    PIN_KNOB_5,
    PIN_KNOB_6,
};
static_assert(kKnobPins[INPUT_GAIN_KNOB] == seed::D16
              && kKnobPins[OUTPUT_VOLUME_KNOB] == seed::D17
              && kKnobPins[NOISE_GATE_THRESHOLD_KNOB] == seed::D18
              && kKnobPins[BASS_KNOB] == seed::D19
              && kKnobPins[MID_KNOB] == seed::D20
              && kKnobPins[TREBLE_KNOB] == seed::D21,
              "Terrarium knobs must follow the physical top and bottom rows");

enum Sw
{
    SW_1,    /**< Footswitch */
    SW_2,    /**< Footswitch */
    SW_3,    /**< Footswitch */
    SW_4,    /**< Footswitch */
    SW_5,    /**< Toggle */
    SW_6,    /**< Toggle */
    SW_7,    /**< Toggle */
    SW_LAST, /**< Last enum item */
};


// Hardware related defines.
// Switches
constexpr Pin SW_1_PIN = seed::D8;
constexpr Pin SW_2_PIN = seed::D9;
constexpr Pin SW_3_PIN = seed::D10;
constexpr Pin SW_4_PIN = seed::D13;
constexpr Pin SW_5_PIN = seed::D25;
constexpr Pin SW_6_PIN = seed::D26;
constexpr Pin SW_7_PIN = seed::D7;

constexpr Pin switch_pins[SW_LAST] = {
    SW_1_PIN,
    SW_2_PIN,
    SW_3_PIN,
    SW_4_PIN,
    SW_5_PIN,
    SW_6_PIN,
    SW_7_PIN,
};

static Switch footswitch, footswitch2;
static Switch switch1, switch2, switch3, switch4;
static GPIO   led_status, led_second;

// Currently loaded preset, selected by the four toggles and optional FS2 bank bit.
static volatile int current_preset = 0;
#ifdef FS2_BANK_MODE
static int upper_bank_bit = 0;
#endif

// Set from the audio callback when |sample| crosses the clip threshold;
// consumed by the main loop to drive LED 2's clip blink.
static constexpr float kClipThreshold = 0.98f;
static volatile bool   clip_detected  = false;

static NAM_DTCM Eq3Band eq;

// USB serial commands, one byte each. Flags are set by the receive callback
// and acted on in the main loop, outside the ISR context.
//   'D'  reset into the Daisy bootloader (DFU) — used by the app and
//        `make program-dfu PORT=` / `pack_models.py --port` before flashing
//   'B'  print the preset bank directory (see PrintBankDirectory) — used by
//        the app's "Sync from pedal"
static volatile bool dfu_requested  = false;
static volatile bool bank_requested = false;

static void OnUsbReceive(uint8_t* buf, uint32_t* len)
{
    for(uint32_t i = 0; i < *len; i++)
    {
        if(buf[i] == 'D')
        {
            dfu_requested = true;
            return;
        }
        if(buf[i] == 'B')
            bank_requested = true;
    }
}

static volatile float gain          = 1.0f;
static volatile float volume        = 1.0f;
static volatile bool  effect_active = true;

// One A2-Lite instance lives in DTCM; its ring buffer lives in AXI SRAM.
static NAM_DTCM nam_a2lite_weights_t nam_weights;
static NAM_DTCM nam_a2lite_t         nam_inst;
static nam_a2lite_state_t            nam_state;
static volatile float                nam_pre_gain  = 1.0f;
static volatile float                nam_post_gain = 1.0f;
static volatile bool                 model_loaded  = false;

static constexpr size_t kMaxBlockSize = NAM_A2LITE_MAX_BUFFER_SIZE;
static NAM_DTCM float   mono_in[kMaxBlockSize];
static NAM_DTCM float   mono_out[kMaxBlockSize];

// Cabinet IR convolution: daisyConvol's zero-latency partitioned convolver.
//
// The engine needs a power-of-two block, so it runs 16-sample blocks, three
// per 48-frame callback (see IrProcess); its default geometry for a 4096-sample
// IR is then 16 x 16 + 30 x 128 partitions, all inside the callback. Arenas
// as its README recommends: the per-callback state (fast) and the FFT tables
// in DTCM, the stage-1 spectra and delay line (medium, 60 KB) in AXI SRAM.
using daisyconvol::ConvEngine;
static constexpr size_t kConvBlock = 16;
static_assert(kMaxBlockSize % kConvBlock == 0,
              "the audio block must be a multiple of the convolver block");

static constexpr ConvEngine::Config MakeConvConfig()
{
    ConvEngine::Config c;
    c.block_size       = kConvBlock;
    c.max_ir_len       = kMaxIrLen;
    c.allow_background = false; // cabinets only: no main-loop stage
    c.get_cycles       = daisyconvol_daisy::CycleCount;
    return c;
}
static constexpr ConvEngine::Config kConvConfig = MakeConvConfig();
static_assert(ConvEngine::FastFloats(kConvConfig) > 0, "invalid convolver config");
static_assert(ConvEngine::SlowFloats(kConvConfig) == 0, "cabinet IRs need no SDRAM");

alignas(32) static NAM_DTCM float conv_fast[ConvEngine::FastFloats(kConvConfig)];
alignas(32) static float conv_medium[ConvEngine::MediumFloats(kConvConfig)];
alignas(32) static NAM_DTCM uint8_t
                  conv_fft_tables[ConvEngine::FftTableBytes(kConvConfig)];
static ConvEngine conv;
static bool       conv_ready  = false; // Init succeeded
static volatile bool  g_ir_loaded = false; // optional cabinet IR for this preset
static volatile bool  g_ir_enabled = true;
static volatile float g_ir_gain   = 1.0f;  // gain staging, see IrGain

// ── Noise gate ────────────────────────────────────────────────────────────
//
// Power-domain envelope follower with hold-time state machine, matching the
// plugin's Trigger/Gain design but without per-sample log10/pow:
//   - Threshold pre-converted to power in the control loop from the
//     NOISE_GATE_THRESHOLD knob; fully CCW sets threshold to 0 (off).
//   - Gate gain tracked in linear space; no dB conversion per sample.
//   - Operates on the raw input (before the gain knob) so the threshold is
//     gain-independent.
//   - Signal chain: input → [gate] → × gain → NAM → [IR] → EQ → output.

struct NoiseGate
{
    float    level      = 0.0f; // power envelope
    float    gain       = 0.0f; // current gate gain [0, 1]
    uint32_t held       = 0;    // samples spent holding open
    bool     holding    = false;
    float    alpha      = 0.0f; // envelope coeff
    float    beta       = 0.0f; // 1 - alpha
    float    open_rate  = 0.0f; // gain increase per sample (attack)
    float    close_rate = 0.0f; // gain decrease per sample (release)
    uint32_t hold_max   = 0;    // hold duration in samples
    float    threshold  = 0.0f; // power threshold, written by control loop

    void Init(float sample_rate)
    {
        alpha      = expf(-1.0f / (0.005f * sample_rate)); // 5 ms envelope
        beta       = 1.0f - alpha;
        open_rate  = 1.0f / (0.002f * sample_rate); // 2 ms attack
        close_rate = 1.0f / (0.100f * sample_rate); // 100 ms release
        hold_max   = static_cast<uint32_t>(0.050f * sample_rate); // 50 ms hold
        threshold  = 1e-6f; // -60 dBFS default
    }

    inline float Process(float x)
    {
        level = alpha * level + beta * (x * x);
        if(holding)
        {
            if(level < threshold)
            {
                if(++held >= hold_max)
                    holding = false;
            }
            else
            {
                held = 0;
            }
        }
        else
        {
            if(level >= threshold)
            {
                gain += open_rate;
                if(gain >= 1.0f)
                {
                    gain    = 1.0f;
                    holding = true;
                    held    = 0;
                }
            }
            else
            {
                gain -= close_rate;
                if(gain < 0.0f)
                    gain = 0.0f;
            }
        }
        return x * gain;
    }
};

static NAM_DTCM NoiseGate gate;

// ── Capture metadata and gain staging ─────────────────────────────────────
//
// .namb metadata block (format v1, bytes 32..79 of the file):
//   32 u8 version major, 33 minor, 34 patch
//   35 u8 flags            0x01 loudness, 0x02 input level, 0x04 output level
//   36 f64 sample_rate
//   44 f64 loudness         dB, as measured by the trainer
//   52 f64 input_level_dbu  "send level": dBu at the gear for 0 dBFS
//   60 f64 output_level_dbu "return level": dBu that produced 0 dBFS back
//   68 reserved[12]
static constexpr size_t  kNambMetaSize      = 80;
static constexpr size_t  kNambMetaFlagsOff  = 35;
static constexpr size_t  kNambLoudnessOff   = 44;
static constexpr size_t  kNambInputDbuOff   = 52;
static constexpr size_t  kNambOutputDbuOff  = 60;
static constexpr uint8_t kMetaHasLoudness   = 0x01;
static constexpr uint8_t kMetaHasInputDbu   = 0x02;
static constexpr uint8_t kMetaHasOutputDbu  = 0x04;

struct CaptureMeta
{
    bool  has_loudness = false;
    bool  has_input    = false;
    bool  has_output   = false;
    float loudness     = 0.0f; // dB
    float input_dbu    = 0.0f;
    float output_dbu   = 0.0f;
};
static CaptureMeta nam_meta;

static float ReadF64(const uint8_t* p)
{
    double v;
    memcpy(&v, p, sizeof(v));
    return (float)v;
}

// Pull the gain-staging fields out of a .namb, applying the same sanity
// ranges as the plugin: a flagged value outside them counts as absent.
static CaptureMeta ReadCaptureMeta(const uint8_t* data, uint32_t size)
{
    CaptureMeta m;
    if(size < kNambMetaSize)
        return m;
    const uint8_t flags = data[kNambMetaFlagsOff];
    if(flags & kMetaHasLoudness)
    {
        m.loudness     = ReadF64(data + kNambLoudnessOff);
        m.has_loudness = std::isfinite(m.loudness) && m.loudness > -100.0f
                         && m.loudness <= 0.0f;
    }
    if(flags & kMetaHasInputDbu)
    {
        m.input_dbu = ReadF64(data + kNambInputDbuOff);
        m.has_input = std::isfinite(m.input_dbu) && m.input_dbu >= -60.0f
                      && m.input_dbu <= 60.0f;
    }
    if(flags & kMetaHasOutputDbu)
    {
        m.output_dbu = ReadF64(data + kNambOutputDbuOff);
        m.has_output = std::isfinite(m.output_dbu) && m.output_dbu >= -60.0f
                       && m.output_dbu <= 60.0f;
    }
    return m;
}

static constexpr float kTargetLoudnessDb = -18.0f;
static constexpr float kMaxNormalizeDb   = 12.0f;

static inline float DbToGain(float db)
{
    return powf(10.0f, db / 20.0f);
}

// Input calibration: hit the capture at the level its creator used.
static float InputCalibrationDb(const CaptureMeta& m)
{
    return m.has_input ? (kInputLevelDbu - m.input_dbu) : 0.0f;
}

// Loudness normalization: capture loudness -> target, clamped to ±12 dB.
static float NormalizeDb(const CaptureMeta& m)
{
    if(!m.has_loudness)
        return 0.0f;
    float db = kTargetLoudnessDb - m.loudness;
    return fmaxf(-kMaxNormalizeDb, fminf(kMaxNormalizeDb, db));
}

// Match the capture's input calibration and normalize its output loudness.
static void StageChain()
{
    const float pre  = InputCalibrationDb(nam_meta);
    const float post = NormalizeDb(nam_meta);
    nam_pre_gain  = DbToGain(pre);
    nam_post_gain = DbToGain(post);
    LOG("  NAM staging: in %+.1f dB (%s)  out %+.1f dB (%s)",
        pre,
        nam_meta.has_input ? "calibrated" : "no input level: unity",
        post,
        nam_meta.has_loudness ? "normalize" : "no loudness: unity");
}

// Cabinet IR gain: unity in-band.
//
// The kernel is scaled so its mean power response over the guitar band
// (100 Hz – 5 kHz, log-spaced, i.e. pink-weighted) is 0 dB. A cab then
// leaves the loudness of the normalized NAM block essentially unchanged, so
// a NAM-only preset and a NAM -> IR preset sit at the same level and the
// -18 dB loudness target holds through the whole chain.
//
// This deliberately differs from the plugin's IR block (unit-energy
// normalization followed by a fixed -18 dB cab pad). A unit-energy cab
// kernel has ~+7 dB of in-band gain (its energy is concentrated in the
// bottom fifth of the spectrum), so the plugin's pad lands the block ~11 dB
// below unity, which its ±24 dB block / main Out knobs absorb. The pedal's
// OUTPUT only attenuates, so that convention would leave every IR preset
// ~10 dB under its NAM-only neighbours with no way to make it up.
//
// Measured directly: a 64-point DFT of the kernel at log-spaced frequencies
// (256K MACs for a 4096-sample IR, a few ms once per preset load). Applied
// to the convolver's output, one multiply per sample.
static constexpr float kIrBandLoHz   = 100.0f;
static constexpr float kIrBandHiHz   = 5000.0f;
static constexpr int   kIrBandPoints = 64;
static constexpr float kIrGainMaxDb  = 24.0f; // sanity clamp either way

static float IrGain(const float* taps, uint32_t n, float sample_rate)
{
    double acc = 0.0;
    for(int k = 0; k < kIrBandPoints; k++)
    {
        const double f = kIrBandLoHz
                         * pow((double)(kIrBandHiHz / kIrBandLoHz),
                               (double)k / (kIrBandPoints - 1));
        const double w  = 2.0 * M_PI * f / sample_rate;
        const double cw = cos(w), sw = sin(w);
        // Recurrence for cos(w·i), sin(w·i): no per-tap transcendental.
        double c = 1.0, s = 0.0, re = 0.0, im = 0.0;
        for(uint32_t i = 0; i < n; i++)
        {
            re += taps[i] * c;
            im += taps[i] * s;
            const double c2 = c * cw - s * sw;
            s               = s * cw + c * sw;
            c               = c2;
        }
        acc += re * re + im * im;
    }
    const double mean_h2 = acc / kIrBandPoints;
    float        db      = 0.0f;
    if(mean_h2 > 0.0 && std::isfinite(mean_h2))
        db = (float)(-10.0 * log10(mean_h2));
    db = fmaxf(-kIrGainMaxDb, fminf(kIrGainMaxDb, db));
    LOG("  IR staging: in-band (%.0f-%.0f Hz) gain %+.1f dB -> normalize %+.1f dB",
        kIrBandLoHz,
        kIrBandHiHz,
        (float)(10.0 * log10(mean_h2)),
        db);
    return DbToGain(db);
}

// ── Model loading ─────────────────────────────────────────────────────────

// Validate a .namb capture in place and load it into the NAM engine: parse
// the container (zero-copy: weights point into XIP QSPI), check its CRC,
// confirm it is an A2-Lite capture, pack the weights, and bind + clear the
// instance.  Nothing is written into the engine unless every check passes.
// Does not prewarm.  Must not run while the audio callback is processing:
// callers clear model_loaded first.
static bool LoadCapture(const uint8_t* data, uint32_t size)
{
    namb_model_t  m;
    namb_status_t st = namb_parse(data, size, &m);
    if(st == NAMB_OK)
        st = namb_verify_crc(data, size);
    if(st == NAMB_OK)
        st = namb_check_a2lite(&m);
    if(st != NAMB_OK)
    {
        LOG("  namb: %s (not an A2-Lite .namb?)", namb_status_str(st));
        return false;
    }
    LOG("  weights: count=%lu  channels=%u  layers=%u",
        (unsigned long)m.weight_count,
        (unsigned)m.channels,
        (unsigned)m.num_layers);

    if(nam_a2lite_load_weights(&nam_weights, m.weights, (int)m.weight_count) != 0)
    {
        LOG("  nam_a2lite_load_weights failed (weight count mismatch)");
        return false;
    }
    nam_a2lite_init(&nam_inst, &nam_weights, &nam_state);
    nam_meta = ReadCaptureMeta(data, size);
    LOG("  meta: loudness %s%.1f dB  in %s%.1f dBu  out %s%.1f dBu",
        nam_meta.has_loudness ? "" : "(none) ",
        nam_meta.loudness,
        nam_meta.has_input ? "" : "(none) ",
        nam_meta.input_dbu,
        nam_meta.has_output ? "" : "(none) ",
        nam_meta.output_dbu);
    return true;
}

// Load a cabinet IR from the bank into the convolver (computes its partition
// spectra and clears the engine's delay lines). Audio must not be calling
// IrProcess meanwhile: LoadPreset runs with the chain bypassed.
static bool LoadIr(uint32_t ir_offset, uint32_t ir_num_samples)
{
    uint32_t taps = ir_num_samples;
    if(taps > kMaxIrLen)
    {
        LOG("  IR: %lu taps truncated to %lu",
            (unsigned long)taps,
            (unsigned long)kMaxIrLen);
        taps = kMaxIrLen;
    }

    // IR float32 data sits directly in XIP QSPI (4-byte aligned by packer).
    const float* ir_src
        = reinterpret_cast<const float*>(MODEL_BANK_ADDR + ir_offset);

    if(!conv_ready || !conv.SetIR(ir_src, taps))
    {
        LOG("  IR: rejected (convolver not ready, or non-finite samples)");
        return false;
    }
    g_ir_gain = IrGain(ir_src, taps, hw.AudioSampleRate());
    LOG("  IR: %lu taps (%.1f ms)", (unsigned long)taps, (float)taps / 48.0f);
    return true;
}

// Load the preset at the given index from the QSPI bank.
// Returns true on success; on failure the audio callback stays in bypass.
static bool LoadPreset(uint32_t idx)
{
    const ModelBankHeader* bank
        = reinterpret_cast<const ModelBankHeader*>(MODEL_BANK_ADDR);

    if(bank->magic != MODEL_BANK_MAGIC)
    {
        LOG("  no preset bank at 0x%08lX (magic=0x%08lX)",
            (unsigned long)MODEL_BANK_ADDR,
            (unsigned long)bank->magic);
        return false;
    }
    if(bank->version != MODEL_BANK_VERSION)
    {
        LOG("  bank version %lu, firmware needs %lu: reflash the presets",
            (unsigned long)bank->version,
            (unsigned long)MODEL_BANK_VERSION);
        return false;
    }
    if(bank->num_presets == 0)
    {
        LOG("  preset bank is empty");
        return false;
    }

    if(idx >= bank->num_presets)
        idx = 0;

    const PresetEntry* entries = reinterpret_cast<const PresetEntry*>(
        reinterpret_cast<const uint8_t*>(bank) + sizeof(ModelBankHeader));
    const PresetEntry& e = entries[idx];

    // Bank data in QSPI is 4-byte aligned: MODEL_BANK_ADDR is aligned, the
    // header and entries are multiples of 4 bytes, and the packer pads blobs
    // to 4-byte boundaries.
    const uint8_t* base = reinterpret_cast<const uint8_t*>(MODEL_BANK_ADDR);

    LOG("  preset %lu/%lu: \"%s\"",
        (unsigned long)(idx + 1),
        (unsigned long)bank->num_presets,
        e.name);

    // An empty slot passes the input through.
    g_ir_loaded = false;
    if(e.nam_size == 0)
    {
        LOG("  preset is empty (no model assigned)");
        return false;
    }

    // ── Block 1: NAM ──────────────────────────────────────────────────────
    LOG("  NAM: %lu bytes", (unsigned long)e.nam_size);
    if(!LoadCapture(base + e.nam_offset, e.nam_size))
        return false;

    // This firmware runs one NAM. A cabinet IR can follow it in the same slot.
    if(e.ir_offset != 0 && e.ir_num_samples > 0)
    {
        if(!LoadIr(e.ir_offset, e.ir_num_samples))
            return false;
        g_ir_loaded = true;
    }
    else
    {
        LOG("  cabinet IR: none");
    }

    StageChain();

    LOG("  prewarming (%d samples)...", NAM_A2LITE_PREWARM_SAMPLES);
#ifdef LOGGING
    uint32_t t0 = System::GetNow();
#endif
    nam_a2lite_prewarm(&nam_inst);
    LOG("  preset ready (%lu ms)", (unsigned long)(System::GetNow() - t0));
    return true;
}

// ── UI helpers ────────────────────────────────────────────────────────────

static void ToggleBypass()
{
    effect_active = !effect_active;
}

static uint32_t GetBankNumPresets()
{
    const ModelBankHeader* bank
        = reinterpret_cast<const ModelBankHeader*>(MODEL_BANK_ADDR);
    if(bank->magic != MODEL_BANK_MAGIC || bank->version != MODEL_BANK_VERSION)
        return 0;
    return bank->num_presets;
}

// Answer the 'B' serial command: the bank directory as text, one preset per
// line, between fixed begin/end markers so a reader can find it in a stream
// that may also carry LOGGING output. Always available (StartLog is called
// unconditionally). The name is the last field so it needs no escaping.
//
//   T3K-BANK-BEGIN
//   version=2 presets=16 current=2
//   preset=1 nam=1 nam_id=476289 block2=ir block2_id=1234 name=Plexi
//   preset=2 nam=0 nam_id=0 block2=none block2_id=0 name=(empty)
//   ...
//   T3K-BANK-END
//
// A missing or unreadable bank reports `error=...` in place of the entries.
static void PrintBankDirectory()
{
    const ModelBankHeader* bank
        = reinterpret_cast<const ModelBankHeader*>(MODEL_BANK_ADDR);
    hw.PrintLine("T3K-BANK-BEGIN");
    if(bank->magic != MODEL_BANK_MAGIC)
        hw.PrintLine("error=no bank");
    else if(bank->version != MODEL_BANK_VERSION)
        hw.PrintLine("error=bank version %lu, firmware needs %lu",
                     (unsigned long)bank->version,
                     (unsigned long)MODEL_BANK_VERSION);
    else
    {
        hw.PrintLine("version=%lu presets=%lu current=%d",
                     (unsigned long)bank->version,
                     (unsigned long)bank->num_presets,
                     current_preset + 1);
        const PresetEntry* entries = reinterpret_cast<const PresetEntry*>(
            reinterpret_cast<const uint8_t*>(bank) + sizeof(ModelBankHeader));
        for(uint32_t i = 0; i < bank->num_presets && i < 32; i++) // 32: sanity cap
        {
            const PresetEntry& e = entries[i];
            char               name[sizeof(e.name) + 1];
            memcpy(name, e.name, sizeof(e.name));
            name[sizeof(e.name)] = '\0';
            const char* block2 = e.nam2_size != 0 ? "nam"
                                 : (e.ir_offset != 0 && e.ir_num_samples > 0) ? "ir"
                                                                               : "none";
            hw.PrintLine("preset=%lu nam=%d nam_id=%lu block2=%s block2_id=%lu name=%s",
                         (unsigned long)(i + 1),
                         e.nam_size != 0 ? 1 : 0,
                         (unsigned long)e.nam_model_id,
                         block2,
                         (unsigned long)e.block2_model_id,
                         name);
        }
    }
    hw.PrintLine("T3K-BANK-END");
}

static void SwitchToPreset(int idx)
{
    model_loaded = false; // audio falls through to bypass while we reload
    System::Delay(3);     // let an in-flight callback finish with the engine
    LOG("Switching to preset %d", idx + 1);
    g_ir_enabled = true;
    model_loaded = LoadPreset((uint32_t)idx);
    LOG("Preset load: %s", model_loaded ? "OK" : "FAILED");
    current_preset = idx;
}

// The four toggle switches encode 16 preset positions.
static constexpr int DecodePreset(bool s1, bool s2, bool s3, bool s4)
{
    return (s1 ? 8 : 0) + (s2 ? 4 : 0) + (s3 ? 2 : 0) + (s4 ? 1 : 0);
}
static_assert(DecodePreset(false, false, false, false) == 0
              && DecodePreset(true, false, false, false) == 8
              && DecodePreset(false, true, false, false) == 4
              && DecodePreset(false, false, true, false) == 2
              && DecodePreset(false, false, false, true) == 1
              && DecodePreset(true, true, true, true) == 15,
              "Four toggle switches must select all 16 slots");
#ifdef FS2_BANK_MODE
static_assert((16 | DecodePreset(true, true, true, true)) == 31,
              "FS2 bank bit and four toggles must select slot 32");
#endif

static int ReadSwitchPreset()
{
    return DecodePreset(switch1.Pressed(), switch2.Pressed(),
                        switch3.Pressed(), switch4.Pressed());
}


// ── IR convolution ────────────────────────────────────────────────────────
//
// The convolver runs kConvBlock-sample blocks, so a callback's block is fed
// through it in slices; zero added latency either way. src and dst may alias.

static void IrProcess(const float* src, float* dst, uint32_t block_size)
{
    for(uint32_t i = 0; i < block_size; i += kConvBlock)
        conv.ProcessBlock(src + i, dst + i, kConvBlock);
    const float g = g_ir_gain;
    for(uint32_t i = 0; i < block_size; i++)
        dst[i] *= g;
}

// ── Signal chain ──────────────────────────────────────────────────────────

// Run the loaded preset on mono_in (gated, INPUT-knob-scaled input) and
// return the buffer holding the result (mono_out or mono_in).  The two
// buffers are ping-ponged so no block is ever copied:
//   NAM 1:  mono_in  → mono_out
//   IR:     mono_out → mono_in   (optional cabinet for an amp head)
//   EQ:     in place, after the whole block chain
// The NAM is wrapped in calibration and loudness normalization; the IR's
// gain staging is applied inside IrProcess. See StageChain / IrGain.
static inline void NamBlock(float* in, float* out, size_t num_frames)
{
    const float pre  = nam_pre_gain;
    const float post = nam_post_gain;
    if(pre != 1.0f)
        for(size_t i = 0; i < num_frames; i++)
            in[i] *= pre;
    nam_a2lite_process(&nam_inst,
                       (const float* const*)&in,
                       &out,
                       (int)num_frames);
    if(post != 1.0f)
        for(size_t i = 0; i < num_frames; i++)
            out[i] *= post;
}

static inline const float* ProcessChain(size_t num_frames)
{
    NamBlock(mono_in, mono_out, num_frames);
    float* out = mono_out;

    if(g_ir_loaded && g_ir_enabled)
    {
        IrProcess(mono_out, mono_in, num_frames);
        out = mono_in;
    }

    // Tone stack on the finished chain.
    for(size_t i = 0; i < num_frames; i++)
        out[i] = eq.Process(out[i]);
    return out;
}

// ── Audio callback ────────────────────────────────────────────────────────

// Whole-callback cycle counts against the 1 ms block deadline (48 frames at
// 48 kHz, 480,000 cycles at 480 MHz). An overrun is audible as a dropout.
static constexpr uint32_t kBlockBudgetCycles = 480000;
static volatile uint32_t  cb_count           = 0;
static volatile uint32_t  cb_cycles          = 0; // last block
static volatile uint32_t  cb_max_cycles      = 0;
static volatile uint32_t  cb_overruns        = 0;

static void AudioCallback(AudioHandle::InterleavingInputBuffer  in,
                          AudioHandle::InterleavingOutputBuffer out,
                          size_t                                size)
{
    const uint32_t cyc0 = DWT->CYCCNT;
    cb_count++;
    size_t num_frames = size / 2;

    if(model_loaded && effect_active)
    {
        for(size_t i = 0; i < num_frames; i++)
        {
            float x = in[i * 2];
            if(fabsf(x) >= kClipThreshold)
                clip_detected = true;
            mono_in[i] = gate.Process(x) * gain;
        }

        const float* chain_out = ProcessChain(num_frames);

        for(size_t i = 0; i < num_frames; i++)
        {
            float s = chain_out[i] * volume;
            if(fabsf(s) >= kClipThreshold)
                clip_detected = true;
            out[i * 2]     = s;
            out[i * 2 + 1] = s;
        }
    }
    else
    {
        for(size_t i = 0; i < num_frames; i++)
        {
            float x = in[i * 2];
            if(fabsf(x) >= kClipThreshold)
                clip_detected = true;
            float s = x * volume;
            if(fabsf(s) >= kClipThreshold)
                clip_detected = true;
            out[i * 2]     = s;
            out[i * 2 + 1] = s;
        }
    }

    const uint32_t elapsed = DWT->CYCCNT - cyc0;
    cb_cycles              = elapsed;
    if(elapsed > cb_max_cycles)
        cb_max_cycles = elapsed;
    if(elapsed > kBlockBudgetCycles)
        cb_overruns++;
}

// ── Entry point ───────────────────────────────────────────────────────────

// The engines' code (NAM, convolver, CMSIS FFT) is linked into .itcmram_text
// (ITCM, zero wait states) but stored in QSPI flash; the Makefile's derived
// linker script defines these symbols. The copy runs from .preinit_array,
// i.e. before any C++ static initializer: some of those live in ITCM too
// (daisyConvol's FFT backend has one), and would otherwise run from
// uninitialized ITCM and fault before main().
extern "C" uint32_t _sitcmram_text, _itcmram_text_start, _itcmram_text_end;

static void CopyCodeToItcm()
{
    const volatile uint32_t* src = &_sitcmram_text;
    volatile uint32_t*       dst = &_itcmram_text_start;
    while(dst < &_itcmram_text_end)
        *dst++ = *src++;
    __DSB();
    __ISB();
}
__attribute__((section(".preinit_array"), used)) static void (*const
    copy_code_to_itcm_entry)() = CopyCodeToItcm;

int main(void)
{
    // Run at 480 MHz so NAM and cabinet IR have ample audio-block headroom.
    hw.Init(true);

    // FPDSCR sets the default FPSCR for all new FPU contexts (including ISRs).
    uint32_t fpscr = __get_FPSCR();
    fpscr |= (1U << 24) | (1U << 25);
    __set_FPSCR(fpscr);
    volatile uint32_t* FPDSCR
        = reinterpret_cast<volatile uint32_t*>(0xE000EF3C);
    *FPDSCR |= (1U << 24) | (1U << 25);

    // Always init USB CDC so the DFU serial command works regardless of LOGGING.
    hw.StartLog(false);
    hw.usb_handle.SetReceiveCallback(OnUsbReceive, UsbHandle::FS_INTERNAL);
#ifdef LOGGING
    System::Delay(2000);
    LOG("T3K Pedal (A2-Lite engine): booting at %lu MHz",
        (unsigned long)(System::GetSysClkFreq() / 1000000));
#endif

    hw.SetAudioBlockSize(kMaxBlockSize);

    // Cabinet convolver: lays out (and zeroes) its arenas and FFT plans, then
    // moves the FFT twiddle / bit-reversal tables from QSPI into DTCM.
    // The DWT cycle counter (enabled further down) feeds conv.perf().
    conv_ready = conv.Init(kConvConfig,
                           {conv_fast, ConvEngine::FastFloats(kConvConfig), 0},
                           {conv_medium, ConvEngine::MediumFloats(kConvConfig), 0},
                           {})
                 && daisyconvol::FftRelocateTables(conv_fft_tables,
                                                   sizeof(conv_fft_tables));
    LOG("Convolver: %s (block %u, IR up to %lu samples)",
        conv_ready ? "ready" : "INIT FAILED",
        (unsigned)kConvBlock,
        (unsigned long)kMaxIrLen);
    eq.Init(hw.AudioSampleRate());
    gate.Init(hw.AudioSampleRate());

    AdcChannelConfig adc_cfg[6];
    for(size_t i = 0; i < 6; i++)
        adc_cfg[i].InitSingle(kKnobPins[i]);
    hw.adc.Init(adc_cfg, 6);

    footswitch.Init(switch_pins[Terrarium::FOOTSWITCH_1]);
    footswitch2.Init(switch_pins[Terrarium::FOOTSWITCH_2]);
    switch1.Init(switch_pins[Terrarium::SWITCH_1]);
    switch2.Init(switch_pins[Terrarium::SWITCH_2]);
    switch3.Init(switch_pins[Terrarium::SWITCH_3]);
    switch4.Init(switch_pins[Terrarium::SWITCH_4]);

    led_status.Init(hw.GetPin(Terrarium::LED_1), GPIO::Mode::OUTPUT);
    led_second.Init(hw.GetPin(Terrarium::LED_2), GPIO::Mode::OUTPUT);

    // Pressed() needs eight debounce samples before selecting the boot preset.
    for(int i = 0; i < 10; i++)
    {
        switch1.Debounce();
        switch2.Debounce();
        switch3.Debounce();
        switch4.Debounce();
        footswitch2.Debounce();
        System::Delay(1);
    }
    int boot_preset = ReadSwitchPreset();
    current_preset = boot_preset;

    LOG("Loading preset from bank at 0x%08lX", (unsigned long)MODEL_BANK_ADDR);
    model_loaded = LoadPreset((uint32_t)current_preset);
    LOG("Preset load: %s", model_loaded ? "OK" : "FAILED");

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

#ifdef LOGGING
    // One-shot benchmark of the loaded preset's chain against the block budget.
    if(model_loaded)
    {
        constexpr int kRuns = 100;
        uint32_t      sum = 0, max = 0;
        for(int run = 0; run < kRuns; run++)
        {
            memset(mono_in, 0, sizeof(mono_in));
            const uint32_t t0 = DWT->CYCCNT;
            ProcessChain(kMaxBlockSize);
            const uint32_t cy = DWT->CYCCNT - t0;
            sum += cy;
            if(cy > max)
                max = cy;
        }
        const uint32_t avg = sum / kRuns;
        LOG("Benchmark NAM%s (%d x %u frames, budget %lu cy): avg %lu (%.1f%%)  max %lu (%.1f%%)",
            g_ir_loaded ? " + IR" : "",
            kRuns,
            (unsigned)kMaxBlockSize,
            (unsigned long)kBlockBudgetCycles,
            (unsigned long)avg,
            100.0f * (float)avg / kBlockBudgetCycles,
            (unsigned long)max,
            100.0f * (float)max / kBlockBudgetCycles);
    }
#endif

    hw.adc.Start();
    hw.StartAudio(AudioCallback);
    LOG("Audio engine started");

    led_status.Write(true); // start active

    float last_bass = 999.0f, last_mid = 999.0f, last_treble = 999.0f;
    float last_ng = -1.0f; // tracks NOISE_GATE_THRESHOLD knob while gate is on
#ifdef LOGGING
    uint32_t last_print = System::GetNow();
#endif

    // LED 2 clip-blink state.
    static constexpr uint32_t kClipHoldMs       = 300;
    static constexpr uint32_t kClipBlinkHalfMs  = 100;
    uint32_t clip_hold_until = 0;
    uint32_t next_blink_toggle = 0;
    bool     clip_blink_on = false;

    for(;;)
    {
        if(dfu_requested)
        {
            for(int i = 0; i < 2; i++)
            {
                led_status.Write(true);
                System::Delay(150);
                led_status.Write(false);
                System::Delay(150);
            }
            System::ResetToBootloader(
                System::BootloaderMode::DAISY_INFINITE_TIMEOUT);
        }

        if(bank_requested)
        {
            bank_requested = false;
            PrintBankDirectory();
        }

        footswitch.Debounce();
        footswitch2.Debounce();
        switch1.Debounce();
        switch2.Debounce();
        switch3.Debounce();
        switch4.Debounce();

        volume = hw.adc.GetFloat(OUTPUT_VOLUME_KNOB);

        float knob_gain = hw.adc.GetFloat(INPUT_GAIN_KNOB);
        gain             = knob_gain * 2.0f;

        // Noise gate threshold tracks the knob directly (CCW = -80 dBFS,
        // CW = -30 dBFS), with the bottom of the knob's travel shutting
        // the gate off entirely (threshold 0 = level always above it).
        static constexpr float kGateOffZone = 0.02f;
        float knob_gate_threshold = hw.adc.GetFloat(NOISE_GATE_THRESHOLD_KNOB);
        if(knob_gate_threshold != last_ng)
        {
            gate.threshold = (knob_gate_threshold <= kGateOffZone)
                                  ? 0.0f
                                  : powf(10.0f,
                                         (-80.0f + knob_gate_threshold * 50.0f) / 10.0f);
            last_ng = knob_gate_threshold;
        }

        // Ranges match the NAM plugin ToneStack: bass ±20 dB, mid ±15 dB, treble ±10 dB.
        float bass   = (hw.adc.GetFloat(BASS_KNOB) - 0.5f) * 40.0f;
        float mid    = (hw.adc.GetFloat(MID_KNOB) - 0.5f) * 30.0f;
        float treble = (hw.adc.GetFloat(TREBLE_KNOB) - 0.5f) * 20.0f;
        if(bass != last_bass)
        {
            eq.SetBass(bass);
            last_bass = bass;
        }
        if(mid != last_mid)
        {
            eq.SetMid(mid);
            last_mid = mid;
        }
        if(treble != last_treble)
        {
            eq.SetTreble(treble);
            last_treble = treble;
        }

        if(footswitch.FallingEdge())
            ToggleBypass();

        // The four toggles supply bits 8, 4, 2, and 1.
#ifdef FS2_BANK_MODE
        if(footswitch2.FallingEdge() && GetBankNumPresets() > 16)
            upper_bank_bit ^= 16;
        int switch_preset = upper_bank_bit | ReadSwitchPreset();
#else
        int switch_preset = ReadSwitchPreset();
#endif
        if(switch_preset != current_preset
           && (uint32_t)switch_preset < GetBankNumPresets())
            SwitchToPreset(switch_preset);
#ifndef FS2_BANK_MODE
        if(footswitch2.FallingEdge() && g_ir_loaded)
            g_ir_enabled = !g_ir_enabled;
#endif

        uint32_t now = System::GetNow();

        led_status.Write(effect_active);
        // LED 2 blinks on clipping and otherwise shows FS2's latched state.
        if(clip_detected)
        {
            clip_detected    = false;
            clip_hold_until  = now + kClipHoldMs;
        }
        if((int32_t)(clip_hold_until - now) > 0)
        {
            if(now - next_blink_toggle >= kClipBlinkHalfMs)
            {
                clip_blink_on     = !clip_blink_on;
                next_blink_toggle = now;
            }
            led_second.Write(clip_blink_on);
        }
        else
        {
#ifdef FS2_BANK_MODE
            led_second.Write(upper_bank_bit != 0);
#else
            led_second.Write(g_ir_loaded && g_ir_enabled);
#endif
        }

#ifdef LOGGING
        if(now - last_print >= 1000)
        {
            // knob_gain/knob_gate_threshold already read above; re-read
            // the others for the log snapshot
            float knob_volume = hw.adc.GetFloat(OUTPUT_VOLUME_KNOB);
            float knob_bass   = hw.adc.GetFloat(BASS_KNOB);
            float knob_mid    = hw.adc.GetFloat(MID_KNOB);
            float knob_treble = hw.adc.GetFloat(TREBLE_KNOB);
            LOG("cb=%lu  cycles=%lu (%.1f%%)  max=%lu (%.1f%%)  overruns=%lu  %s  preset=%d",
                (unsigned long)cb_count,
                (unsigned long)cb_cycles,
                100.0f * (float)cb_cycles / kBlockBudgetCycles,
                (unsigned long)cb_max_cycles,
                100.0f * (float)cb_max_cycles / kBlockBudgetCycles,
                (unsigned long)cb_overruns,
                effect_active ? "ACTIVE" : "BYPASS",
                current_preset + 1);
            LOG("  knobs gain=%.3f vol=%.3f bass=%.3f mid=%.3f treble=%.3f gate=%.3f",
                knob_gain,
                knob_volume,
                knob_bass,
                knob_mid,
                knob_treble,
                knob_gate_threshold);
            LOG("  fs1=%d fs2=%d  sw1=%d sw2=%d sw3=%d sw4=%d  cab=%d",
                footswitch.Pressed() ? 1 : 0,
                footswitch2.Pressed() ? 1 : 0,
                switch1.Pressed() ? 1 : 0,
                switch2.Pressed() ? 1 : 0,
                switch3.Pressed() ? 1 : 0,
                switch4.Pressed() ? 1 : 0,
                g_ir_loaded && g_ir_enabled ? 1 : 0);
            // GPIO::Read() returns the pin's *input data register*, i.e. the
            // actual voltage on the pin even in output mode. A pin commanded
            // high that reads back 0 is being pulled down externally.
            LOG("  led pin (readback): status=%d",
                led_status.Read() ? 1 : 0);
            if(g_ir_loaded)
            {
                // Per 16-sample engine block; x3 per audio callback.
                const daisyconvol::Perf p = conv.perf();
                LOG("  IR conv: avg %lu cy  peak %lu cy  (x3 per callback)"
                    "  nonfinite=%lu",
                    (unsigned long)p.callback.Avg(),
                    (unsigned long)p.callback.peak,
                    (unsigned long)p.nonfinite_inputs);
            }
            LOG("  gain=%.2f vol=%.2f eq[%.1f %.1f %.1f]",
                gain,
                volume,
                bass,
                mid,
                treble);
            last_print = now;
        }
#endif
    }
}
