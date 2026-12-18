import { useEffect, useMemo, useRef, useState } from 'react';
import { unzip } from 'unzipit';
import type { ZipEntry } from 'unzipit';
import { buildBank, decodeWavChannel0At48k, MODEL_BANK_MAX_SIZE, processIr } from './lib/bank';
import type { BankPreset } from './lib/bank';
import { convertNamToNamb } from './lib/namb';
import { flashBank } from './lib/flash';
import { triggerDfuOverSerial, isWebSerialSupported } from './lib/serial';
import { isWebUsbSupported } from './lib/webdfu';
import { emptyTerrariumBank, isFilled, readTerrariumBank, switchBits, validateA2LiteNamb } from './lib/terrarium-bank';
import { PUBLISHABLE_KEY, REDIRECT_URI } from './config';
import { handleOAuthCallbackFromPopup, startOAuthPopup, T3KClient } from './tone3000-client';
import type { Model, Tone } from './types';
import './terrarium.css';

const BITS = [8, 4, 2, 1] as const;
type ArchiveChoice = { archive: string; kind: 'nam' | 'ir'; entries: ZipEntry[] };
type RemoteChoice = { tone: Tone; kind: 'nam' | 'ir'; slot: number; models: Model[] };

function bankImage(presets: BankPreset[]): Uint8Array {
  const image = buildBank(presets);
  if (image.length > MODEL_BANK_MAX_SIZE) throw new Error('Bank exceeds the 1.75 MB flash region.');
  readTerrariumBank(image); // Check the image before offering it for download or flash.
  return image;
}

function downloadBank(data: Uint8Array, count: number) {
  const bytes = new Uint8Array(data).buffer;
  const url = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
  const link = document.createElement('a');
  link.href = url;
  link.download = `terrarium-${count}-presets.bin`;
  document.body.appendChild(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(url), 60_000);
}

export default function TerrariumApp() {
  const [presets, setPresets] = useState<BankPreset[]>(emptyTerrariumBank);
  const [source, setSource] = useState<string | null>(null);
  const [selected, setSelected] = useState(0);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [flashProgress, setFlashProgress] = useState<string | null>(null);
  const [archiveChoice, setArchiveChoice] = useState<ArchiveChoice | null>(null);
  const [archiveIndex, setArchiveIndex] = useState(0);
  const [remoteChoice, setRemoteChoice] = useState<RemoteChoice | null>(null);
  const [remoteIndex, setRemoteIndex] = useState(0);
  const [publishableKey, setPublishableKey] = useState(() => {
    const saved = localStorage.getItem('t3k_publishable_key') || '';
    if (saved.startsWith('t3k_cs_')) localStorage.removeItem('t3k_publishable_key');
    return saved.startsWith('t3k_pub_') ? saved : PUBLISHABLE_KEY || '';
  });
  const [browsing, setBrowsing] = useState(false);
  const popup = useRef<Window | null>(null);
  const remoteTarget = useRef<{ kind: 'nam' | 'ir'; slot: number }>({ kind: 'nam', slot: 0 });
  const t3kClient = useMemo(() => new T3KClient(publishableKey.trim()), [publishableKey]);
  const bankInput = useRef<HTMLInputElement>(null);
  const namInput = useRef<HTMLInputElement>(null);
  const irInput = useRef<HTMLInputElement>(null);

  const preset = presets[selected];
  const filled = presets.filter(isFilled).length;
  const bits = (slot: number) => switchBits(slot, presets.length);
  const validPublishableKey = publishableKey.trim().startsWith('t3k_pub_');
  const selectSlot = (index: number) => { setSelected(index); setArchiveChoice(null); setRemoteChoice(null); };
  const startEmptyBank = (count: number) => {
    setPresets(emptyTerrariumBank(count)); setSource(`New empty ${count}-slot bank`); selectSlot(0);
    setMessage(`Started an empty ${count}-slot bank. Unfilled slots pass audio through.`); setError(null);
  };
  const change = (fn: (p: BankPreset) => BankPreset) => {
    setPresets((old) => old.map((p, i) => i === selected ? fn(p) : p));
    setMessage(null);
    setError(null);
  };
  const task = async (fn: () => Promise<void>) => {
    setBusy(true);
    setError(null);
    setMessage(null);
    try { await fn(); }
    catch (e) { setError((e as Error).message || String(e)); }
    finally { setBusy(false); }
  };

  useEffect(() => {
    const onMessage = async (event: MessageEvent) => {
      if ((event.origin && event.origin !== window.location.origin) || event.data?.type !== 't3k_oauth_callback') return;
      setBrowsing(false);
      const result = await handleOAuthCallbackFromPopup(publishableKey.trim(), REDIRECT_URI, event);
      if (!result) return;
      if (!result.ok) {
        if (result.error !== 'canceled') setError(`TONE3000 sign-in failed: ${result.error}`);
        return;
      }
      t3kClient.setTokens(result.tokens);
      if (result.canceled || !result.toneId) return;
      const { kind, slot } = remoteTarget.current;
      setBusy(true);
      setError(null);
      try {
        const tone = await t3kClient.getTone(result.toneId);
        const first = await t3kClient.listModels(result.toneId);
        const models = [...first.data];
        for (let page = 2; page <= first.total_pages; page++) {
          models.push(...(await t3kClient.listModels(result.toneId, page)).data);
        }
        const extension = kind === 'nam' ? /\.nam$/i : /\.wav$/i;
        const matching = models.filter((model) => extension.test(new URL(model.model_url, 'https://www.tone3000.com').pathname));
        if (!matching.length) throw new Error(`No ${kind === 'nam' ? 'A2 NAM captures' : 'WAV cab IRs'} were found in ${tone.title}.`);
        setRemoteChoice({ tone, kind, slot, models: matching });
        setRemoteIndex(0);
        setSelected(slot);
        setMessage(`Choose one of ${matching.length} ${kind === 'nam' ? 'NAM captures' : 'IRs'} from ${tone.title}.`);
      } catch (e) {
        setError((e as Error).message || 'Could not load the selected TONE3000 tone.');
      } finally {
        setBusy(false);
      }
    };
    window.addEventListener('message', onMessage);
    const channel = new BroadcastChannel('t3k_oauth');
    channel.onmessage = onMessage;
    return () => { window.removeEventListener('message', onMessage); channel.close(); };
  }, [publishableKey, t3kClient]);

  useEffect(() => {
    if (!browsing) return;
    const timer = setInterval(() => {
      if (popup.current?.closed) { setBrowsing(false); popup.current = null; }
    }, 500);
    return () => clearInterval(timer);
  }, [browsing]);

  const browseTone = async (kind: 'nam' | 'ir') => {
    if (!source) { setError('Import a bank or start an empty bank first.'); return; }
    if (!validPublishableKey) { setError('Enter a TONE3000 publishable key starting with t3k_pub_.'); return; }
    remoteTarget.current = { kind, slot: selected };
    setRemoteChoice(null);
    setArchiveChoice(null);
    setError(null);
    setMessage(null);
    setBrowsing(true);
    try {
      popup.current = await startOAuthPopup(publishableKey.trim(), REDIRECT_URI, {
        prompt: 'select_tone', format: kind === 'nam' ? 'nam' : 'ir',
        ...(kind === 'nam' ? { architecture: 2 } : {}), menubar: true, preview: true,
      });
      if (!popup.current) throw new Error('The browser blocked the TONE3000 popup. Allow popups for this page and try again.');
    } catch (e) {
      setBrowsing(false);
      setError((e as Error).message || 'Could not open TONE3000.');
    }
  };

  const loadRemoteModel = () => task(async () => {
    if (!remoteChoice) return;
    const { kind, slot, tone, models } = remoteChoice;
    const model = models[remoteIndex];
    const response = await t3kClient.fetchFile(model.model_url);
    if (!response.ok) throw new Error(`TONE3000 download failed: ${response.status}`);
    if (kind === 'nam') {
      const data = convertNamToNamb(JSON.parse(await response.text()), 0).data;
      validateA2LiteNamb(data);
      setPresets((old) => old.map((p, i) => i === slot ? {
        ...p, name: model.name.slice(0, 31) || tone.title.slice(0, 31), namb: data, namModelId: model.id,
      } : p));
    } else {
      const samples = await decodeWavChannel0At48k(await response.arrayBuffer());
      const ir = processIr(samples, 48000);
      if (!ir.length || !ir.every(Number.isFinite)) throw new Error('The IR has no valid samples.');
      setPresets((old) => old.map((p, i) => i === slot ? { ...p, ir, block2ModelId: model.id } : p));
    }
    setSelected(slot);
    setRemoteChoice(null);
    setMessage(`Loaded ${model.name} by @${tone.user.username} from TONE3000 into slot ${slot + 1}.`);
  });

  const importBank = (file: File) => task(async () => {
    const next = readTerrariumBank(new Uint8Array(await file.arrayBuffer()));
    setPresets(next);
    selectSlot(0);
    setSource(file.name);
    setMessage(`Imported ${next.filter(isFilled).length} of ${next.length} presets. Their model and IR data are preserved.`);
  });
  const loadNam = async (file: File) => {
    let data: Uint8Array;
    if (file.name.toLowerCase().endsWith('.namb')) {
      data = new Uint8Array(await file.arrayBuffer());
    } else if (file.name.toLowerCase().endsWith('.nam')) {
      data = convertNamToNamb(JSON.parse(await file.text()), 0).data;
    } else {
      throw new Error('Choose an A2-Lite .nam or .namb file.');
    }
    validateA2LiteNamb(data);
    const name = file.name.replace(/\.namb?$/i, '').slice(0, 31) || `Preset ${selected + 1}`;
    change((p) => ({ ...p, name, namb: data, namModelId: 0 }));
    setMessage(`Loaded ${file.name} into slot ${selected + 1}. ${preset.ir ? 'Existing cab IR retained.' : ''}`);
  };
  const loadIr = async (file: File) => {
    if (!preset.namb.length) throw new Error('Load a NAM into this slot before adding a cab IR.');
    if (!file.name.toLowerCase().endsWith('.wav')) throw new Error('Choose a WAV cabinet IR.');
    const samples = await decodeWavChannel0At48k(await file.arrayBuffer());
    const ir = processIr(samples, 48000);
    if (!ir.length || !ir.every(Number.isFinite)) throw new Error('The IR has no valid samples.');
    change((p) => ({ ...p, ir, block2ModelId: 0 }));
    setMessage(`Loaded ${file.name} as a ${ir.length}-tap cab IR.`);
  };
  const importToneFile = (file: File, kind: 'nam' | 'ir') => task(async () => {
    setArchiveChoice(null);
    setRemoteChoice(null);
    if (!file.name.toLowerCase().endsWith('.zip')) {
      await (kind === 'nam' ? loadNam(file) : loadIr(file));
      return;
    }
    const { entries } = await unzip(file);
    const matching = Object.values(entries).filter((entry) =>
      !entry.isDirectory && !entry.encrypted &&
      (kind === 'nam' ? /\.namb?$/i : /\.wav$/i).test(entry.name));
    if (!matching.length) throw new Error(`No ${kind === 'nam' ? '.nam or .namb captures' : '.wav cabinet IRs'} found in ${file.name}.`);
    matching.sort((a, b) => a.name.localeCompare(b.name));
    if (matching.length === 1) {
      const entry = matching[0];
      if (entry.size > 64 * 1024 * 1024) throw new Error('Archive member exceeds 64 MB.');
      const extracted = new File([await entry.arrayBuffer()], entry.name.split('/').pop() || entry.name);
      await (kind === 'nam' ? loadNam(extracted) : loadIr(extracted));
      return;
    }
    setArchiveChoice({ archive: file.name, kind, entries: matching });
    setArchiveIndex(0);
    setMessage(`Found ${matching.length} ${kind === 'nam' ? 'NAM captures' : 'cab IRs'} in ${file.name}. Choose one below.`);
  });
  const loadArchiveMember = () => task(async () => {
    if (!archiveChoice) return;
    const entry = archiveChoice.entries[archiveIndex];
    if (entry.size > 64 * 1024 * 1024) throw new Error('Archive member exceeds 64 MB.');
    const extracted = new File([await entry.arrayBuffer()], entry.name.split('/').pop() || entry.name);
    await (archiveChoice.kind === 'nam' ? loadNam(extracted) : loadIr(extracted));
    setArchiveChoice(null);
  });
  const exportBank = () => task(async () => {
    if (!source) throw new Error('Import a bank or start an empty bank first.');
    const image = bankImage(presets);
    downloadBank(image, presets.length);
    setMessage(`Downloaded ${image.length} bytes. Keep this file for your next swap.`);
  });
  const triggerDfu = () => task(async () => {
    await triggerDfuOverSerial();
    setMessage('DFU trigger sent. Wait for the Seed to reconnect, then select Flash bank.');
  });
  const flash = () => task(async () => {
    if (!source) throw new Error('Import a bank or start an empty bank first.');
    if (!filled) throw new Error('Load at least one NAM before flashing.');
    const image = bankImage(presets);
    downloadBank(image, presets.length); // Keep a copy: USB serial cannot read model data back.
    setFlashProgress('Connecting to Daisy DFU…');
    try {
      await flashBank(image, (done, total, phase) =>
        setFlashProgress(`${phase === 'erase' ? 'Erasing' : 'Writing'} ${Math.round(done / total * 100)}%`));
      setSource(`terrarium-${presets.length}-presets.bin (downloaded copy)`);
      setMessage('Bank flashed. The Seed is rebooting. Keep the downloaded copy for your next edit.');
    } finally {
      setFlashProgress(null);
    }
  });

  return (
    <div className="terrarium-app">
      <header className="terrarium-header">
        <div>
          <p className="label">Daisy Seed3 · PedalPCB Terrarium</p>
          <h1>tone3000_terrarium</h1>
          <p className="muted">Edit and flash a 16- or 32-preset bank. One A2-Lite NAM and an optional cab IR per slot.</p>
        </div>
        <span className="terrarium-count">{filled}/{presets.length} loaded</span>
      </header>

      {(error || message) && <div className={`banner ${error ? 'banner-error' : ''}`} role="status">{error || message}</div>}

      <main className="terrarium-layout">
        <section className="card terrarium-preset-panel">
          <div className="section-title"><span className="label">1 · Open a bank</span></div>
          <p className="muted">Import the bank file currently on your pedal to keep its other presets. The pedal cannot send the complete bank back over serial.</p>
          <div className="terrarium-actions">
            <button className="btn btn-primary" disabled={busy} onClick={() => bankInput.current?.click()}>Import bank</button>
            <button className="btn" disabled={busy} onClick={() => startEmptyBank(16)}>New 16-slot bank</button>
            <button className="btn" disabled={busy} onClick={() => startEmptyBank(32)}>New 32-slot bank</button>
          </div>
          <input ref={bankInput} hidden type="file" accept=".bin" onChange={(e) => {
            const file = e.target.files?.[0]; if (file) importBank(file); e.target.value = '';
          }} />
          <p className="terrarium-source">{source ? `Current source: ${source}` : 'Choose a bank to begin.'}</p>
          {source && presets.length === 16 && <button className="btn" disabled={busy} onClick={() => {
            setPresets((old) => [...old, ...emptyTerrariumBank(16)]);
            setMessage('Added 16 empty upper-bank slots. The original 16 presets are intact.');
          }}>Expand to 32 slots</button>}

          <div className="section-title terrarium-step"><span className="label">2 · Choose a slot</span></div>
          {presets.length === 32 && <button className={`terrarium-switch terrarium-bank-switch ${selected & 16 ? 'on' : ''}`}
            aria-pressed={!!(selected & 16)} onClick={() => selectSlot(selected ^ 16)}>
            <span>FS2 · BANK BIT 16</span><strong>{selected & 16 ? 'Upper · 17–32' : 'Lower · 1–16'}</strong>
          </button>}
          <div className="terrarium-switches" aria-label="Terrarium toggle switch bits">
            {BITS.map((bit, i) => <button key={bit} className={`terrarium-switch ${selected & bit ? 'on' : ''}`}
              aria-pressed={!!(selected & bit)} onClick={() => selectSlot(selected ^ bit)}>
              <span>SW{i + 1}</span><strong>{bit}</strong><span>{selected & bit ? 'ON' : 'OFF'}</span>
            </button>)}
          </div>
          <div className="terrarium-grid" aria-label={`${presets.length} preset slots`}>
            {presets.map((p, i) => <button key={i} className={`terrarium-slot ${selected === i ? 'selected' : ''}`}
              aria-pressed={selected === i} onClick={() => selectSlot(i)}>
              <span className="terrarium-slot-number">{String(i + 1).padStart(2, '0')} <small>{bits(i + 1)}</small></span>
              <span className="terrarium-slot-name">{isFilled(p) ? p.name : '(empty)'}</span>
              {p.ir && <span className="terrarium-ir-tag">IR</span>}
            </button>)}
          </div>
        </section>

        <section className="card terrarium-editor">
          <div className="section-title"><span className="label">3 · Edit slot {selected + 1} · {bits(selected + 1)}</span></div>
          {!source && <div className="terrarium-archive" role="status">
            <span>Import your current bank to keep its other presets, or start an empty bank above. Tone editing unlocks after either step.</span>
            <div className="terrarium-actions">
              <button className="btn btn-primary" disabled={busy} onClick={() => bankInput.current?.click()}>Import current bank</button>
            </div>
          </div>}
          <label className="terrarium-field">Preset name
            <input value={preset.name === '(empty)' ? '' : preset.name} maxLength={31} disabled={!source || busy}
              placeholder={`Preset ${selected + 1}`} onChange={(e) => change((p) => ({ ...p, name: e.target.value }))} />
          </label>
          <div className="terrarium-library">
            <a href="https://www.tone3000.com" target="_blank" rel="noopener noreferrer" className="terrarium-powered">Powered by TONE3000</a>
            <label className="terrarium-field">TONE3000 publishable key
              <input value={publishableKey} onChange={(e) => {
                if (e.target.value.trim().startsWith('t3k_cs_')) {
                  localStorage.removeItem('t3k_publishable_key');
                  setError('That is a secret key. Use the publishable key starting with t3k_pub_.');
                  return;
                }
                setPublishableKey(e.target.value);
                localStorage.setItem('t3k_publishable_key', e.target.value);
              }} placeholder="t3k_pub_…" autoComplete="off" spellCheck={false} />
            </label>
            <p className="terrarium-help">OAuth returns to <code>{REDIRECT_URI}</code>. TONE3000 allows localhost and 127.0.0.1 for local development. The publishable key stays in this browser; never enter a secret key here.</p>
          </div>
          <div className="terrarium-block">
            <div><span className="label">NAM · A2-Lite</span><p>{isFilled(preset) ? `${preset.namb.length} bytes loaded` : 'No capture loaded'}</p></div>
            <div className="terrarium-actions">
              <button className="btn" disabled={!source || busy} onClick={() => namInput.current?.click()}>{isFilled(preset) ? 'Replace NAM / ZIP' : 'Choose NAM / ZIP'}</button>
              <button className="btn" disabled={!source || busy || browsing || !validPublishableKey} onClick={() => browseTone('nam')}>Browse TONE3000</button>
            </div>
            <input ref={namInput} hidden type="file" accept=".nam,.namb,.zip" onChange={(e) => {
              const file = e.target.files?.[0]; if (file) importToneFile(file, 'nam'); e.target.value = '';
            }} />
          </div>
          <div className="terrarium-block">
            <div><span className="label">Cab IR · optional</span><p>{preset.ir ? `${preset.ir.length} taps loaded` : 'No separate cab IR'}</p></div>
            <div className="terrarium-actions">
              <button className="btn" disabled={!source || busy || !isFilled(preset)} onClick={() => irInput.current?.click()}>{preset.ir ? 'Replace IR / ZIP' : 'Choose IR / ZIP'}</button>
              <button className="btn" disabled={!source || busy || browsing || !isFilled(preset) || !validPublishableKey} onClick={() => browseTone('ir')}>Browse TONE3000 IRs</button>
            </div>
            <input ref={irInput} hidden type="file" accept=".wav,.zip,audio/wav" onChange={(e) => {
              const file = e.target.files?.[0]; if (file) importToneFile(file, 'ir'); e.target.value = '';
            }} />
          </div>
          {archiveChoice && <div className="terrarium-archive">
            <label htmlFor="archive-member">Choose {archiveChoice.kind === 'nam' ? 'a NAM capture' : 'a cab IR'} from {archiveChoice.archive}</label>
            <select id="archive-member" value={archiveIndex} onChange={(e) => setArchiveIndex(Number(e.target.value))}>
              {archiveChoice.entries.map((entry, index) => <option key={index} value={index}>{entry.name}</option>)}
            </select>
            <div className="terrarium-actions">
              <button className="btn btn-primary" disabled={busy} onClick={loadArchiveMember}>Load selected file</button>
              <button className="btn" disabled={busy} onClick={() => setArchiveChoice(null)}>Cancel</button>
            </div>
          </div>}
          {remoteChoice && <div className="terrarium-archive">
            <div><strong>{remoteChoice.tone.title}</strong> by @{remoteChoice.tone.user.username}
              {remoteChoice.tone.license && <span> · {remoteChoice.tone.license}</span>}
              {' · '}<a href={remoteChoice.tone.url} target="_blank" rel="noopener noreferrer">View on TONE3000</a>
            </div>
            <label htmlFor="remote-model">Choose {remoteChoice.kind === 'nam' ? 'an A2 capture' : 'a cab IR'} for slot {remoteChoice.slot + 1}</label>
            <select id="remote-model" value={remoteIndex} onChange={(e) => setRemoteIndex(Number(e.target.value))}>
              {remoteChoice.models.map((model, index) => <option key={model.id} value={index}>{model.name} ({model.size})</option>)}
            </select>
            <div className="terrarium-actions">
              <button className="btn btn-primary" disabled={busy} onClick={loadRemoteModel}>Load selected model</button>
              <button className="btn" disabled={busy} onClick={() => setRemoteChoice(null)}>Cancel</button>
            </div>
          </div>}
          <div className="terrarium-actions">
            <button className="btn" disabled={!source || busy || !preset.ir} onClick={() => change((p) => ({ ...p, ir: null, block2ModelId: 0 }))}>Remove IR</button>
            <button className="btn" disabled={!source || busy || !isFilled(preset)} onClick={() => change(() => ({
              name: '(empty)', namb: new Uint8Array(0), namb2: null, ir: null, namModelId: 0, block2ModelId: 0,
            }))}>Clear slot</button>
          </div>

          <div className="section-title terrarium-step"><span className="label">4 · Save or flash</span></div>
          <p className="muted">The bank is rebuilt as one image. A 32-slot bank needs the FS2 bank firmware to reach slots 17–32. Save a copy for the next edit.</p>
          <div className="terrarium-actions">
            <button className="btn" disabled={!source || busy} onClick={exportBank}>Download bank</button>
            <button className="btn" disabled={!source || busy || !isWebSerialSupported()} onClick={triggerDfu}>Send DFU trigger</button>
            <button className="btn btn-primary" disabled={!source || !filled || busy || !isWebUsbSupported()} onClick={flash}>Flash bank</button>
          </div>
          {flashProgress && <p className="terrarium-progress" role="status">{flashProgress}</p>}
          <p className="terrarium-help">Use Chrome or Edge on localhost or HTTPS for WebUSB. You can also put the Seed in Daisy DFU mode manually before selecting Flash bank.</p>
        </section>
      </main>
    </div>
  );
}
