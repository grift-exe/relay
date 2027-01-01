// A download caught by Relay's browser, offered to a stand-in PS5.
process.env.RELAY_ENGINE_EXTERNAL='1';process.env.NODE_TLS_REJECT_UNAUTHORIZED='0'
const {app,BrowserWindow,net,session}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-handoff-'));app.setPath('userData',dir);app.setPath('downloads',dir)
const host='192.168.1.20',title='PPSA00001'
const pkg=Buffer.alloc(6<<20,7);pkg.write('\x7fFIH',0,'latin1');pkg.write('UP0000-'+title+'_00-GAME000000000000',0x400,'latin1')
let stream=null,streamId=0,refuse=false,ranges=true,asked=[],pieces=0,most=0,open=0
net.fetch=async(url,o={})=>{
 const u=new URL(url)
 if(u.hostname===host&&u.port==='8135'){
  if(u.pathname==='/api/stream'&&o.method==='POST'){
   asked.push(JSON.parse(o.body));if(refuse)return Response.json({ok:false,error:'no room'})
   stream={id:++streamId,name:asked.at(-1).name,state:'streaming',size:pkg.length,inst_bytes:1<<20,speed:5e6,eta:9};return Response.json({ok:true})
  }
  return u.pathname==='/ping'?new Response('relayps5-ok'):Response.json({version:'1.0.0',build:1,firmware:'14.42',uptime:5,downloads:[],pkg_active:false,stream})
 }
 if(u.pathname==='/api/ps5/volumes')return Response.json({volumes:[{path:'/data',name:'/data',writable:true,is_placeholder:false,free_bytes:500e9,total_bytes:900e9}]})
 if(u.pathname==='/api/ps5/apps/installed')return Response.json({source:'console',titles:[]})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[{address:host,addr:host,host,default:true}]})
 throw Error('offline')
}
const real=global.fetch;global.fetch=(u,o)=>String(u).startsWith('https://raw.githubusercontent.com/')?Promise.resolve(new Response(String(u).endsWith('resources.json')?'{}':'/ad.js$script')):real(u,o)
require('node:child_process').execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-days','2','-subj','/CN=127.0.0.1','-keyout',dir+'/k.pem','-out',dir+'/c.pem'],{stdio:'ignore'})
const server=require('node:https').createServer({key:fs.readFileSync(dir+'/k.pem'),cert:fs.readFileSync(dir+'/c.pem')},(q,r)=>{
 if(!q.url.startsWith('/get'))return r.writeHead(200,{'content-type':'text/html','set-cookie':'pass=yes; HttpOnly'}).end('<a id="download" href="/get">Download</a>')
 if(!/pass=yes/.test(q.headers.cookie||''))return r.writeHead(403).end()
 const m=ranges&&/bytes=(\d+)-(\d*)/.exec(q.headers.range||''),head={'cache-control':'no-store','content-type':'application/octet-stream','content-disposition':'attachment; filename="game.pkg"'}
 // A piece at a time, as a real host would, so a pause has something left to hold back.
 if(!m){r.writeHead(200,{...head,'content-length':pkg.length});let at=0;const next=()=>{if(r.destroyed)return;const b=pkg.subarray(at,at+=131072);if(at>=pkg.length)return r.end(b);r.write(b,()=>setTimeout(next,40))};return next()}
 pieces++;most=Math.max(most,++open)
 const a=Number(m[1]),b=m[2]?Number(m[2]):pkg.length-1
 r.writeHead(206,{...head,'content-length':b-a+1,'content-range':'bytes '+a+'-'+b+'/'+pkg.length})
 setTimeout(()=>{open--;r.end(pkg.subarray(a,b+1))},30)
})
app.on('ready',()=>session.fromPartition('relay-download-browser').setCertificateVerifyProc((_,done)=>done(0)))
const Module=require('node:module'),src=path.join(__dirname,'..','desktop','index.js'),load=Module.prototype._compile
Module.prototype._compile=function(code,file){return load.call(this,file===src?code+';global.jobs=jobs;target=async()=>"'+host+'"':code,file)}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 await new Promise(r=>server.listen(0,'127.0.0.1',r));const base='https://127.0.0.1:'+server.address().port
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n))
 const until=async(f,why)=>{for(let n=0;n<120;n++){const x=await f();if(x)return x;await wait(100)}assert.fail(why+' '+JSON.stringify(global.jobs.map(j=>[j.status,j.error,j.ps?.status])))}
 const views=()=>w.contentView.children.filter(v=>v.webContents!==w.webContents)
 const shot=async n=>process.env.PICTURES&&fs.writeFileSync(path.join(process.env.PICTURES,'handoff-'+n+'.png'),(await w.webContents.capturePage()).toPNG())
 await js("localStorage.relaySetupComplete='1'");await wait(1100);await js("if(modal.open)modal.close();go('Downloads')")
 const open_=async()=>{const page=(await until(()=>views().length===2&&views(),'browser opens'))[1].webContents;await until(()=>page.executeJavaScript("!!document.querySelector('#download')").catch(()=>0),'page loads');return page}
 const click=page=>page.executeJavaScript("document.querySelector('#download').click()",true)
 const add=async()=>{
  const job={id:require('node:crypto').randomUUID(),url:base+'/page',name:'game.pkg',file:path.join(fs.mkdtempSync(dir+'/Relay-'),'game.pkg'),status:'Failed',error:'',bytes:0,total:null}
  global.jobs.push(job);await js(`api('browser','${job.id}')`);await click(await open_());return job
 }
 const held=async()=>{const parts=()=>global.jobs.map(j=>{try{return fs.statSync(j.file+'.browser-part').size}catch{return 0}}).reduce((a,b)=>a+b,0);await wait(600);const a=parts();await wait(600);assert.equal(parts(),a,'the download waits for the answer')}
 const prompt=()=>until(()=>js('promptDialog.open'),'Relay asks'),choose=n=>js(`promptDialog.querySelector('[data-choice="${n}"]').click()`)

 // Yes: the PS5 gets the link and what the browser sent, and nothing stays here.
 let job=await add();await prompt();assert.equal(views().filter(v=>v.getVisible()).length,0,'the question is not behind the browser');await shot('ask')
 assert.match(await js('promptDialog.innerText'),/straight from the host/i);assert(most>=2,'pieces were asked for together')
 await choose(1);await until(()=>job.ps?.status==='running'&&!job.browserDownloading,'installing')
 assert.equal(asked.length,1);const sent=asked[0]
 assert.equal(sent.url,base+'/get');assert.match(sent.cookie,/pass=yes/);assert.equal(sent.referer,base+'/page');assert.match(sent.agent,/Mozilla/);assert.equal(sent.connections,4);assert.equal(sent.name,'game.pkg')
 assert.deepEqual(fs.readdirSync(path.dirname(job.file)),[]);assert.equal(job.ps.titleId,title);await until(()=>views().length===0,'browser closes')
 assert(!/pass=yes|\/get/.test(fs.readFileSync(path.join(dir,'queue.json'),'utf8')),'neither the cookie nor the link is saved')
 assert(!/pass=yes|\/get/.test(JSON.stringify(await js("api('list')"))));await shot('installing')
 // It failed there: Retry opens the page again. No: it downloads here.
 stream={...stream,state:'failed',error:'server answered HTTP 403'};await until(()=>job.ps.status==='failed','the failure shows')
 await js(`api('send','${job.id}','${host}').catch(()=>0)`);assert.equal(job.cloud,undefined);await click(await open_());await prompt();await held();await choose(0)
 await until(()=>job.status==='Complete'&&!job.browserDownloading,'downloads here');assert(fs.readFileSync(job.file).equals(pkg));assert.equal(asked.length,1);assert(!job.ps&&!job.cloud)
 const finish=async()=>{for(const v of views())if(v.webContents.getURL().startsWith('file'))await v.webContents.executeJavaScript("document.querySelector('#close').click()").catch(()=>0);await until(()=>views().length===0,'browser closes')}
 await finish()
 // A host without partial downloads is never offered.
 ranges=false;job=await add();await until(()=>job.status==='Complete','downloads here');assert(!await js('promptDialog.open'));assert.equal(asked.length,1);await finish()
 // The PS5 says no: it carries on here.
 ranges=true;refuse=true;job=await add();await prompt();await held();await choose(1);await until(()=>job.status==='Complete'&&!job.cloud&&!job.browserDownloading,'falls back to this PC')
 assert.equal(asked.length,2);assert(fs.readFileSync(job.file).equals(pkg));assert(!job.ps)
 console.log('Browser handoff passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
