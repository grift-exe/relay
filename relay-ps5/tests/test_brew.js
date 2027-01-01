// Drives the dashboard's homebrew section and its rest mode switch against a fake console.
// Run: electron relay-ps5/tests/test_brew.js (PICTURES=folder keeps screenshots, BREW=index.json shows the real list)
const {app,BrowserWindow}=require('electron'),http=require('node:http'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const web=path.join(__dirname,'../web'),out=process.env.PICTURES
app.setPath('userData',fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-brew-')))
let after=null,stream=null,rest={state:'off',left:0},calls=[]
const answers={
 '/api/state':()=>({version:'1.0.0',address:'http://192.168.1.20:8135',settings:{torbox:true},after,stream,rest,torbox:[],grabs:[],downloads:[]}),
 '/api/pkg':()=>({installs:[]}),'/api/history':()=>({history:[]}),'/api/fs/roots':()=>({roots:[{path:'/data',free:412e9,total:825e9}]}),
 '/api/pkg/installed':()=>({games:[{title_id:'PPSA00001',name:'Night Ferry',version:'01.000.001',icon:false,kind:'store',size:7e9}]}),
 '/api/updates':()=>({ok:true,state:'idle',title_id:'',done:0,of:0,at:0,error:'',games:[]}),'/api/torbox/library':()=>({ok:true,items:[]}),
 '/api/catalog':()=>({ok:true,busy:false,done:1,total:1,updated:5,error:''}),
 '/api/catalog/index':()=>({sources:['First'],games:[[0,0,'Night Ferry','PPSA00001','','v1.00',4.5,900,'2026-01-02','ACTION',40e9,'2026-05-01']]}),'/api/catalog/item':()=>({})}
// The homebrew list. BREW=file shows a real one instead.
const entry=(n,category,downloads,updated,more)=>({id:'PPSA9000'+n,titleid:'PPSA9000'+n,status:'available',format:'zip',name:'App '+n,category,description:'What app '+n+' does',author:'maker'+n,version:'1.'+n,content_version:'01.00'+n+'.000',size:n*1e7,downloads,updated,icon_small:'https://x.test/'+n+'-256.png',backdrop:n%2?'https://x.test/'+n+'.webp':null,sandbox:n%2?'stays':'leaves',...more})
let brew={ok:true,busy:true,updated:0,error:'',job:null}
const brewed=process.env.BREW?JSON.parse(fs.readFileSync(process.env.BREW,'utf8')):{apps:[entry(1,'emulators',50,'2026-12-01'),entry(2,'pc-ports',900,'2026-11-01',{name:'Tide <i>Player'}),entry(3,'store',5000,'2026-12-30'),entry(5,'pc-ports',10,'2026-12-20'),entry(6,'tools',1,'2026-01-01',{status:'gone'}),entry(7,'tools',1,'2026-01-01',{format:'exfat'})],shared:[entry(8,'unheard-of',2,'2026-02-02',{conflicts_with:['PPSA90008-b']})]}
answers['/api/homebrew']=()=>brew;answers['/api/homebrew/index']=()=>brewed
const server=http.createServer((q,s)=>{
 const u=new URL(q.url,'http://x'),file=u.pathname==='/'?'index.html':u.pathname.startsWith('/art/')?u.pathname.slice(1):''
 if(file){s.setHeader('Content-Type',/html$/.test(file)?'text/html':/png$/.test(file)?'image/png':/ttf$/.test(file)?'font/ttf':'image/jpeg');return s.end(fs.readFileSync(path.join(web,file)))}
 let body='';q.on('data',d=>body+=d).on('end',()=>{
  if(q.method!=='GET'){calls.push([q.method,u.pathname,body?JSON.parse(body):null]);return s.end('{"ok":true}')}
  const a=answers[u.pathname];s.statusCode=a?200:404;s.end(a?JSON.stringify(a()):'no')
 })
})
app.whenReady().then(async()=>{try{
 await new Promise(r=>server.listen(0,'127.0.0.3',r))
 const w=new BrowserWindow({width:1920,height:1080,useContentSize:true}),base='http://127.0.0.3:'+server.address().port+'/'
 const errors=[];w.webContents.on('console-message',e=>{if(e.level==='error'||e.level===3)errors.push(e.message)})
 await w.loadURL(base)
 const js=s=>w.webContents.executeJavaScript(s).catch(e=>{throw Error(e.message+"\n"+s)}),wait=n=>new Promise(r=>setTimeout(r,n)),text=()=>js("document.body.innerText"),slow=process.env.BREW?2500:0
 const until=async p=>{for(let n=0;n<80;n++){if(p.test(await text()))return;await wait(100)}assert.match(await text(),p)}
 const shot=async name=>{await wait(200+slow);assert(await js('document.documentElement.scrollWidth<=innerWidth'),name+' fits the width');if(out)fs.writeFileSync(path.join(out,name+'.png'),(await w.webContents.capturePage()).toPNG())}
 const press=k=>js("document.querySelector('[data-k=\""+k+"\"]').click()"),page=k=>js("document.querySelector('[data-go="+k+"]').click()"),lead=()=>js("document.querySelector('.reel h1').textContent")
 const cards=within=>js("[...document.querySelectorAll('"+(within||'')+" .card b')].map(b=>b.textContent)"),shelf=n=>cards('#page section:nth-of-type('+n+')'),escape=()=>js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))")
 // Homebrew: the list can take a moment or fail, and then it is shelves like Discover's.
 await page('brew');await until(/Getting the list/);brew={...brew,busy:false,error:'The homebrew catalog did not answer'};await until(/did not answer/)
 calls=[];brew={...brew,busy:true,error:''};await press('b-refresh:');await wait(200);assert.deepEqual(calls,[['POST','/api/homebrew/refresh',null]]);brew={...brew,busy:false,updated:9}
 await until(/Most downloaded/i);await shot('homebrew')
 if(!process.env.BREW){
  assert.deepEqual(await js("[...document.querySelectorAll('#page h2')].map(h=>h.textContent)"),['Most downloaded','Just updated','PC ports','Emulators','Stores','More'])
  assert.deepEqual(await shelf(1),['Tide <i>Player','App 1','App 5','App 8'],'only what can be installed, and stores apart');assert.equal((await shelf(2))[0],'App 3')
  assert.equal(await lead(),'App 1','featured with a wide picture, and no store');await press('turn:1');assert.equal(await lead(),'App 5')
  await press('all:PC ports');assert.deepEqual(await cards(),['Tide <i>Player','App 5']);await escape();assert.equal((await shelf(1)).length,4,'back to the shelves')
  await js("{const f=document.querySelector('[data-find]');f.focus();f.value='tide';f.dispatchEvent(new Event('input',{bubbles:true}))}");assert.deepEqual(await cards(),['Tide <i>Player']);assert.equal(await js("view+document.querySelector('[data-find]').placeholder"),'brewSearch homebrew');await escape();assert.equal(await js('view+find'),'brew')
  // An app: what it may reach, installing it, and then the way to its download.
  await press('Most downloaded:app/PPSA90002');await until(/can reach the whole PS5/);await shot('app');calls=[]
  brew={...brew,job:{id:'PPSA90002',state:'starting',error:''}};await press('b-get:PPSA90002');await until(/Starting/);await wait(900)
  brew={...brew,job:{id:'PPSA90002',state:'failed',error:'Close the app first'}};await until(/Close the app first/);assert.deepEqual(calls,[['DELETE','/api/unpack',null],['POST','/api/homebrew/install',{id:'PPSA90002',dir:'/data/homebrew'}]])
  brew={...brew,job:{id:'PPSA90002',state:'added',error:''}};await press('b-get:PPSA90002');await until(/Downloading Tide <i>Player/);after={state:'unpacking',name:'Tide Player PPSA90002.zip',title:'',path:'/data/homebrew/Tide Player PPSA90002.zip',kind:'',code:'',error:''};await until(/Show the download/)
  assert(await js("/Tide <i>Player/.test(document.getElementById('dock').textContent)"),'its download has its name');after=null;await until(/Install$/m);await escape();assert.equal(await js('document.activeElement.dataset.k'),'Most downloaded:app/PPSA90002')
  // An older copy on this PS5 can be updated, from the Library too.
  const before=answers['/api/pkg/installed'];answers['/api/pkg/installed']=()=>({games:[...before().games,{title_id:'PPSA90005',name:'App 5',version:'01.004.999',icon:false,kind:'folder',size:-1}]});answers['/api/library/PPSA90005']=()=>({ok:true,size:5e7})
  await page('games');await until(/Newer/);await press('own:PPSA90005');await until(/Version 1\.005\.000 is on its app page/);await press('game:app/PPSA90005');await until(/You have version 1\.004\.999/);assert.match(await text(),/\bUpdate\b/);answers['/api/pkg/installed']=before
 }
 // Rest mode when everything is done: offered while something moves, and a notice on every page that can be stopped.
 stream={id:2,name:'Hollow.Coast.v1.04.pkg',state:'streaming',size:48e9,inst_bytes:29.8e9,speed:86e6,eta:212};await page('now');await until(/Rest mode when done/);calls=[]
 await press('rest');await wait(200);assert.deepEqual(calls,[['POST','/api/rest',{on:true}]]);rest={state:'on',left:0};await until(/goes into rest mode when everything is done/);assert.equal(await js("document.querySelector('[data-k=rest]').getAttribute('aria-checked')"),'true');await shot('resting')
 stream=null;rest={state:'soon',left:95};await page('browse');await until(/rest mode in 95 seconds/);await shot('rest-soon');calls=[];await press('rest:off');await until(/The PS5 stays on/);assert.deepEqual(calls,[['POST','/api/rest',{on:false}]]);rest={state:'off',left:0};await wait(1700);assert(await js("document.getElementById('rest').hidden"))
 // Every control can be reached with a controller, also the notice's.
 rest={state:'soon',left:60};stream={id:2,name:'Hollow.Coast.v1.04.pkg',state:'streaming',size:48e9,inst_bytes:29.8e9,speed:86e6,eta:212}
 for(const p of ['now','brew']){
  await page(p);await wait(1700)
  const missed=await js("(()=>{const all=[...document.querySelectorAll('button,input')].filter(n=>!n.disabled&&n.offsetParent),seen=new Set([all[0]]),queue=[all[0]];while(queue.length){const n=queue.pop();for(const d of ['up','down','left','right']){n.focus();move(d);const m=document.activeElement;if(!seen.has(m)){seen.add(m);queue.push(m)}}}return all.filter(n=>!seen.has(n)).map(n=>n.innerText||n.name)})()")
  assert.deepEqual(missed,[],p+' is reachable by controller')
 }
 // A phone has five sections along its foot. TorBox is under Downloads there.
 rest={state:'off',left:0};w.setContentSize(390,844);const tab=()=>js("document.querySelector('nav [aria-current]').dataset.go")
 for(const p of ['now','brew']){await page(p);await wait(1700);await shot('phone-'+p);assert.equal(await tab(),p)}
 await page('now');await press('files');assert.equal(await js('view'),'torbox');assert.equal(await tab(),'now')
 await page('brew');stream=null;rest={state:'soon',left:80};await until(/in 80 seconds/);await shot('phone-rest');rest={state:'off',left:0}
 await js("document.querySelectorAll('.card')[1].click()");await wait(1700);await shot('phone-app')
 assert.deepEqual(errors.filter(e=>!/ERR_|Failed to load|CORS/.test(e)),[])
 console.log('Relay PS5 homebrew page passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
