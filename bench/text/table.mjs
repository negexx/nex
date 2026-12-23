// Median of the launches for every cell, best first, with the spread between launches.
import fs from 'fs';
const cells = new Map();
for (const k of [1, 2, 3]) for (const l of fs.readFileSync(`${process.argv[2]}.${k}.csv`, 'utf8').split(/\r?\n/)) {
  const [g, c, v, unit, med] = l.split(',');
  if (!unit) continue;
  const key = `${g}/${c} [${unit}]`;
  if (!cells.has(key)) cells.set(key, new Map());
  const m = cells.get(key);
  if (!m.has(v)) m.set(v, []);
  m.get(v).push(+med);
}
for (const [key, m] of cells) {
  console.log(key);
  const rows = [...m].map(([v, x]) => { x.sort((a, b) => a - b); const mid = x[x.length >> 1]; return [v, mid, mid ? (x.at(-1) - x[0]) / mid * 100 : 0]; }).sort((a, b) => a[1] - b[1]);
  for (const [v, mid, s] of rows) console.log(`  ${v.padEnd(26)}${mid.toFixed(2).padStart(14)}   ${(rows[0][1] ? mid / rows[0][1] : 1).toFixed(2)}x   +-${s.toFixed(0)}%`);
}
