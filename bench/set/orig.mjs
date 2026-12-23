import fs from 'fs'; import crypto from 'crypto';
const now=fs.readFileSync('main.rs','utf8'), cut=s=>s.slice(s.indexOf('DECISION RULES'),s.indexOf('#![allow(clippy::all)]'));
let n=0;
for(const l of fs.readFileSync(process.argv[2],'utf8').split('\n')){ if(!l.includes('DECISION RULES')) continue; let j; try{j=JSON.parse(l)}catch{continue}
 for(const c of (Array.isArray(j.message?.content)?j.message.content:[])) if(c.type==='tool_use'&&c.name==='Write'&&/main\.rs$/.test(c.input.file_path||'')){ n++; const t=c.input.content; console.log(j.timestamp,'sha',crypto.createHash('sha256').update(t).digest('hex').slice(0,12),'rules equal to now:',cut(t)===cut(now)); if(cut(t)!==cut(now)){const a=cut(t).split('\n'),b=cut(now).split('\n'); a.filter(x=>!b.includes(x)).forEach(x=>console.log('-',x)); b.filter(x=>!a.includes(x)).forEach(x=>console.log('+',x));}}}
console.log('writes found',n);
