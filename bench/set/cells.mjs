import fs from 'fs';
const L=[0,1,2].map(i=>{const m=new Map();for(const l of fs.readFileSync(`bench.${i}.csv`,'utf8').split(/\r?\n/)){const p=l.split(',');if(p[0]==='sum')m.set(p.slice(1,5).join('|'),+p[5]);}return m;});
const at=k=>{const a=L.map(m=>m.get(k));return a.includes(undefined)?undefined:a.sort((x,y)=>x-y)[1];};
const O=['64','1k','32k','256k','2m'];
for(const [a,b] of [['split_12','hashbrown_aes'],['split_12','hashbrown_sip'],['split_20_15','split_12'],['split_15','split_12'],['split_12','map_bool']]) for(const v of ['u64','u32','str']) { console.log(a,'over',b,v);
 for(const c of ['hit','miss','half','dedup','intern','build','reserve','churn','drain','iterate','slowest']) { const r=O.map(o=>{const x=at([v,c,o,a].join('|')),y=at([v,c,o,b].join('|'));
   const N=Math.max(.05,...['hashbrown_aes','split_20_15'].map(t=>{const p=at([v,c,o,t].join('|')),q=at([v,c,o,t+'#again'].join('|'));return p&&q?Math.max(p/q,q/p)-1:0;}));
   return x&&y?(x/y).toFixed(2)+(x/y>1.1+N?'*':' '):'  -  ';}); if(r.some(x=>x.trim()!='-')) console.log('  ',c.padEnd(8),r.join('  ')); } }
