// Medians over launches, the comparison tables, and the decision rule stated in pqbench.rs.
import { readFileSync } from 'node:fs';
const raw = new Map();
for (const line of readFileSync(process.argv[2], 'utf8').trim().split(/\r?\n/).slice(1)) {
  const [, impl, kase, bytes, n, value, unit] = line.split(',');
  const key = [impl, kase, bytes, n, unit].join();
  if (!raw.has(key)) raw.set(key, []);
  raw.get(key).push(Number(value));
}
const v = new Map();
for (const [key, xs] of raw) {
  xs.sort((a, b) => a - b);
  v.set(key, (xs[(xs.length - 1) >> 1] + xs[xs.length >> 1]) / 2);
}
// Sizes sit on powers of two, where one entry more doubles the capacity. `smooth_bytes` removes
// that accident: peak entries x bytes per entry x 2.16 (capacity / length averages 1.44 under
// doubling, and old + new is 1.5 capacities) + the caller's table.
for (const [key, entries] of [...v]) {
  const [impl, kase, bytes, n, unit] = key.split(',');
  if (unit !== 'peak_entries') continue;
  const handle = impl.startsWith('handle');
  const entry = +bytes + (handle ? (impl.endsWith('pairs') ? 24 : 20) : 8);
  const ids = +n + 6 * Math.floor(Math.sqrt(+n)) + 8;
  let table = kase === 'cancel0' ? 0 : ids * (handle ? 8 : 4);
  if (kase.startsWith('dijkstra')) table = handle ? 8 * n : 0;
  v.set([impl, kase, bytes, n, 'smooth_bytes'].join(), entries * entry * 2.16 + table);
}
const geo = xs => Math.exp(xs.reduce((s, x) => s + Math.log(x), 0) / xs.length);
for (const unit of ['ns', 'peak_bytes', 'smooth_bytes']) {
  const cells = new Map();
  for (const [key, x] of v) {
    const [impl, kase, bytes, n, u] = key.split(',');
    if (u !== unit) continue;
    const cell = `${kase.padEnd(19)} V=${bytes.padEnd(2)} n=${n.padEnd(7)}`;
    cells.set(cell, `${cells.get(cell) ?? ''}  ${impl} ${unit === 'ns' ? x.toFixed(1) : Math.round(x)}`);
  }
  if (cells.size) console.log(`\n== ${unit}`);
  for (const [cell, row] of cells) console.log(cell + row);
}
const arity4 = s => [...v].filter(([k]) => k.startsWith(`${s}4,`) && k.endsWith(',ns')).map(([, x]) => x);
let stores = ['split', 'pairs'];
console.log();
if (arity4('split').length) {
  const [s, p] = stores.map(x => geo(arity4(x)));
  stores = [s <= p ? 'split' : 'pairs'];
  console.log(`storage for the rule: ${stores[0]} (split ${s.toFixed(1)} ns, pairs ${p.toFixed(1)} ns)`);
}
const cells = ['cancel50', 'cancel90', 'timeout90'].flatMap(c => [8, 64].flatMap(b =>
  [4096, 262144, 2097152].map(n => `${c},${b},${n}`))).filter(c => v.has(`lazy_split,${c},peak_bytes`));
for (const store of stores) for (const base of ['lazy', 'purge']) {
  // handle over base, so below 1 is better for handles
  const ratio = u => geo(cells.map(c => v.get(`handle_${store},${c},${u}`) / v.get(`${base}_${store},${c},${u}`)));
  const [memory, smooth] = [ratio('peak_bytes'), ratio('smooth_bytes')];
  let text = `${store}, handles vs ${base}, ${cells.length} cells: peak memory ${memory.toFixed(2)}x (${smooth.toFixed(2)}x without rounding)`;
  if (v.has(`lazy_${store},${cells[0]},ns`)) {
    const speed = 1 / ratio('ns');
    text += `, speed ${speed.toFixed(2)}x: ${speed >= 1.5 || memory <= 0.6 ? 'PASS' : 'FAIL'}`;
    if (speed < 1.5 && (memory <= 0.6) !== (smooth <= 0.6)) text += ' (rounding decides this; say so)';
  }
  console.log(text);
}
