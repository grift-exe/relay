// Drives the dashboard against a fake console. Run: electron relay-ps5/tests/test_page.js (PICTURES=folder keeps screenshots)
const {app,BrowserWindow}=require('electron'),http=require('node:http'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const web=path.join(__dirname,'../web'),out=process.env.PICTURES
app.setPath('userData',fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-page-')))
let grabs=[],after=null,job=null,stream=null,library=null,updates={ok:true,state:'idle',title_id:'',done:0,of:0,at:0,error:'',games:[]},torbox=true,auth=null,dead=false,fail='',calls=[]
let limit=0
const settings=()=>({limit,torbox,torbox_default:true,torbox_days:120,pkg_stream_install:true,pkg_auto_install:true,pkg_auto_delete:true,arc_auto_extract:true,arc_auto_delete:false})
const names=['Hollow Coast','Night Ferry','Paper Lanterns','Station Nine','The Long Quiet','Undertow']
const png=fs.readFileSync(path.join(web,'art/mark.png'))
const answers={
 '/api/state':()=>({version:'1.0.0',address:'http://192.168.1.20:8135',settings:settings(),after,job,stream,library,torbox_auth:auth,torbox:[],grabs,
  downloads:stream?[{id:4,name:'Night.Ferry.part1.rar',state:'running',size:8e9,done:2.4e9,speed:31e6,eta:180}]:[]}),
 '/api/pkg':()=>({installs:[]}),'/api/history':()=>({history:[{id:9,name:'Paper.Lanterns.pkg',size:21e9,time:1798000000,state:'done',path:'/data/homebrew/Paper.Lanterns.pkg'},{id:10,name:'Old.rar',size:4e9,time:1798000000,state:'done',path:'/data/homebrew/Old.rar'}]}),
 '/api/fs/roots':()=>({roots:[{path:'/data',free:412e9,total:825e9}]}),
 '/api/pkg/installed':()=>({games:names.map((name,i)=>({title_id:'PPSA0000'+i,name,version:'01.000.00'+i,icon:i<4,kind:['store','store','package','folder','store','other'][i],size:i===3?-1:(i+1)*7e9}))}),
 '/api/updates':()=>updates,'/api/library/PPSA00003':()=>({ok:true,size:12e9}),
 '/api/torbox/library':()=>({ok:true,items:[
  {id:0,kind:'torrents',name:'Hollow.Coast.v1.04.pkg',size:48e9,ready:true,progress:1,files:[{id:0,name:'Hollow.Coast.v1.04.pkg',size:48e9}]},
  {id:2,kind:'web',name:'Night Ferry <b>',size:16e9,ready:true,progress:1,files:[{id:0,name:'a/Night.Ferry.part1.rar',size:8e9},{id:1,name:'a/Night.Ferry.part2.rar',size:8e9}]},
  {id:3,kind:'torrents',name:'Undertow',size:30e9,ready:false,progress:.42,files:[]}]})}
// Two catalogs that share a game. REAL=folder shows real ones instead, for looking at.
const real=process.env.REAL,line=(s,at,name,id,score,votes,release,added)=>[s,at,name,id,'',`v1.0${at}`,score,votes,release,'ACTION',40e9,added]
const listing={title:'x',version:'v1.00',description:'Format: FPKG\nPassword: s3cret',psn:{description:'A quiet harbour <b>town</b>.'},downloadLinks:[
 {name:'EUR 5.xx Base FPKG - Vikingfile',url:'https://vikingfile.com/f/1'},{name:'EUR 5.xx Base FPKG - Rootz',url:'https://www.rootz.so/d/1'},{name:'EUR 5.xx Base FPKG - 1fichier',url:'https://1fichier.com/?1'},
 {name:'Dump - DataNodes Part 2',url:'https://datanodes.to/b'},{name:'Dump - DataNodes Part 1',url:'https://datanodes.to/a'},{name:'Broken - DataNodes Part 3',url:'https://datanodes.to/c'},{name:'Bad - X',url:'javascript:1'}]}
let ready=false,debrid={torbox:{up:['vikingfile.com','datanodes.to'],down:[]},realdebrid:{up:['1fichier.com']},alldebrid:{up:[]}}
answers['/api/catalog']=()=>({ok:true,busy:!ready,done:1,total:2,updated:ready?5:0,error:''})
answers['/api/catalog/index']=()=>real?JSON.parse(fs.readFileSync(path.join(real,'index.json'),'utf8')):{sources:['First','Second'],games:[line(0,0,'Night Ferry','PPSA00001',4.5,900,'2026-01-02','2026-05-01'),line(1,7,'[exFAT] Night Ferry','PPSA00001',4.4,10,'2026-01-02','2026-06-01'),
 line(0,9,'Hollow <i>Coast','PPSA00002',3.1,5000,'2024-01-02','2026-07-01'),...Array.from({length:60},(_,i)=>line(0,100+i,'Filler '+i,'',0,0,'','2025-01-01'))]}
let asked=[]
answers['/api/catalog/item']=q=>(asked.push(q.get('s')+'-'+q.get('at')),0)||real?JSON.parse(fs.readFileSync(path.join(real,q.get('s')+'-'+q.get('at')+'.json'),'utf8')):listing
answers['/api/debrid/hosters']=()=>({ok:true,...debrid})
const server=http.createServer((q,s)=>{
 const u=new URL(q.url,'http://x'),file={'/':'index.html','/start':'start.html'}[u.pathname]||(u.pathname.startsWith('/art/')?u.pathname.slice(1):'')
 if(dead&&u.pathname.startsWith('/api'))return q.socket.destroy()
 if(file){s.setHeader('Content-Type',/html$/.test(file)?'text/html':/png$/.test(file)?'image/png':/ttf$/.test(file)?'font/ttf':'image/jpeg');return s.end(fs.readFileSync(path.join(web,file)))}
 if(u.pathname==='/api/pkg/icon'){s.setHeader('Content-Type','image/png');return s.end(png)}
 let body='';q.on('data',d=>body+=d).on('end',()=>{
  if(q.method!=='GET'){calls.push([q.method,u.pathname,body?JSON.parse(body):null]);if(fail){s.statusCode=400;return s.end(JSON.stringify({ok:false,error:fail}))}return s.end('{"ok":true}')}
  if(u.pathname==='/api/log')return s.end('log line')
  const a=answers[u.pathname];s.statusCode=a?200:404;s.end(a?JSON.stringify(a(u.searchParams)):'no')
 })
})
app.whenReady().then(async()=>{try{
 await new Promise(r=>server.listen(0,'127.0.0.2',r))
 const w=new BrowserWindow({width:1920,height:1080,useContentSize:true}),base='http://127.0.0.2:'+server.address().port+'/'
 const errors=[];w.webContents.on('console-message',e=>{if(e.level==='error'||e.level===3)errors.push(e.message)})
 await w.loadURL(base)
 const js=s=>w.webContents.executeJavaScript(s).catch(e=>{throw Error(e.message+"\n"+s)}),wait=n=>new Promise(r=>setTimeout(r,n)),text=()=>js("document.body.innerText")
 const until=async p=>{for(let n=0;n<80;n++){if(p.test(await text()))return;await wait(100)}assert.match(await text(),p)}
 const shot=async name=>{await wait(700);assert(await js('document.documentElement.scrollWidth<=innerWidth'),name+' fits the width');if(out)fs.writeFileSync(path.join(out,name+'.png'),(await w.webContents.capturePage()).toPNG())}
 const press=k=>js("document.querySelector('[data-k=\""+k+"\"]').click()"),page=k=>js("document.querySelector('[data-go="+k+"]').click()")
 await until(/1 of 2/);await shot('waiting');await page('now');await until(/All clear/i);await shot('idle')
 const titles=await js("['[SPSX]-Cairn-PPSA28769-EUR-v01.001.393-FPKG','Outer.Wilds.PS5-PPSA08102-v01.000.000.pkg','UP1003-PPSA21444_00-OSIRIS.pkg','PPSA00001-x.pkg','Dave.v1.2.pkg','v1.2.pkg'].map(title)")
 assert.deepEqual(titles,['Cairn','Outer Wilds','UP1003-PPSA21444 00-OSIRIS','Night Ferry','Dave','v1.2'])
 stream={id:1,name:'Hollow.Coast.v1.04.pkg',state:'streaming',size:48e9,inst_bytes:29.8e9,sent_bytes:30e9,speed:86e6,eta:212}
 await until(/62%/);await shot('now')
 // Focus survives redraws while progress moves.
 await js("document.querySelector('[data-k=\"s-pause:\"]').focus()");stream={...stream,inst_bytes:33.7e9};await until(/70%/)
 assert.equal(await js('document.activeElement.dataset.k'),'s-pause:');assert.equal(await js("document.getElementById('count').textContent+document.getElementById('dock').hidden"),'2true','counted in the bar, and no second copy below')
 for(const key of ['ArrowRight','ArrowLeft'])await js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'"+key+"',bubbles:true}))").catch(()=>{})
 await press('s-pause:');await wait(200);assert.deepEqual(calls.pop(),['POST','/api/stream/pause',null])
 // Stopping needs a second press.
 await press('s-stop:');await wait(200);assert.equal(calls.length,0);await until(/Press again/)
 await press('s-stop:');await wait(200);assert.deepEqual(calls.pop(),['POST','/api/stream/cancel',null])
 stream={...stream,state:'failed',error:'The link stopped answering',can_fallback:true};await until(/The link stopped answering/);await shot('failed')
 dead=true;await until(/Lost contact/);dead=false;stream=null;await until(/All clear/i)
 await page('torbox');await until(/still fetching 42%/);assert.equal(await js("document.querySelectorAll('#page b b').length"),0,'names are text')
 await press('open:web/2');await wait(100);await shot('torbox')
 await press('get:web/2/1');await wait(300);assert.deepEqual(calls.pop(),['POST','/api/torbox/library/download',{kind:'web',id:2,dir:'/data/homebrew',files:[1]}])
 await page('torbox');fail='The PS5 is full';await press('get:torrents/0');await until(/The PS5 is full/);fail='';assert.deepEqual(calls.pop()[2],{kind:'torrents',id:0,dir:'/data/homebrew',files:[0]})
 await js("const i=document.querySelector('[data-search]');i.focus();i.value='hollow';i.dispatchEvent(new Event('input',{bubbles:true}))");await wait(100)
 assert.equal(await js("document.querySelectorAll('#page > .row').length"),1);assert.equal(await js("document.activeElement.value"),'hollow')
 await page('games');await until(/Undertow/);await until(/Are your games up to date/);await shot('games')
 // Updates: nothing is asked of Sony until someone presses Check. What fits is offered, the rest is explained.
 calls=[];await press('check:');await wait(200);assert.deepEqual(calls,[['POST','/api/updates/check',null]])
 updates={...updates,state:'checking',done:2,of:6};await until(/2 of 6 games/);await shot('checking')
 const found=(i,state,next,more)=>({title_id:'PPSA0000'+i,have:'01.000.00'+i,next,size:i*1e9+1e9,kind:'store',state,needs:'',...more})
 updates={...updates,state:'idle',at:Date.now()/1000-300,games:[found(0,'ready','01.000.004'),found(1,'firmware','01.100.000',{needs:'14.50'}),found(2,'listed','01.000.009',{kind:'package',size:0}),found(4,'base','01.200.000'),found(5,'ready','01.000.005')]}
 await until(/1 update ready/i);await until(/Checked 5 min ago/);assert.match(await text(),/Version 1\.000\.004\s*up to 1\.0 GB/);assert(!/Version 1\.000\.005/.test(await text()),'an update that is in already is not offered');await shot('updates')
 const own=async(i,p)=>{await press('own:PPSA0000'+i);await until(p);const t=await js("document.getElementById('page').innerText");return t}
 assert.match(await own(1,/needs system software 14\.50/),/home screen/);assert.equal(await js("document.querySelectorAll('[data-act=up],[data-act=own-del]').length"),0,'nothing to press where nothing can be done');await press('back');assert.equal(await js('document.activeElement.dataset.k'),'own:PPSA00001')
 await own(4,/another edition/);await press('back');await own(2,/only fit games from its store/);await press('back')
 await own(3,/frees 12\.0 GB/);await shot('own');calls=[];await press('own-del:PPSA00003');await wait(200);assert.equal(calls.length,0,'deleting asks first')
 await press('own-del:PPSA00003');await wait(200);assert.deepEqual(calls[0],['DELETE','/api/library/PPSA00003',null]);library={title_id:'PPSA00003',state:'removing',error:''};await until(/Deleting/);calls=[]
 library={title_id:'PPSA00003',state:'failed',error:'The game is open'};await until(/The game is open/);library=null;assert.deepEqual(calls[0],['DELETE','/api/library',null],'told once');await press('back')
 fail='Close this game first';await press('up:PPSA00000');await until(/Close this game first/);fail='';calls=[]
 updates={...updates,state:'starting',title_id:'PPSA00000'};await press('up:PPSA00000');await until(/Starting/);assert.deepEqual(calls[0],['POST','/api/updates/PPSA00000',null])
 updates={...updates,state:'idle',error:'Sony did not answer'};await until(/Sony did not answer/);assert.equal(await js('view+starting'),'games')
 updates={...updates,state:'starting',error:''};await press('up:PPSA00000');await wait(200);stream={id:7,name:'Hollow Coast [PPSA00000] v01.000.004.pkg',state:'streaming',size:1e9,inst_bytes:4e8,speed:5e7,eta:12,update:true};updates={...updates,state:'idle'}
 await until(/Stop update/);assert.equal(await js('view'),'now','and shows it');assert.match(await text(),/Updating/);await page('games');await until(/Show the update/);stream=null;updates={...updates,title_id:''};await until(/1 update ready/i)
 // A finished archive: unpacking shows, a locked one asks, and an earlier one can be unpacked by hand.
 const wasStream=stream;stream=null;after={state:'unpacking',name:'Night.Ferry.rar',title:'',path:'/data/homebrew/Night.Ferry.rar',kind:'',code:'',error:''};job={op:'extract',state:'running',done:2e9,total:5e9}
 await page('now');await until(/Unpacking/);await until(/40%/);await shot('unpacking')
 job=null;after={...after,state:'failed',code:'password',error:'This archive needs a password'};await until(/needs a password/)
 await js("{const u=document.querySelector('[data-unlock]');u.focus();u.value='harbour';u.dispatchEvent(new Event('input',{bubbles:true}))}");await wait(1800);assert.equal(await js("document.querySelector('[data-unlock]').value"),'harbour','typing survives a redraw');await shot('locked')
 calls=[];await press('unpack:/data/homebrew/Night.Ferry.rar');await wait(200);assert.deepEqual(calls[0],['POST','/api/unpack',{path:'/data/homebrew/Night.Ferry.rar',password:'harbour'}])
 after={...after,state:'done',code:'',error:'',kind:'game',title:'Night Ferry'};await until(/ShadowMountPlus adds it/);await shot('unpacked')
 calls=[];await press('u-clear:');await wait(200);assert.deepEqual(calls[0].slice(0,2),['DELETE','/api/unpack']);after=null;await until(/All clear/i)
 calls=[];await press('unpack:/data/homebrew/Old.rar');await wait(200);assert.deepEqual(calls[0],['POST','/api/unpack',{path:'/data/homebrew/Old.rar',password:''}]);calls=[];stream=wasStream
 // Discover: waits for the catalogs, then shelves with one card a game, whole lists, genres and search.
 await page('browse');if(!real)await until(/1 of 2/);ready=true;await until(/Top rated/i);await wait(real?4000:200);await shot('discover')
 if(real){for(const n of [2,9]){await js(`document.querySelectorAll('.card')[${n}].click()`);await wait(2500);await shot('game-'+n);await press('back');await wait(200)}w.setContentSize(390,844);await wait(300);await shot('discover-phone');console.log('Real catalogs shown');return app.exit(0)}
 const cards=within=>js("[...document.querySelectorAll('"+(within||'')+" .card b')].map(b=>b.textContent)"),shelf=n=>cards('#page section:nth-of-type('+n+')'),escape=()=>js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))")
 assert.deepEqual(await shelf(1),['Night Ferry','Hollow <i>Coast'],'newest first, one card for both catalogs')
 assert.equal((await shelf(2))[0],'Night Ferry');let added=await shelf(3);assert.equal(added.length,19);assert.equal(added[0],'Hollow <i>Coast');assert.equal(added[18],'62 games')
 stream={id:2,name:'Hollow.Coast.v1.04.pkg',state:'streaming',size:48e9,inst_bytes:29.8e9,speed:86e6,eta:212};await until(/62%/)
 assert(await js("!document.getElementById('dock').hidden&&/Hollow/.test(document.getElementById('dock').textContent)"),'the transfer shows on other pages');stream=null
 await press('all:added');assert.equal((await cards()).length,40);await shot('list');await press('more:');assert.equal((await cards()).length,62)
 await press('all:top');assert.equal((await cards())[0],'Night Ferry');await press('genre:Action');assert.equal((await cards()).length,40);await press('genre:');await escape();assert.equal((await shelf(3)).length,19,'Escape goes back to the shelves')
 // The featured games: arrows, a clock that waits while someone is there or the page is scrolled, and a swipe.
 const lead=()=>js("document.querySelector('.reel h1').textContent"),clock=()=>js("document.getAnimations().find(a=>a.animationName==='turn').currentTime"),blur=()=>js('document.activeElement.blur()')
 w.webContents.sendInputEvent({type:'mouseMove',x:4,y:1000});await blur()
 assert.equal(await js("document.querySelectorAll('.pips i').length"),6);assert.equal(await lead(),'Night Ferry');assert.match(await js("document.querySelector('.reel .mono').textContent"),/^New release/)
 await js("window.kept=document.querySelector('.shelf .card')");await press('turn:1');assert.equal(await lead(),'Hollow <i>Coast','the next one, and none twice');assert.match(await js("document.querySelector('.reel .mono').textContent"),/^Top rated/)
 assert(await js("window.kept===document.querySelector('.shelf .card')"),'the shelves are left alone')
 await press('turn:-1');await press('turn:-1');assert.match(await lead(),/^Filler/,'round to the last');await press('turn:1');assert.equal(await lead(),'Night Ferry')
 await wait(200);let at0=await clock();await wait(250);assert(await clock()>at0,'the clock runs')
 await js("document.querySelector('[data-k=lead]').focus()");await wait(60);at0=await clock();await wait(250);assert.equal(await clock(),at0,'and waits while a button there is highlighted')
 await js("document.querySelector('[data-k=\"turn:1\"]').focus();document.activeElement.click()");assert.equal(await js('document.activeElement.dataset.k'),'turn:1','the arrow keeps the highlight');await press('turn:-1');await blur()
 await js('window.scrollTo(0,500)');await wait(120);at0=await clock();await wait(250);assert.equal(await clock(),at0,'and while it is out of sight');await js('window.scrollTo(0,0)');await wait(120)
 await js("document.getAnimations().find(a=>a.animationName==='turn').currentTime=9400");await wait(350);assert.equal(await lead(),'Hollow <i>Coast','the clock moves it on')
 const swipe=(x,y)=>js(`{const n=document.querySelector('.reel'),t=(a,b)=>new Touch({identifier:1,target:n,clientX:a,clientY:b}),a=t(300,300),b=t(300+${x},300+${y});n.dispatchEvent(new TouchEvent('touchstart',{bubbles:true,touches:[a],changedTouches:[a]}));n.dispatchEvent(new TouchEvent('touchend',{bubbles:true,touches:[],changedTouches:[b]}))}0`)
 await swipe(90,10);assert.equal(await lead(),'Night Ferry');await swipe(-90,10);assert.equal(await lead(),'Hollow <i>Coast');await swipe(-60,200);assert.equal(await lead(),'Hollow <i>Coast','scrolling is not a swipe')
 await press('genre:Action');assert.equal(await lead(),'Night Ferry','a category starts its own');await press('genre:');await shot('featured')
 // Closing a game returns to the very card that opened it, though the game is on every shelf.
 await press('top:'+await js("catalog.list.find(g=>g.name==='Night Ferry').key"));await until(/Installs like any game/);await wait(300);assert(asked.filter(x=>x==='1-7').length<=2,'asked for once by the page and at most once by the shelf picture');await escape();assert.match(await js('document.activeElement.dataset.k'),/^top:/)
 // Search works from any page.
 await page('settings');await js("const f=document.querySelector('[data-find]');f.focus();f.value='ferry';f.dispatchEvent(new Event('input',{bubbles:true}))");assert.deepEqual(await cards(),['Night Ferry']);assert.equal(await js('view+document.activeElement.value'),'browseferry');await shot('search')
 await escape();assert.equal(await js("document.querySelector('[data-find]').value"),'');assert.equal((await shelf(3)).length,19)
 // A game that moves on to another link by itself, then runs out of them.
 grabs=[{id:4,name:'Night <b>Ferry',state:'fetching',at:1,count:3,tried:1,parts:1,progress:.5,size:4e9,speed:9e6,host:'x.test',error:'',why:'Link is offline'}]
 await page('now');await until(/Trying 2 of 3/);assert(await js("!document.querySelector('[data-act=g-retry]')"));calls=[]
 grabs[0]={...grabs[0],state:'failed',at:3,tried:3,error:'No working link right now'};await until(/No working link right now\. The last one said: Link is offline/)
 await press('g-retry:4');await wait(200);assert.deepEqual(calls.pop().slice(0,2),['POST','/api/get/4/retry'])
 await press('g-remove:4');await wait(200);assert.equal(calls.length,0,'asks first');await press('g-remove:4');await wait(200);assert.deepEqual(calls.pop().slice(0,2),['DELETE','/api/get/4']);grabs=[]
 await page('browse');await until(/Night Ferry/)
 // A game: releases, with the host the account covers first and parts kept together.
 await js("document.querySelector('.card').click()");await until(/Installs like any game/);await shot('game')
 assert.match(await text(),/A quiet harbour town/);const rows=await js("[...document.querySelectorAll('#page section > .row')].map(r=>r.innerText)")
 assert.equal(rows.length,4,'two releases from two catalogs');assert.match(rows[0],/EUR 5\.xx Base FPKG[\s\S]*vikingfile\.com through TorBox[\s\S]*3 hosts/);assert.match(rows[2],/Dump[\s\S]*ShadowMountPlus[\s\S]*2 parts/);assert(!/Broken|Bad/.test(rows.join()))
 calls=[];await press('take:0/0');await until(/Asked for Night Ferry/);assert.deepEqual(calls,[['POST','/api/torbox',{link:'https://vikingfile.com/f/1',dir:'/data/homebrew',password:'s3cret'}]])
 // Parts go in order. Escape leaves a game.
 await page('browse');await js("document.querySelector('.card').click()");await until(/Installs like any game/);calls=[];await press('take:2/0');await until(/Asked for/);assert.deepEqual(calls.map(c=>c[2].link),['https://datanodes.to/a','https://datanodes.to/b'])
 await page('browse');await js("document.querySelector('.card').click()");await until(/Installs like/);await js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))");assert.equal(await js('view+!!game'),'browsefalse')
 // Without an account it says so, and offers nothing it cannot do.
 torbox=false;await wait(1700);await js("document.querySelector('.card').click()");await until(/need TorBox/);assert.equal(await js("document.querySelectorAll('[data-act=take]').length"),0);torbox=true;await wait(1700)
 await page('settings');await until(/Install while downloading/);await press('set:pkg_auto_delete');await wait(200);assert.deepEqual(calls.pop(),['POST','/api/settings',{pkg_auto_delete:false}]);await shot('settings')
 // The speed limit goes through its steps, and then back to none.
 assert.match(await text(),/Speed limit[\s\S]*Off/);await press('limit');await wait(200);assert.deepEqual(calls.pop(),['POST','/api/settings',{limit:50e6}]);limit=50e6;await until(/50 MB\/s/);await press('limit');await wait(200);assert.deepEqual(calls.pop()[2],{limit:25e6});limit=5e6;await until(/5 MB\/s/);await press('limit');await wait(200);assert.deepEqual(calls.pop()[2],{limit:0});limit=0
 torbox=false;auth={state:'waiting',code:'K7QX',friendly:'torbox.app/link',url:'https://torbox.app/link'};await until(/K7QX/);auth=null;torbox=true
 // Every control can be reached with a controller.
 stream={id:2,name:'Hollow.Coast.v1.04.pkg',state:'streaming',size:48e9,inst_bytes:29.8e9,speed:86e6,eta:212}
 for(const p of ['now','browse','torbox','games','settings']){
  await page(p);await wait(1700)
  const missed=await js("(()=>{const all=[...document.querySelectorAll('button,input')].filter(n=>!n.disabled&&n.offsetParent),seen=new Set([all[0]]),queue=[all[0]];while(queue.length){const n=queue.pop();for(const d of ['up','down','left','right']){n.focus();move(d);const m=document.activeElement;if(!seen.has(m)){seen.add(m);queue.push(m)}}}return all.filter(n=>!seen.has(n)).map(n=>n.innerText||n.name)})()")
  assert.deepEqual(missed,[],p+' is reachable by controller')
 }
 // Left gets back to the menu from deep in a long list.
 await page('torbox');await wait(300)
 const reached=await js("(()=>{library=Array.from({length:60},(_,i)=>({id:i,kind:'web',name:'Game '+i+'.pkg',size:1e9,ready:true,files:[{id:0,name:'Game '+i+'.pkg'}]}));search='';draw();const all=document.querySelectorAll('#page .row button');return [20,59].map(i=>{all[i].focus();all[i].scrollIntoView({block:'center'});move('left');return !!document.activeElement.dataset.go})})()")
 assert.deepEqual(reached,[true,true],'the menu is one press away')
 w.setContentSize(390,844);for(const p of ['now','browse','torbox','games','settings']){await page(p);await wait(300);await shot('phone-'+p)}
 await page('games');await press('own:PPSA00000');await wait(300);await shot('phone-own')
 // On the console the D-pad is arrow keys and X is a click wherever the pointer rests.
 w.setContentSize(1920,1080);await w.loadURL(base,{userAgent:'Mozilla/5.0 (PlayStation; PlayStation 5/14.42)'});await page('now');await until(/62%/);await wait(400)
 w.focus();w.webContents.focus()
 const at=k=>js("(()=>{const b=document.querySelector('"+k+"').getBoundingClientRect();return {x:Math.round(b.left+b.width/2),y:Math.round(b.top+b.height/2)}})()")
 const point=async k=>{const p=typeof k==='string'?await at(k):k;w.webContents.sendInputEvent({type:'mouseMove',...p});await wait(80);return p}
 const x=async p=>{for(const type of ['mouseDown','mouseUp'])w.webContents.sendInputEvent({type,...p,button:'left',clickCount:1});await wait(600)}
 const arrow=async k=>{for(const type of ['keyDown','keyUp'])w.webContents.sendInputEvent({type,keyCode:k});await wait(80)}
 const pause='[data-k="s-pause:"]',stop='[data-k="s-stop:"]',focus=k=>js("document.querySelector('"+k+"').focus()")
 // Highlight moved to Stop while the pointer still rests on Pause: X means Stop, and once only.
 calls=[];let p=await point(pause);await focus(pause);await arrow('Right');assert.equal(await js('document.activeElement.dataset.k'),'s-stop:')
 await x(p);assert.deepEqual(calls,[],'one press asks first');await until(/Press again/);await x(p);assert.deepEqual(calls,[['POST','/api/stream/cancel',null]])
 // The pointer moves again: X means what is under it.
 calls=[];p=await point('[data-go=games]');await x(p);assert.equal(await js('view'),'games')
 // The D-pad carries on from the clicked control.
 await until(/Undertow/);await js("document.activeElement.blur()");await arrow('Down');assert.match(await js('document.activeElement.dataset.k'),/^own:/,'down from the bar is the page');for(let n=0;n<5&&!await js('document.activeElement.dataset.go');n++)await arrow('Up');await arrow('Right');assert.equal(await js('document.activeElement.dataset.go'),'now')
 // A click on nothing presses the highlighted control.
 p=await point({x:1100,y:8});await x(p);assert.equal(await js('view'),'now')
 w.setContentSize(1920,1080);await w.loadURL(base+'start');await wait(4500);await shot('start')
 assert.deepEqual(errors.filter(e=>!/ERR_|Failed to load|CORS/.test(e)),[])
 console.log('Relay PS5 page passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
