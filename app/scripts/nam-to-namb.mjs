// Command-line bridge to the same .nam converter used by the web app.
// Run with: node --experimental-strip-types app/scripts/nam-to-namb.mjs FILE [SLIM]
import { readFileSync } from 'node:fs';
import { convertNamToNamb } from '../src/lib/namb.ts';

try {
  const [path, slimText = '0'] = process.argv.slice(2);
  if (!path) throw new Error('missing .nam file');
  const slim = Number(slimText);
  if (!Number.isFinite(slim)) throw new Error('slim factor must be finite');
  const model = JSON.parse(readFileSync(path, 'utf8'));
  const result = convertNamToNamb(model, slim);
  process.stdout.write(result.data);
} catch (error) {
  process.stderr.write(`error: ${error.message}\n`);
  process.exitCode = 1;
}
