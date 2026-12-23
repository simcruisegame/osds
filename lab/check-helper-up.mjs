// The game asks the helper to say when it is loaded (OSDS_HELPER_UP=1, for the HELPER line in the game's log).
// The answer and the exit code must be the same with and without it, and nobody else may see the line. No network.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const directory=fs.mkdtempSync(path.join(os.tmpdir(),'osds-helper-up-'));
const helper=process.env.OSDS_HELPER_EXE?[process.env.OSDS_HELPER_EXE]:[process.execPath,path.join(import.meta.dir,'..','helper','atlas.mjs')];
function ask(up,...args){
 const env={...process.env,OSDS_MAP_OFFLINE:'1'};
 delete env.OSDS_HELPER_UP;
 if(up)env.OSDS_HELPER_UP='1';
 const before=Date.now();
 const run=spawnSync(helper[0],[...helper.slice(1),args[0],directory,...args.slice(1)],{encoding:'utf8',env,maxBuffer:64*1024**2});
 return {...run,before,after:Date.now()};
}
try{
 // A saved search answer: a real question that needs no network.
 const q='Main Street';
 const place={properties:{countrycode:'US',name:'Main Street',street:'Main Street',city:'Springfield',state:'Illinois'},geometry:{coordinates:[-89.6,39.8]}};
 // A long answer: 20,000 of them, over 1 MB in one line.
 fs.writeFileSync(path.join(directory,'s-'+Bun.hash(q).toString(16)),JSON.stringify({features:Array(20000).fill(place)}));
 for(const [args,code,message] of [[['search',q],0,''],[['no-such-question'],1,'Unknown map request\n']]){
  const plain=ask(false,...args),asked=ask(true,...args);
  assert.equal(plain.status,code,plain.stderr);
  assert.equal(asked.status,code,asked.stderr);
  assert.equal(plain.stderr,message);
  assert.equal(asked.stdout,plain.stdout);
  const line=asked.stderr.match(/^HELPER-UP (\d+)\n/);
  assert.ok(line,'the first line on stderr: '+asked.stderr);
  assert.equal(asked.stderr.slice(line[0].length),message);
  assert.ok(+line[1]>=asked.before-20&&+line[1]<=asked.after+20,'the time lies inside the run');
  if(code===0)assert.ok(JSON.parse(plain.stdout).length===20000&&plain.stdout.length>1e6);
 }
 console.log('PASS the helper says when it is loaded, only when asked, and answers the same');
}finally{
 fs.rmSync(directory,{recursive:true,force:true});
}
