process.env.RELAY_ENGINE_EXTERNAL='1'  // no real engine: starting one takes 20 s here
// The install queue, from the click to the last game, against a stand-in PS5.
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-line-'));app.setPath('userData',dir);app.setPath('downloads',dir)
const host='192.168.1.20',titles={1:'PPSA00001',2:'PPSA00002',3:'PPSA00003',4:'PPSA00004'}
let stream=null,online=true,installing=false,streamId=0,free=500e9;const started=[],version={},broken=new Set()
net.fetch=async(url,o={})=>{
 const u=new URL(url)
 if(u.hostname===host&&u.port==='8135'){
  if(!online)throw Error('offline')
  if(u.pathname==='/api/stream'&&o.method==='POST'){
   const {url,name}=JSON.parse(o.body);assert(!stream||!['probing','streaming','paused'].includes(stream.state),'never two at once')
   started.push(Number(new URL(url).searchParams.get('web_id')));stream={id:++streamId,name,state:'streaming',size:10e9,inst_bytes:1e9,speed:50e6,eta:180};return Response.json({ok:true})
  }
  return u.pathname==='/ping'?new Response('relayps5-ok'):Response.json({version:'1.0.0',build:1,firmware:'14.42',uptime:5,downloads:[],pkg_active:installing,stream})
 }
 if(u.pathname==='/api/ps5/apps/installed')return Response.json({source:'console',titles:Object.values(titles).map(title_id=>({title_id}))})
 if(u.pathname==='/api/ps5/volumes')return Response.json({volumes:[{path:'/data',name:'/data',writable:true,is_placeholder:false,free_bytes:free,total_bytes:900e9}]})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[]})
 throw Error('offline')
}
global.check=async job=>{
 const n=job.cloud.id;if(broken.has(n))return {problem:'TorBox is not answering.'}
 return {url:'https://cdn.example/x',checkedAt:Date.now(),info:{name:'Game'+n+'.pkg',title:'Game '+n,title_id:titles[n],content_id:'UP0000-'+titles[n]+'_00-GAME000000000000',total_size:10e9,app_ver:version[n]||'01.00'}}
}
const Module=require('node:module'),src=path.join(__dirname,'..','desktop','index.js'),load=Module.prototype._compile
Module.prototype._compile=function(code,file){return load.call(this,file===src?code+';checkStream=j=>global.check(j);key="test";global.jobs=jobs;global.advance=advanceLine':code,file)}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n)),text=()=>js("$('#jobs')?.innerText||''")
 const until=async(f,why)=>{for(let n=0;n<120;n++){global.advance();if(await f())return;await wait(100)}assert.fail(why+'\n'+await text())}
 const reads=p=>until(async()=>p.test(await text()),'expected '+p)
 const shot=async n=>process.env.PICTURES&&fs.writeFileSync(path.join(process.env.PICTURES,'queue-'+n+'.png'),(await w.webContents.capturePage()).toPNG())
 await js("localStorage.relaySetupComplete='1';localStorage.addr='"+host+"'");await wait(1100);await js("if(modal.open)modal.close();go('Downloads')")
 const install=async n=>{
  js(`window.r${n}=null;api('stream','${n}','0','Game${n}.pkg','${titles[n]}','${host}').then(x=>window.r${n}=x,e=>window.r${n}='error '+e.message);0`)
  await until(()=>js("promptDialog.open"),'window opens');const label=await js("$('#installConfirm').textContent"),words=await js("document.querySelector('.way small').textContent")
  await js("$('#installConfirm').click()");await until(async()=>await js('window.r'+n)!==null,'answers');return [label,await js('window.r'+n),words]
 }
 const finish=()=>{stream={...stream,state:'done',inst_bytes:10e9}}
 assert.deepEqual((await install(1)).slice(0,2),['Install on PS5',true])
 let a=await install(2);assert.deepEqual(a.slice(0,2),['Add to queue','queued']);assert.match(a[2],/Waits its turn/)
 await install(3);await install(4);await reads(/Install queue 3 GAMES[\s\S]*Game 2[\s\S]*Next[\s\S]*Game 3[\s\S]*Number 2[\s\S]*Game 4[\s\S]*Number 3/i);await shot('waiting')
 assert.match(String(await js(`api('stream','2','0','Game2.pkg','${titles[2]}','${host}').catch(e=>e.message)`)),/already in the install queue/)
 assert.deepEqual(started,[1],'nothing starts early')
 assert.equal(await js("document.querySelectorAll('#jobs [data-a=clear][data-i=\"'+listed.find(j=>j.step==='lined').id+'\"]').length"),0)
 // Game 4 up twice, then game 2 out.
 const press=(n,sel)=>js(`document.querySelector('#jobs ${sel}[data-i="'+listed.find(j=>j.cloud.id==='${n}').id+'"]').click()`)
 await js('dockTick()');await press(4,'[data-step="-1"]');await wait(400);await press(4,'[data-step="-1"]');await reads(/Game 4[\s\S]*Next[\s\S]*Game 2[\s\S]*Game 3/i)
 await press(2,'[data-a=lineRemove]');await reads(/Install queue 2 GAMES/i);assert(!/Game 2/i.test((await text())))
 // It survives a restart, and waits while the console is still finishing or away.
 assert.equal(require('../desktop/queue').restore(path.join(dir,'queue.json')).filter(j=>j.line).length,2)
 installing=true;finish();await reads(/Title registered on PS5/i);await wait(700);assert.deepEqual(started,[1])
 online=false;installing=false;await reads(/Waiting for Relay PS5. Start it/i);online=true
 await until(()=>started.length===2,'game 4 starts');assert.deepEqual(started,[1,4]);await reads(/Install queue 1 GAME\b/i)
 // A paused install keeps its place, and an unavailable game does not block the rest.
 stream={...stream,state:'paused'};await reads(/The install before it is paused/i);stream={...stream,state:'streaming'};await reads(/Installing on PS5/i)
 await install(2);broken.add('3');finish();await until(()=>started.length===3,'game 2 goes past game 3');assert.deepEqual(started,[1,4,2]);await reads(/Game 3[\s\S]*Next try in 1 min/i)
 // Not enough room, and a package that changed, both stop and say why.
 broken.clear();const three=()=>global.jobs.find(j=>j.cloud.id==='3');free=1e9;three().line.nextAt=0;finish();await reads(/Not enough space on your PS5/i);await shot('problem')
 free=500e9;version[3]='01.05';await press(3,'[data-a=lineAgain]');await reads(/package changed since you queued/i)
 version[3]='01.00';await press(3,'[data-a=lineAgain]');await until(()=>started.length===4,'game 3 starts');assert.deepEqual(started,[1,4,2,3])
 finish();await until(()=>global.jobs.every(j=>!j.line&&j.ps.registration==='registered'),'all four installed')
 assert(!/Install queue/i.test(await text()));console.log('Install queue passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
