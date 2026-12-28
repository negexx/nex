// Compares two builds of nex, byte for byte (docs/specs/2026-12-26-slice-6-refactor.md, The proof
// of the same result):
//   node bench/compiler/compare.mjs <reference exe> <candidate exe> small|full [--control] [--dump]
// Exit status 0 only when every run is equal, ended in 0 or in 1 with something printed, and no
// run is missing; 1 when not, 2 for wrong usage.
//   small      the conformance corpus, inputs/, and every generated shape at three small sizes
//   full       small, the baseline programs and the three worst cases
//   --control  flips one byte of one candidate output: 0 only when that run alone is reported
//   --dump     the executables are builds of nex_dump: one run for each input but the worst cases
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { baseline, generator, genericNames, worstNames } from './generics.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const kForms = [[], ['--json'], ...['interface', 'deps', 'cfg', 'instances', 'ir'].map(f => [`--emit=${f}`])];
const kWorstForms = [[], ['--json']];
const kSizes = [1, 7, 40];
// The runs of each size with the inputs of 765a180. Another number means that inputs were lost or
// added. Where they were added on purpose, change the number with them.
const kRuns = { small: 3486, full: 3576 };
const kDumpRuns = { small: 498, full: 510 };
const kShown = 40;

function usage() {
  console.error('usage: node compare.mjs <reference exe> <candidate exe> small|full [--control] [--dump]');
  process.exit(2);
}

const flags = process.argv.slice(2).filter(a => a.startsWith('--'));
const [reference, candidate, size, ...rest] = process.argv.slice(2).filter(a => !a.startsWith('--'));
const control = flags.includes('--control');
const dump = flags.includes('--dump');
if (rest.length || !['small', 'full'].includes(size) || flags.some(f => !['--control', '--dump'].includes(f))) usage();
const exes = [reference, candidate].map(exe => path.resolve(exe));
for (const exe of exes) {
  if (!fs.existsSync(exe)) {
    console.error(`no such executable: ${exe}`);
    process.exit(2);
  }
}

// The .nex files under a folder of the repository, in order, as paths from its root.
const files = folder => fs.readdirSync(path.join(root, folder), { recursive: true, withFileTypes: true })
  .filter(e => e.isFile() && e.name.endsWith('.nex'))
  .map(e => path.relative(root, path.join(e.parentPath, e.name)).replaceAll('\\', '/')).sort();

function gather(programs) {
  const corpus = files('tests/conformance');
  const packages = [...new Set(corpus.filter(f => f.includes('/src/')).map(f => f.slice(0, f.indexOf('/src/'))))];
  const errors = files('bench/compiler/inputs');
  const shapes = [...programs.names, ...genericNames];
  console.log(`inputs: ${corpus.length} corpus files, ${packages.length} corpus packages, ${errors.length} of inputs/, `
    + `${shapes.length} shapes at sizes ${kSizes.join(', ')}${size === 'full' ? `, ${baseline.length} baseline, ${dump ? 0 : worstNames.length} worst` : ''}`);
  const inputs = [...corpus, ...packages, ...errors].map(at => ({ name: at, at }));
  const add = (name, at, forms) => inputs.push({ name, at, forms });
  for (const shape of shapes) for (const n of kSizes) add(`${shape}:${n}`, programs.make(shape, n));
  if (size === 'full') {
    for (const [shape, n] of baseline) add(`${shape}:${n}`, programs.make(shape, n));
    if (!dump) for (const name of worstNames) add(`worst:${name}`, programs.worst(name), kWorstForms);
  }
  return inputs;
}

const run = (exe, args) => new Promise((resolve, reject) => {
  const child = spawn(exe, args, { cwd: root, stdio: ['ignore', 'pipe', 'pipe'] });
  const out = [];
  const err = [];
  child.stdout.on('data', part => out.push(part));
  child.stderr.on('data', part => err.push(part));
  child.on('error', reject);
  child.on('close', (status, signal) => resolve({ status: status ?? signal, stdout: Buffer.concat(out), stderr: Buffer.concat(err) }));
});

// Whether a run ended as nex and nex_dump do: accepted, or refused with a reason printed. Two builds
// that crash alike, or two programs that do nothing, prove nothing by being equal.
const ended = ({ status, stdout, stderr }) => status === 0 || (status === 1 && stdout.length + stderr.length > 0);

// What differs between two results, or an empty text.
function difference(one, other) {
  const parts = one.status === other.status ? [] : [`exit ${one.status} -> ${other.status}`];
  for (const stream of ['stdout', 'stderr']) {
    const [a, b] = [one[stream], other[stream]];
    if (a.equals(b)) continue;
    let at = 0;
    while (at < a.length && at < b.length && a[at] === b[at]) ++at;
    parts.push(`${stream} at byte ${at} (${a.length} -> ${b.length} bytes)`);
  }
  return parts.join(', ');
}

// Changes one byte in the middle of an output that is not empty; false when there is none.
function flip(result) {
  const bytes = result.stdout.length ? result.stdout : result.stderr;
  if (!bytes.length) return false;
  bytes[bytes.length >> 1] ^= 1;
  return true;
}

async function compare(inputs) {
  const runs = inputs.flatMap(({ name, at, forms }) => dump
    ? [{ name, args: [at] }]
    : (forms ?? kForms).map(form => ({ name: [name, ...form].join(' '), args: ['check', ...form, at] })));
  const expected = (dump ? kDumpRuns : kRuns)[size];
  if (runs.length !== expected) throw new Error(`the inputs give ${runs.length} runs, not the ${expected} expected`);
  const differing = [];
  const failed = [];
  const statuses = {};
  let flipped;
  let done = 0;
  for (const { name, args } of runs) {
    const [one, other] = await Promise.all(exes.map(exe => run(exe, args)));
    if (![one, other].every(ended)) {
      failed.push(name);
      if (failed.length <= kShown) console.log(`FAILED ${name}: exit ${one.status} and ${other.status}`);
    }
    if (control && !flipped && done >= runs.length >> 1 && flip(other)) flipped = name;
    ++done;
    statuses[one.status] = (statuses[one.status] ?? 0) + 1;
    const what = difference(one, other);
    if (what) {
      differing.push(name);
      if (differing.length <= kShown) console.log(`DIFFERENT ${name}: ${what}`);
    }
  }
  console.log(`runs: ${done} of ${expected} expected; reference exit codes: ${JSON.stringify(statuses)}`);
  console.log(`different: ${differing.length}; failed: ${failed.length}`);
  if (done !== expected || failed.length) return false;
  if (!control) return differing.length === 0;
  const caught = flipped !== undefined && differing.length === 1 && differing[0] === flipped;
  console.log(`control: one byte flipped in "${flipped}": ${caught ? 'that run alone was reported' : 'NOT reported as the only one'}`);
  return caught;
}

const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'nex-compare-'));
try {
  process.exitCode = await compare(gather(await generator(folder))) ? 0 : 1;
} catch (error) {
  console.error(`compare: ${error.message}`);
  process.exitCode = 1;
} finally {
  fs.rmSync(folder, { recursive: true, force: true });
}
