// node table.mjs show <val> file...      median over launches of every figure, one table per octave
// node table.mjs twins file...           gaps between a variant and its twin, per case and octave, and per launch
// node table.mjs tune file...            rule 1: each step of load or growth against the one before
// node table.mjs score file...           rules 2, 3 and 4: S, M and the worst cells
// node table.mjs tiny <val> file...      rule 5: each limit against scan_0
// node table.mjs ops file...             rules 7 and 8: every way, and its loss against the best way of that variant
import fs from 'fs';
const [mode, ...rest] = process.argv.slice(2);
const val = ['show', 'tiny'].includes(mode) ? rest.shift() : null;
const F = new Map(), perLaunch = [];
for (const f of rest) {
  const one = new Map();
  for (const l of fs.readFileSync(f, 'utf8').split(/\r?\n/)) {
    const p = l.split(',');
    if (p[0] !== 'sum') continue;
    const k = p.slice(1, 5).join('|');
    one.set(k, +p[5]);
    if (!F.has(k)) F.set(k, []);
    F.get(k).push(+p[5]);
  }
  perLaunch.push([f, one]);
}
const med = a => { const s = [...a].sort((x, y) => x - y); return s[s.length >> 1]; };
const at = (v, c, o, n) => { const a = F.get([v, c, o, n].join('|')); return a && med(a); };
const geo = a => Math.exp(a.reduce((s, x) => s + Math.log(x), 0) / a.length);
const uniq = i => [...new Set([...F.keys()].map(k => k.split('|')[i]))];
const [vals, cases, octs, names] = [0, 1, 2, 3].map(uniq);
const pct = x => (x >= 0 ? '+' : '') + (100 * x).toFixed(1) + '%';
/// Noise of a cell: the largest twin gap, at least 5%.
const noise = (v, c, o) => Math.max(0.05, ...names.filter(n => n.includes('#again')).map(n => {
  const a = at(v, c, o, n), b = at(v, c, o, n.replace('#again', '')); return a && b ? Math.abs(Math.log(a / b)) : 0; }));
const fmt = x => x === undefined ? '-' : x >= 1000 ? (x / 1000).toFixed(1) + 'k' : x.toFixed(x < 1 ? 3 : x < 10 ? 2 : 1);
const table = (head, rows) => { for (const r of [head, ...rows]) console.log(r[0].padEnd(30) + r.slice(1).map(x => String(x).padStart(11)).join('')); };

if (mode === 'show') for (const o of octs) {
  const cs = cases.filter(c => names.some(n => at(val, c, o, n) !== undefined)); if (!cs.length) continue;
  console.log(`\n${val} ${o}`); table(['', ...cs], names.filter(n => cs.some(c => at(val, c, o, n) !== undefined)).map(n => [n, ...cs.map(c => fmt(at(val, c, o, n)))]));
}
if (mode === 'twins') {
  for (const v of vals) for (const o of octs) {
    const g = cases.map(c => [noise(v, c, o), c]).filter(x => x[0] > 0.05).sort((a, b) => b[0] - a[0]);
    if (g.length) console.log(v, o, g.slice(0, 6).map(([x, c]) => `${c} ${pct(x)}`).join(', '));
  }
  for (const [f, one] of perLaunch) {
    let big = 0, all = 0;
    for (const [k, x] of one) if (k.includes('#again')) { const y = one.get(k.replace('#again', '')); if (y) { all++; if (Math.abs(Math.log(x / y)) > 0.30) { big++; console.log('  over 30%:', f, k, pct(x / y - 1)); } } }
    console.log(f, `${big} of ${all} twin cells over 30%`);
  }
}
const TIME = ['hit', 'miss', 'half', 'dedup', 'build', 'churn', 'drain'];
if (mode === 'tune') {
  const step = (a, b) => {
    const cells = [], mem = [];
    for (const o of octs) {
      const m = [a, b].map(n => at('tune', 'mem_live', o, n)); if (m[0] && m[1] && !(o === '2m' && a.startsWith('20@')) && ['1k', '32k', '2m'].includes(o)) mem.push(m[1] / m[0]);
      for (const c of ['hit', 'miss', 'build', 'churn']) { const [x, y] = [a, b].map(n => at('tune', c, o, n)); if (x && y) cells.push([y / x, c + ' ' + o, noise('tune', c, o)]); }
    }
    const t = geo(cells.map(c => c[0])), m = geo(mem);
    const bad = cells.filter(c => c[0] > 1.1 + c[2]).map(c => `${c[1]} ${pct(c[0] - 1)} (noise ${pct(c[2])})`);
    console.log(`${a} -> ${b}`.padEnd(32), 'time', pct(t - 1).padStart(7), ' memory', pct(m - 1).padStart(7), ' ', 1 - m >= t - 1 && !bad.length ? 'TAKE' : 'STOP', bad.join('; '));
    console.log('    ' + cells.map(c => `${c[1]} ${pct(c[0] - 1)}`).join(', '));
  };
  for (const [a, b] of [['12@9', '12@10'], ['12@10', '12@11'], ['15@12', '15@13'], ['15@13', '15@14'], ['packed@12', 'packed@13'], ['packed@13', 'packed@14'],
    ['20@16', '20@17'], ['20@17', '20@18'], ['15@13', '15@13_grow125'], ['15@13', '15@13_grow200']]) step(a, b);
}
if (mode === 'score') {
  const score = (n, base) => {
    const t = [], m = [], bad = [];
    for (const v of ['u64', 'u32']) for (const o of octs) {
      for (const c of TIME) { const [x, y] = [at(v, c, o, base), at(v, c, o, n)]; if (!x || !y) continue; t.push(y / x); const e = noise(v, c, o); if (y / x > 1.1 + e) bad.push(`${v} ${c} ${o} ${pct(y / x - 1)}`); }
      if (o !== '64') { const [x, y] = [at(v, 'mem_live', o, base), at(v, 'mem_live', o, n)]; if (x && y) m.push(y / x); }
    }
    return { S: geo(t), M: geo(m), bad, cells: t.length };
  };
  for (const base of ['split_12', 'map_bool', 'hashbrown_aes', 'split_15', 'split_20_15', 'packed_15']) {
    console.log(`\nagainst ${base}: S time, M memory, S x M; cells over 10% + noise slower`);
    for (const n of names.filter(n => !n.includes('/') && !n.startsWith('scan') && at('u64', 'hit', '1k', n))) {
      const s = score(n, base);
      console.log(n.padEnd(22), s.S.toFixed(3), s.M.toFixed(3), (s.S * s.M).toFixed(3), ` ${s.bad.length} of ${s.cells}`, base === 'split_12' || n.startsWith('split') || n === 'packed_15' ? s.bad.slice(0, 12).join(', ') : '');
    }
  }
  console.log('\nS of hashbrown_aes against split_12 in each bench launch');
  for (const [f, one] of perLaunch) {
    const r = []; for (const v of ['u64', 'u32']) for (const o of octs) for (const c of TIME) { const [x, y] = ['split_12', 'hashbrown_aes'].map(n => one.get([v, c, o, n].join('|'))); if (x && y) r.push(y / x); }
    if (r.length) console.log(f, geo(r).toFixed(3));
  }
}
if (mode === 'tiny') for (const c of ['hit', 'miss', 'build', 'mem_per_set']) {
  const os = octs.filter(o => o.startsWith('tiny'));
  console.log(`\n${val} ${c}` + (c === 'mem_per_set' ? ' (bytes)' : ' (ns), noise ' + os.map(o => pct(noise(val, c, o))).join(' ')));
  table(['', ...os], names.filter(n => at(val, c, os[0], n) !== undefined).map(n => [n, ...os.map(o => fmt(at(val, c, o, n)))]));
}
if (mode === 'ops') for (const c of cases.filter(c => c.includes(' '))) {
  const os = octs.filter(o => names.some(n => at('u64', c, o, n) !== undefined));
  console.log(`\n${c}: ns per item of the larger set, and loss against that variant's best way`);
  table(['', ...os.flatMap(o => [o, ''])], names.filter(n => os.some(o => at('u64', c, o, n) !== undefined)).map(n => {
    const family = n.split('/')[0];
    return [n, ...os.flatMap(o => { const x = at('u64', c, o, n), best = Math.min(...names.filter(m => m.split('/')[0] === family).map(m => at('u64', c, o, m) ?? Infinity)); return [fmt(x), x === best ? 'best' : pct(x / best - 1)]; })];
  }));
  console.log('noise', os.map(o => `${o} ${pct(noise('u64', c, o))}`).join('  '));
}
