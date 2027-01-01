process.env.RELAY_ENGINE_EXTERNAL='1'  // no real engine: starting one takes 20 s here
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-console-'));app.setPath('userData',dir);app.setPath('downloads',dir)
const {begin}=require('../desktop/console-install'),host='192.168.1.20'
let stream={id:7,name:'Game.pkg',state:'streaming',size:100e9,inst_bytes:40e9,speed:80e6,eta:750},online=true,resumed=0
net.fetch=async(url,options)=>{
 const u=new URL(url)
 if(u.hostname===host&&u.port==='8135'){
  if(!online)throw Error('offline')
  if(u.pathname==='/api/stream/resume'&&options.method==='POST'){resumed++;stream={...stream,state:'streaming'};return Response.json({ok:true})}
  return u.pathname==='/ping'?new Response('relayps5-ok'):Response.json({version:'1.0.0',build:1,firmware:'14.42',uptime:5,downloads:[],stream})
 }
 if(u.pathname==='/api/ps5/apps/installed')return Response.json({source:'console',titles:[{title_id:'PPSA00001'}]})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[]})
 throw Error('Unexpected request')
}
const ps={...begin({console:host,name:'Test game',file:'Game.pkg',total:100e9,titleId:'PPSA00001',now:Date.now()}),status:'running',streamId:7}
// A damaged main file must fall back to the previous save.
fs.writeFileSync(path.join(dir,'queue.json'),'[{');fs.writeFileSync(path.join(dir,'queue.json.bak'),JSON.stringify([{id:'a',name:'Game.pkg',cloud:{id:'1',file:'0'},file:'',status:'Complete',transfer:'relay-ps5:x',ps}]))
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s),text=()=>js("$('#jobs')?.innerText||''")
 const until=async p=>{for(let n=0;n<150;n++){if(p.test(await text()))return;await new Promise(r=>setTimeout(r,100))}assert.match(await text(),p)}
 await js("localStorage.relaySetupComplete='1';localStorage.addr='"+host+"'");await new Promise(r=>setTimeout(r,1100));await js("if(modal.open)modal.close();go('Downloads')")
 await until(/Relay PS5[\s\S]*TEST GAME[\s\S]*Installing on PS5[\s\S]*40%/i)
 assert.equal(await js("document.querySelectorAll('#jobs .tcCard').length"),1,'one install shows once')
 assert.equal(await js("document.querySelectorAll('#jobs [data-a=cancelStream],#jobs [data-a=switchDirect]').length"),0)
 online=false;await until(/not responding/i)
 online=true;stream={...stream,state:'failed'};await until(/Retry starts it from the beginning/i)
 // The console picked it back up by itself, from an honest lower number.
 stream={...stream,state:'paused',inst_bytes:20e9};await until(/Paused on PS5 · Resume to continue[\s\S]*20%/i)
 assert.equal(await js("[...document.querySelectorAll('#jobs [data-a=send]')].length"),0,'no second install while one is waiting')
 await js("document.querySelector('#jobs [data-a=resumeConsole]').click()");await until(/Installing on PS5/i);assert.equal(resumed,1)
 stream={...stream,state:'done',inst_bytes:100e9,speed:0};await until(/Title registered on PS5/i)
 assert.equal(JSON.parse(fs.readFileSync(path.join(dir,'queue.json')))[0].ps.registration,'registered')
 console.log('Console install UI passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
