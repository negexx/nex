// node table.mjs <geo|worst> <val> file...   median over files of each variant's figure, one row per variant
import fs from 'fs';
const [which,val,...files]=process.argv.slice(2), m={}, cases=[], octs=[], names=[];
for(const f of files) for(const l of fs.readFileSync(f,'utf8').split(/\r?\n/)){ const p=l.split(','); if(p[0]!=='sum'||p[1]!==val) continue;
 const [,,c0,o,v,g,w]=p; const c=c0.replace('_by_one',''); for(const [a,x] of [[cases,c],[octs,o],[names,v]]) if(!a.includes(x)) a.push(x);
 (m[[c,o,v]]??=[]).push(+(which==='geo'?g:w)); }
const med=a=>a?.sort((x,y)=>x-y)[a.length>>1];
for(const o of octs){ console.log('\n'+val+' '+o+' '+which); console.log('variant'.padEnd(24)+cases.map(c=>c.replace('mem_','m_').replace('churn_','ch_').slice(0,9).padStart(10)).join(''));
 for(const v of names) console.log(v.padEnd(24)+cases.map(c=>{const x=med(m[[c,o,v]]); return (x===undefined?'-':x>=1000?(x/1000).toFixed(0)+'k':x.toFixed(x<10?2:1)).padStart(10)}).join('')); }
