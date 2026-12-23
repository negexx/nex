import fs from 'fs';
const T=['hit','miss','half','dedup','build','churn','drain'], L=[0,1,2].map(i=>{const m=new Map();for(const l of fs.readFileSync(`bench.${i}.csv`,'utf8').split(/\r?\n/)){const p=l.split(',');if(p[0]==='sum')m.set(p.slice(1,5).join('|'),+p[5]);}return m;});
const med=a=>[...a].sort((x,y)=>x-y)[1], geo=a=>Math.exp(a.reduce((s,x)=>s+Math.log(x),0)/a.length);
const at=(k)=>{const a=L.map(m=>m.get(k)); return a.includes(undefined)?undefined:med(a);};
const O=['64','1k','32k','256k','2m'];
for(const n of ['direct','flat_tags','split_15','split_20_15','hashbrown_aes','hashbrown_sip','map_bool']){
 const cells=(f,v,c)=>O.flatMap(o=>{const a=f([v,c,o,n].join('|')),b=f([v,c,o,'split_12'].join('|'));return a&&b?[a/b]:[]});
 console.log(n.padEnd(14),'per launch',L.map(m=>geo(['u64','u32'].flatMap(v=>T.flatMap(c=>cells(k=>m.get(k),v,c)))).toFixed(3)).join(' '),'| by case',T.map(c=>c+' '+geo(['u64','u32'].flatMap(v=>cells(at,v,c))).toFixed(2)).join(' '),'| u64',geo(T.flatMap(c=>cells(at,'u64',c))).toFixed(3),'u32',geo(T.flatMap(c=>cells(at,'u32',c))).toFixed(3));}
const S=['hit','miss','half','intern','build','churn','drain'];
for(const n of ['flat_tags','split_20_15','split_20_15_bare','hashbrown_aes','hashbrown_sip','map_bool']) console.log('str',n.padEnd(17),'time/split_12',geo(S.flatMap(c=>O.flatMap(o=>{const a=at(['str',c,o,n].join('|')),b=at(['str',c,o,'split_12'].join('|'));return a&&b?[a/b]:[]}))).toFixed(3),S.map(c=>c+' '+geo(O.flatMap(o=>{const a=at(['str',c,o,n].join('|')),b=at(['str',c,o,'split_12'].join('|'));return a&&b?[a/b]:[]})).toFixed(2)).join(' '));
