// largest gap between twins, and between launches, per value type and octave
import fs from 'fs';
for(const val of ['u64','v64','str']){ const m={}; for(const i of [1,2,3]) for(const l of fs.readFileSync(`full.${val}.${i}.csv`,'utf8').split(/\r?\n/)){const p=l.split(','); if(p[0]==='sum') (m[p[3]+'|'+p[2]+'|'+p[4]]??=[]).push(+p[5]);}
 const med=a=>[...a].sort((x,y)=>x-y)[1], out={};
 for(const k in m) if(k.endsWith('#again')){const [o,c]=k.split('|'); const d=Math.abs(med(m[k])/med(m[k.replace('#again','')])-1); (out[o]??=[]).push([d,c+' '+k.split('|')[2]]);}
 for(const o in out){out[o].sort((a,b)=>b[0]-a[0]); console.log(val,o,'twins differ by',out[o].slice(0,4).map(x=>(100*x[0]).toFixed(0)+'% '+x[1]).join('; '));}}
