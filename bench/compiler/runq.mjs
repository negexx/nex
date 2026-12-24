// node run.mjs out.jsonl reps shape:n,n,n ...
import {make} from './gen.mjs'; import {spawnSync,execSync} from 'node:child_process'; import fs from 'node:fs';
const [out,reps,...specs]=process.argv.slice(2);
if(!process.env.NOPIN) execSync(`powershell -NoProfile -Command "(Get-Process -Id ${process.pid}).ProcessorAffinity=1024"`);
const busy=()=>{const t=execSync('tasklist /fo csv /nh',{encoding:'utf8',maxBuffer:1e8});return [...t.matchAll(/^"(cl|clang-cl|clang-tidy|ninja|ctest|link|lld-link|cargo|rustc)\.exe"/gmi)].length;};
const med=a=>{a=[...a].sort((x,y)=>x-y);return a[a.length>>1]};
const tmp='tmp.jsonl';
const exec=(exe,p,env)=>{const t=process.hrtime.bigint();const r=spawnSync(exe,['check',p],{env:{...process.env,...env},maxBuffer:1e9,encoding:'buffer'});return {ms:Number(process.hrtime.bigint()-t)/1e6,status:r.status,sig:r.signal,err:r.stderr.toString().slice(0,200)}};
for(const s of specs){const [shape,ns]=s.split(':');for(const n of ns.split(',').map(Number)){
 const m=make(shape,n);let R=Number(reps);const rec={shape,n,lines:m.lines,bytes:m.bytes,busy0:busy()};
 const quiet=()=>{for(let i=0;i<60&&busy();i++)execSync('ping -n 4 127.0.0.1 >nul',{shell:'cmd.exe'});};quiet();rec.busy0=busy();
 const inst='b/inst/tools/nex/nex.exe';
 let warm=exec(inst,m.path,{});rec.status=warm.status;if(warm.ms>3000)R=Math.min(R,3);if(warm.ms>20000)R=1;
 const o=[],runs=[];
 for(let i=0;i<R;i++){fs.rmSync(tmp,{force:true});exec(inst,m.path,{NEXPERF_OUT:tmp});runs.push(JSON.parse(fs.readFileSync(tmp,'utf8')));if(warm.ms<20000)o.push(exec('b/orig/tools/nex/nex.exe',m.path,{}).ms);}
 rec.reps=R;rec.orig=o.length?[med(o),Math.min(...o),Math.max(...o)]:null;
 const w=runs.map(r=>r.wall_ms);rec.inst=[med(w),Math.min(...w),Math.max(...w)];rec.ws=med(runs.map(r=>r.ws));rec.commit=med(runs.map(r=>r.commit));
 rec.ph={};for(const k of Object.keys(runs[0].phases)){rec.ph[k]=[med(runs.map(r=>r.phases[k][0])),med(runs.map(r=>r.phases[k][1])),runs[0].phases[k][2]];}
 fs.rmSync(tmp,{force:true});exec('b/count/tools/nex/nex.exe',m.path,{NEXPERF_OUT:tmp});const c=JSON.parse(fs.readFileSync(tmp,'utf8'));
 rec.heap=c.heap_peak;rec.mem={};for(const k in c.phases)rec.mem[k]=c.phases[k].slice(3);
 rec.busy1=busy();fs.appendFileSync(out,JSON.stringify(rec)+'\n');
 console.log(`${shape} n=${n} lines=${m.lines} st=${rec.status} orig=${rec.orig?rec.orig.map(x=>x.toFixed(1)).join('/'):'-'} inst=${rec.inst[0].toFixed(1)} ws=${(rec.ws/1048576).toFixed(1)}M heap=${(rec.heap/1048576).toFixed(1)}M busy=${rec.busy0}/${rec.busy1}`);
}}
