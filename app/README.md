# tone3000_terrarium web editor

The web app edits and flashes a **16- or 32-slot Terrarium preset bank**. Each slot
contains one 48 kHz A2-Lite NAM capture and optionally a cabinet IR. The
four on-screen switch buttons use the same 8, 4, 2, 1 bit order as the
Terrarium's toggle switches. In a 32-slot bank, the FS2 button selects the
upper bit, matching the `make FS2_BANK=1` firmware. The default firmware uses
FS2 to toggle cab IR and can reach only slots 1–16.

The editor works with local `.nam`, `.namb`, `.wav`, `.zip`, and bank `.bin`
files. It can also open the TONE3000 tone picker and download a selected
capture or IR after sign-in. Local file editing does not require sign-in.
Audio preview is not yet connected to this editor.

## Run locally

Install Node.js 22 or newer, then from the repository root:

```bash
cd app
npm ci
npm run dev
```

Open `http://localhost:3001` in Chrome or Edge. WebUSB and Web Serial need
localhost or HTTPS. `npm run build` runs the TypeScript check and produces a
static build in `app/dist/`. GitHub Actions runs that build on changes to the
app; this fork does not deploy the editor to a hosted site yet.

## Choose from TONE3000

Create a **publishable key** in your TONE3000 account settings, as described in
the [TONE3000 API guide](https://www.tone3000.com/api), and enter it in the
editor. The publishable key identifies this editor during OAuth sign-in; it
does not grant account access on its own. When entered in the editor, the key
is saved in this browser's local storage. Do not enter a TONE3000 secret key.
The editor shows the redirect URI it sends. TONE3000 always allows
`http://localhost` and `http://127.0.0.1` for local development; you do not
need to register either one. If you configure an allowlist for a deployed
editor, add that editor's exact redirect URI.

After importing a bank and selecting a slot, choose **Browse TONE3000** for
a NAM or **Browse TONE3000 IRs** for a cab IR. Sign in in the TONE3000 popup,
pick a tone, then choose one of its A2 captures or WAV IRs in the editor. The
editor downloads and validates the selected file before changing that slot;
other slots stay intact. A NAM must fit the pedal's 48 kHz A2-Lite format.
The creator and license are shown with the tone selection. Save the resulting
bank `.bin` after editing.

## Edit a bank

1. Select **Import bank** and open the `.bin` file last flashed to your pedal.
   The editor validates its 16 or 32 entries and preserves each NAM and IR
   payload. The original Terrarium bank is kept locally, not published here.
   **New 16-slot bank** or **New 32-slot bank** creates empty slots, which pass
   audio through. To keep an existing 16-slot bank, import it and select
   **Expand to 32 slots**; the original slots remain intact.
2. Click a slot in the grid or use the switch buttons. For 16 slots, the
   displayed bits match the toggles: slot 1 is `0000`, slot 9 is `1000`, and
   slot 16 is `1111`. For 32 slots, FS2 adds a leading bit: slot 17 is `10000`
   and slot 32 is `11111`.
3. Change the name or load a `.nam`, `.namb`, or ZIP containing captures. If
   the ZIP has several captures, choose one from the list. `.nam` files are
   converted to A2-Lite in the browser. A capture must pass the same 48 kHz,
   A2-Lite shape, and CRC checks used for bank import. Replacing a NAM keeps
   that slot's current IR; select **Remove IR** if the new capture includes
   its own cab.
4. Select a `.wav` file or a ZIP containing WAV files to add or replace a cab
   IR. Choose one WAV if the archive contains several. The browser resamples it
   to 48 kHz, converts it to minimum phase, and limits it to 4096 taps.
5. Select **Download bank** to keep the rebuilt image. The editor checks the
   full bank before downloading it. Use that file as the starting point for
   your next edit.

Imported bank entries with no TONE3000 model ID remain intact. The editor
does not need to re-download their captures. The pedal's USB serial command
reports names and IDs, but cannot return the full model data, so keep a local
copy of the bank you flash.

## Flash

Connect the running pedal over USB. Select **Send DFU trigger** to reboot it
into Daisy DFU mode, then select **Flash bank** and choose the Daisy DFU
device in the browser prompt. You can also put the Seed in Daisy DFU mode
manually and select **Flash bank** directly. The editor downloads a bank copy
before flashing, then writes the bank at `0x90600000`. The firmware at
`0x90040000` stays in place.

Install the FS2 bank firmware to select slots 17–32. A 32-slot bank also works
with the default FS2 cab IR firmware, but only its first 16 slots are reachable.

The firmware image is installed separately from the command line; see the
[main README](../README.md#flashing). The hosted
[TONE3000 app](https://www.tone3000.com/diy-pedal/app) still targets the
upstream four-preset pedal.

## Code

- `src/TerrariumApp.tsx` and `src/terrarium.css`: 16/32-slot editor and switch UI.
- `src/lib/terrarium-bank.ts`: imported bank and A2-Lite capture validation.
- `src/lib/bank.ts` and `src/lib/namb.ts`: bank builder, IR processing, and
  `.nam` conversion shared with the original app.
- `src/lib/webdfu.ts` and `src/lib/serial.ts`: browser DFU flashing and the
  serial DFU trigger.
- `src/tone3000-client.ts` and `src/tone3000-callback.ts`: OAuth tone picker,
  model download, and popup callback.
- `src/App.tsx` and other original components: inherited four-preset app,
  currently not launched.
