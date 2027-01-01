process.env.RELAY_ENGINE_EXTERNAL='1'
const {app,BrowserWindow,net,dialog}=require('electron')
const assert=require('node:assert/strict')
const fs=require('node:fs')
const dir=fs.mkdtempSync(require('node:path').join(require('node:os').tmpdir(),'relay-integrations-'))
app.setPath('userData',dir)
app.setPath('downloads',dir)
const original=net.fetch.bind(net)
let freeBytes=60e9
let cloudRows=[],refuse=false,sent=false,folderSend,ran,mockStatus='running',heldCheckDelay=0
net.fetch=async (url,options)=>{
 const u=new URL(url)
 const result=data=>Response.json({success:true,data})
 if(u.hostname==='api.torbox.app'){
 assert.equal(options.headers.Authorization,'Bearer demo')
 if(u.pathname.endsWith('hosters'))return result([{status:true,domains:['example.org']}])
 if(u.pathname.endsWith('checkcached')){if(heldCheckDelay)await new Promise(r=>setTimeout(r,heldCheckDelay));const hashes=JSON.parse(options.body).hashes;return result(Object.fromEntries(hashes.filter(h=>[heldHash,heldGood].includes(h)).map(h=>[h,{name:'Hades_2_PPSA36082.pkg',size:45e9,files:[{name:'Hades_2_PPSA36082.pkg',short_name:'Hades_2_PPSA36082.pkg',size:45e9}]}])))}
 if(u.pathname.endsWith('mylist'))return result(cloudRows)
 if(u.pathname.endsWith('createwebdownload')){
 const link=options.body.get('link');submitted.push(link)
 if(link.includes('dead'))return Response.json({success:false,error:'BAD_LINK',detail:'File not found'},{status:400})
 if(link.includes('gone')){cloudRows=[{id:50,original_url:link,download_state:'failed (Host)'}];return result({webdownload_id:50})}
 if(link.includes('good')){cloudRows=[...cloudRows,{id:51,original_url:link,size:45e9,progress:1,download_state:'cached',download_present:true,files:[{id:0,name:'Hades_2_PPSA36082.pkg',size:45e9}]}];return result({webdownload_id:51})}
 await new Promise(r=>setTimeout(r,2500))
 if(refuse)return Response.json({success:false,detail:'Daily limit reached'})
 return result({webdownload_id:42})
 }
 if(u.pathname.endsWith('requestdl/batch')){
  const file=u.searchParams.get('file_ids')
  assert(file&&!u.searchParams.has('file_id'))
  const host=forcedHosts.shift()||'example.org'
  return result([{success:true,file_id:Number(file),url:'https://'+host+'/batch?attempt='+probeLinks?.length}])
 }
 if(u.pathname.endsWith('requestdl')){
  const name=u.searchParams.has('append_name')?'named':'file'
  const host=forcedHosts.shift()||'example.org'
  return result('https://'+host+'/'+name+(probeLinks?'?attempt='+probeLinks.length:''))
 }
 }
 if(u.hostname==='api.github.com'){
 if(u.pathname.startsWith('/search'))return Response.json({items:[{full_name:'ps5-payload-dev/ftpsrv',stargazers_count:298,pushed_at:'2026-12-20',owner:{avatar_url:'https://avatars.test/a.png'}}]})
 return Response.json([{tag_name:'v1',published_at:'2026-12-16',assets:[{name:'ftpsrv-ps5.elf',size:7,download_count:3,browser_download_url:'https://github.com/ps5-payload-dev/ftpsrv/x/ftpsrv-ps5.elf'}]}])
 }
 if(u.hostname==='github.com')return new Response('payload')
 if(u.pathname==='/api/payload/send'){ran=u.searchParams.get('host')+':'+Buffer.from(options.body);return Response.json({ok:true})}
 if(u.hostname==='broken.test')return new Response('removed',{status:404})
 if(u.hostname==='backup.test'){
 assert(!options.headers.Range)
 return new Response(fs.readFileSync(dir+'/sample.zip'))
 }
 if(u.hostname==='locked.test')return new Response(fs.readFileSync(dir+'/locked.zip'))
 if(u.hostname.endsWith('example.org')&&options?.headers?.Range){
 if(rangeDown)return new Response('missing',{status:404})
 // The download code asks for one byte to learn the size. The small fixture has no ranges.
 if(options.headers.Range==='bytes=0-0')return new Response('fixture')
 const m=options.headers.Range.match(/bytes=(\d+)-(\d+)/)
 const data=Buffer.alloc(Number(m[2])-Number(m[1])+1)
 if(m[1]==='0')data.write('\x7fFIH')
 return new Response(data,{status:206,headers:{'content-range':'bytes '+m[1]+'-'+m[2]+'/45000000000'}})
 }
 if(u.hostname==='example.org')return new Response('fixture')
 if(u.hostname==='127.0.0.1'){
 if(options.method==='POST'){
 const payload=JSON.parse(options.body)
 if(u.pathname.endsWith('fs/stat'))return Response.json({exists:false})
 if(u.pathname.endsWith('pkg/install/stop')){
 assert.deepEqual(payload,{job:'j1'})
 installState='cancelled'
 return Response.json({ok:true})
 }
 if(payload.kind==='upload_dir'){
 folderSend=payload.request
 return Response.json({id:'folder'})
 }
 if(u.pathname.endsWith('remote/probe')){probed=payload.url;probeLinks?.push(probed)
 const unavailable=probeDown||failuresLeft>0
 if(failuresLeft>0)failuresLeft--
 return unavailable?Response.json({error:'could not reach the package URL'},{status:502}):badPackage?Response.json({error:'not a package at '+payload.url},{status:502}):Response.json({content_id:'UP0001-PPSA36082_00-X',title:'Hades II',title_id:'PPSA36082',app_ver:'01.000',category:'gd',total_size:45e9})}
 if(payload.kind==='install'){installed=payload.request;return Response.json({id:'pkg'})}
 assert.equal(payload.request.dest,'/data/demo.bin')
 assert.equal(fs.readFileSync(payload.request.src,'utf8'),'fixture')
 sent=true
 return Response.json({id:'mock'})
 }
 if(u.pathname.endsWith('pkg/install/status'))return Response.json(installStalled?{phase:'failed',reason:'stalled',verdict:'failed',stopped:{covered:91,total:100,rereading:false,same_as_before:false},metrics:{served_bytes:installStalledBytes,total_bytes:installStalledTotal}}:{phase:installState==='done'?'done':'deliver',verdict:installState==='done'?(unverifiedMode?'unverified':'installed'):null,metrics:{served_bytes:installed?.options?.proxy_link===false?0:3,total_bytes:7}})
 if(sent&&u.pathname.endsWith('/queue')&&mockStatus==='offline')throw Error('engine unavailable')
 if(sent&&u.pathname.endsWith('/queue')&&mockStatus==='missing')return Response.json({items:[]})
 if(sent&&u.pathname.endsWith('/queue'))return Response.json({items:[{id:'pkg',kind:'install',job_id:'j1',status:installState,error:installState==='failed'?'Timed out at https://example.org/private':''},{id:'mock',status:mockStatus,progress:{bytes_sent:512,total_bytes:1024}},{id:'folder',status:'running',progress:{bytes_sent:10}}]})
 if(u.pathname.endsWith('consoles'))return Response.json({consoles:[{host:'192.0.2.1'}]})
 if(u.pathname.endsWith('/ps5/volumes'))return Response.json({volumes:[{path:'/data',writable:true,total_bytes:100e9,free_bytes:freeBytes}]})
 if(u.pathname.endsWith('ddp-status'))return Response.json({system_version:'14420001'})
 if(u.pathname.endsWith('/ps5/process/list'))return Response.json({truncated:false,processes:[{kind:'payload',name:'kstuff.elf'},{kind:'payload',name:'shadowmountplus.elf'},{kind:'system',name:'SceShellUI'}]})
 if(u.pathname.endsWith('/ps5/console-tasks'))return Response.json({ok:true,supported:true,tasks:consoleTasks})
 if(u.pathname.endsWith('/ps5/apps/installed'))return Response.json({titles:[]})
 return Response.json(u.pathname.endsWith('version')?{version:'test'}:{items:[]})
 }
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 throw Error('Unexpected request')
}
const heldHash=require('node:crypto').createHash('md5').update('https://example.org/held-gone').digest('hex'),heldGood=require('node:crypto').createHash('md5').update('https://example.org/held-good').digest('hex'),submitted=[]
let probeLinks=null,failuresLeft=0,rangeDown=false
let probed,badPackage=false,probeDown=false,installed,installState='running',installStalled=false,installStalledBytes=50959433,installStalledTotal=4733178953,unverifiedMode=false,consoleTasks=[],forcedHosts=[]
let confirmation,answer=1
dialog.showMessageBox=async(_win,options)=>{confirmation=options;return {response:answer}}
require('../desktop/index')
app.whenReady().then(async()=>{
 const win=await new Promise(r=>app.once('browser-window-created',(_,w)=>r(w)))
 await new Promise(r=>win.webContents.once('did-finish-load',r))
 const send=win.webContents.send.bind(win.webContents)
 let capturedPrompt=false
 win.webContents.send=(channel,...args)=>{
 send(channel,...args)
 if(channel==='relay-prompt'){
 confirmation=args[0].options
 const choice=answer
 setTimeout(async()=>{
 if(!capturedPrompt){capturedPrompt=true;fs.writeFileSync('/tmp/relay-install-prompt.png',(await win.webContents.capturePage()).toPNG())}
 win.webContents.executeJavaScript(`{
 const d=document.querySelector('#installPrompt')
 if(!d.open)throw Error('Install prompt did not open')
 // The window no longer offers streaming through this PC (1), but installs started that way still use the code.
 if(currentPrompt.options.installOptions)replyPrompt(${choice})
 else d.querySelector('[data-choice="${choice}"]').click()
 }`).catch(e=>console.error(e))
 },50)
 }
 }
 const js=code=>win.webContents.executeJavaScript(code).catch(e=>{console.error(code);throw e})
 try{
 await js("localStorage.relaySetupComplete='1'");await new Promise(r=>setTimeout(r,1200));await js('modal.open&&modal.close()')
 await js("go('TorBox')")
 for(let n=0;n<30&&!await js("document.querySelector('main').innerText.includes('TorBox is optional')");n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await js("document.querySelector('main').innerText"),/TorBox is optional[\s\S]*Direct downloads, your library and PS5 connections work without TorBox/)
 assert.equal(await js("!!document.querySelector('main #url')"),false)
 await js("document.querySelector('[data-a=torboxConfig]').click()")
 assert.equal(await js("modal.open"),true)
 await js("new Promise(resolve=>{modal.addEventListener('close',()=>resolve(true),{once:true});modal.close()})")
 assert(await js("!modal.open&&getComputedStyle(modal).display==='none'"),'Closed Connections dialog is hidden')
 await js("document.querySelector('#settings').onclick()")
 await new Promise(r=>setTimeout(r,100))
 fs.writeFileSync('/tmp/relay-connections.png',(await win.webContents.capturePage()).toPNG())
 assert(await js("getComputedStyle(modal).display==='grid'&&modal.getBoundingClientRect().width<=innerWidth"),'Connections uses a responsive grid and fits the window')
 const profile=await js("api('profile','192.0.2.1')")
 assert.equal(profile.capabilities.fakePackage,true)
 assert.equal(profile.capabilities.shadowMount,true)
 assert.equal(profile.capabilities.compressedGames,null)
 assert.deepEqual(profile.payloads.names,['kstuff.elf','shadowmountplus.elf'])
 const status=await js("document.querySelector('#engine').textContent")
 console.log(status)
 assert.match(status,/ONLINE/)
 await js("$('#profileName').value='Living room';$('#addr').value='192.0.2.1';$('#dest').value='/data';modal.querySelector('[data-a=profileSave]').click()")
 for(let n=0;n<30&&!await js("$('#profileSelect').value==='Living room'");n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(await js("$('#profileSelect').value"),'Living room')
 await js("modal.querySelector('[data-a=profileUse]').click()")
 assert.equal(await js("localStorage.addr"),'192.0.2.1')
 await js("modal.querySelector('[data-a=profileRemove]').click()")
 assert.equal(await js("$('#profileSelect').value"),'')
 await js("modal.querySelector('[data-a=notifications]').click()")
 for(let n=0;n<30&&(await js("api('preferences')")).notifications;n++)await new Promise(r=>setTimeout(r,100))
 assert.equal((await js("api('preferences')")).notifications,false)
 await js("modal.querySelector('[data-a=notifications]').click()")
 for(let n=0;n<30&&!(await js("api('preferences')")).notifications;n++)await new Promise(r=>setTimeout(r,100))
 assert.equal((await js("api('preferences')")).notifications,true)

 assert(await js(`document.querySelector('[data-a=saveKey]').getBoundingClientRect().bottom<innerHeight`))
 await js(`document.querySelector('#key').value='demo';document.querySelector('[data-a=saveKey]').click()`)
 for(let n=0;n<60 && await js("document.querySelector('#key').disabled");n++)await new Promise(r=>setTimeout(r,100))
 const feedback=await js("document.querySelector('#torstate').textContent")
 console.log(feedback)
 assert.match(feedback,/Verified/)
 assert.equal(await js("document.querySelector('#key').value"),'')
 await js(`new Promise(resolve=>{modal.addEventListener("close",()=>resolve(true),{once:true});modal.close()})`)
 await js(`sources=[{id:'sample',name:'Sample'}];cache.set('sample',[{title:'Hades 2',id:'PPSA36082',cover:'${process.env.RELAY_COVER||"relay.png"}',links:[{name:'USA 5.xx Base',url:'https://example.org/demo'}]}]);rebuild();detail(games[0])`)
 for(let i=0;i<50&&!await js('!!suggestion');i++)await new Promise(r=>setTimeout(r,100))
 assert(await js("!$('#options').open && suggestion.cloud"))
 await js("toCloud([{game:brief(selected),name:'',run:()=>api('submit','https://example.org/demo')}]);0")
 for(let i=0;i<50&&await js('view!=="TorBox"');i++)await new Promise(r=>setTimeout(r,100))
 assert.equal(await js("view"),'TorBox')
 const cloudText=()=>js("$('#cloudList').innerText"),until=async pattern=>{for(let n=0;n<90&&!pattern.test(await cloudText());n++)await new Promise(r=>setTimeout(r,100));assert.match(await cloudText(),pattern)}
 const snap=async name=>fs.writeFileSync('/tmp/relay-'+name+'.png',(await win.webContents.capturePage()).toPNG())
 assert.match(await cloudText(),/HADES 2[\s\S]*Sending to TorBox/i)
 for(let n=0;n<50&&await js("!!$('#bootSplash')");n++)await new Promise(r=>setTimeout(r,50))
 assert(await js("$('#cloudList .thumb img').decode().then(()=>true)"))
 assert(await js("!!$('#cloudList .sweep')"));await new Promise(r=>setTimeout(r,300));await snap('cloud-sending')
 await until(/Accepted/)
 const item={id:42,name:'Test game.rar',size:2048,download_state:'downloading',progress:.42,download_speed:1024,eta:90,files:[]}
 cloudRows=[item]
 await until(/HADES 2[\s\S]*Test game\.rar[\s\S]*Downloading · 2\.0 KB · 42% · 1\.0 KB\/s · 1m 30s left/i)
 assert.doesNotMatch(await cloudText(),/Accepted/);await snap('cloud-progress')
 cloudRows=[{...item,progress:1,download_state:'cached',download_present:true,files:[{id:1,name:'Test game.rar',size:2048}]}]
 await until(/Ready to download/)
 assert(await js("!!$('#cloudList [data-a=archiveInstall]')&&!$('#cloudList .sweep')"))
 refuse=true
 await js("$('#url').value='https://example.org/demo';$('[data-a=submit]').click()")
 await until(/Could not send · Daily limit reached/)
 refuse=false;await js("$('[data-a=resubmit]').click()");await until(/Sending to TorBox/)
 await new Promise(r=>setTimeout(r,3000));assert.doesNotMatch(await cloudText(),/Sending|Could not/)
 await js("api('pull',42,1,'demo.bin')")
 for(let i=0;i<50;i++){
 if((await js("api('list')"))[0].status==='Complete')break
 await new Promise(r=>setTimeout(r,100))
 }
 await js("api('list').then(l=>api('send',l[0].id,'192.0.2.1','/data'))")
 assert(sent)
 await js("go('Downloads')")
 await new Promise(r=>setTimeout(r,2500))
 await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/Copying to PS5[\s\S]*50%\n512 B \/ 1\.0 KB/)
 assert(!await js("!!$('#jobs [data-a=clear]')||!!$('#jobs [data-a=erase]')||!!$('#jobs [data-a=send]')"),'no clear or delete while sending')
 await assert.rejects(win.webContents.executeJavaScript("api('list').then(l=>api('clear',l[0].id))"),/finish/)
 for(const state of ['offline','missing','running']){
 mockStatus=state
 await new Promise(r=>setTimeout(r,2300))
 const [j]=await js("api('list')")
 assert.equal(j.engineOffline,state==='offline')
 assert.equal(j.checkingQueue,state==='missing')
 assert.equal(j.step,'sending')
 assert.equal(j.idle,false)
 assert.equal(j.ps.bytes,512)
 if(state==='offline')await assert.rejects(js("api('list').then(l=>api('erase',l[0].id))"),/finish/)
 }
 mockStatus='done';await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/ON PS5/)
 fs.mkdirSync(dir+'/PPSA12345-app/sce_sys',{recursive:true});fs.writeFileSync(dir+'/PPSA12345-app/sce_sys/param.json','{"titleId":"PPSA12345"}')
 fs.writeFileSync(dir+'/check','test')
 require('node:child_process').execFileSync(require('node:path').join(__dirname,'..','vendor',process.platform+'-'+process.arch,process.platform==='win32'?'7z.exe':'7zz'),['a','-pDLPSGAME.COM',dir+'/sample.zip',dir+'/check',dir+'/PPSA12345-app'])
 require('node:child_process').execFileSync(require('node:path').join(__dirname,'..','vendor',process.platform+'-'+process.arch,process.platform==='win32'?'7z.exe':'7zz'),['a','-psecret',dir+'/locked.zip',dir+'/check',dir+'/PPSA12345-app'])
 await js("api('add','https://broken.test/sample.zip',['https://backup.test/sample.zip'],'demo')")
 for(let i=0;i<50;i++){
 if((await js("api('list')"))[1].folder)break
 await new Promise(r=>setTimeout(r,100))
 }
 const job=(await js("api('list')"))[1]
 assert.equal(job.fallbackHost,'backup.test')
 assert.equal((await js("api('downloaded')"))[0],'demo')
 assert.equal(fs.readFileSync(job.folder+'/check','utf8'),'test')
 assert.equal(await js("modal.open||!!$('#autoExtract')"),false,'no question, no checkbox')
 assert(fs.existsSync(job.file))
 const shot=async name=>{await js('jobs()');await new Promise(r=>setTimeout(r,300));fs.writeFileSync('/tmp/relay-'+name+'.png',(await win.webContents.capturePage()).toPNG())}
 const buttons=()=>js("jobs().then(()=>[...document.querySelectorAll('#jobs .row')].find(r=>r.innerText.includes('manual.zip')).innerText)")
 await js("api('add','https://locked.test/PPSA36082-manual.zip')")
 for(let i=0;i<50&&!(await js("api('list')"))[2]?.extractError;i++)await new Promise(r=>setTimeout(r,100))
 let text=await buttons();assert.match(text,/HADES 2/i);assert(/needs a password/.test(text)&&/Extract/.test(text)&&!/Send to PS5/.test(text),text);await shot('extract')
 const manual=(await js("api('list')"))[2].id
 await assert.rejects(win.webContents.executeJavaScript("api('send','"+manual+"','192.0.2.1','/data')"),/Extract this archive first/)
 await js("$('#jobs [data-a=unpack]').click()")
 for(let n=0;n<50&&!await js('modal.open');n++)await new Promise(r=>setTimeout(r,100))
 await js("$('#password').value='secret';modal.querySelector('[data-a=extract]').click()")
 for(let i=0;i<50&&(await js("api('list')"))[2].step!=='send';i++)await new Promise(r=>setTimeout(r,100))
 assert.equal(await js('modal.open'),false)
 text=await buttons();assert(/Send to PS5/.test(text)&&!/^Extract$/m.test(text),text);await shot('send')
 await js("$('#jobs [data-i=\""+manual+"\"][data-a=send]').click()")
 for(let i=0;i<50&&!folderSend;i++)await new Promise(r=>setTimeout(r,100))
 assert.equal(folderSend.dest_root,'/data/homebrew/PPSA12345')
 assert(fs.existsSync(folderSend.src_dir+'/sce_sys/param.json'))
 await new Promise(r=>setTimeout(r,2300));await shot('sending')
 await js("go('Discover')");await new Promise(r=>setTimeout(r,1200))
 const dockText=()=>js("$('#dock').innerText")
 assert.match(await dockText(),/HADES 2[\s\S]*To PS5 · 43%/i);await snap('dock')
 assert.equal(await js("getComputedStyle(document.querySelector('main')).paddingBottom"),await js("80+$('#dock').offsetHeight+'px'"))
 await js("go('Homebrew')");await new Promise(r=>setTimeout(r,500))
 assert.match(await js("$('.brew').innerText"),/FTP SERVER[\s\S]*298/i)
 assert(await js("document.documentElement.scrollWidth<=innerWidth"));await snap('homebrew')
 await js("$('.brew [data-a=brewGet]').click()")
 for(let n=0;n<40&&!await js('modal.open');n++)await new Promise(r=>setTimeout(r,50))
 await snap('homebrew-get');await js("$('[data-a=brewFile]').click()")
 for(let n=0;n<50&&!/Run on PS5/.test(await js("$('#jobs')?.innerText||''"));n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await js("$('#jobs').innerText"),/FTP SERVER/i)
 await js("$('#jobs [data-a=run]').click()")
 for(let n=0;n<50&&!ran;n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(ran,'192.0.2.1:payload')
 await new Promise(r=>setTimeout(r,500));assert.match(await js("$('#jobs').innerText"),/STARTED ON PS5/)
 await js("api('list').then(l=>api('erase',l.find(j=>j.name.endsWith('.elf')).id))")
 console.log('Dock, homebrew and payload run passed')
 const first=(await js("api('list')"))[0]
 await js("api('erase','"+first.id+"')")
 assert(!fs.existsSync(first.file))
 await js("api('clear','"+job.id+"')")
 assert(fs.existsSync(job.file))
 assert.deepEqual((await js("api('list')")).map(j=>j.id),[manual])
 await js("api('pull',42,1,'Demo.pkg')")
 assert.equal((await js("api('list')")).filter(j=>j.unpacking).length,0)
 const pkg=async()=>(await js("api('list')")).find(j=>j.name==='Demo.pkg')
 for(let n=0;n<50&&(await pkg())?.step!=='send';n++)await new Promise(r=>setTimeout(r,100))
 await js("go('Downloads')");await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/Install on PS5/)
 await js("$('#jobs [data-i=\""+(await pkg()).id+"\"][data-a=send]').click()")
 for(let n=0;n<50&&!installed;n++)await new Promise(r=>setTimeout(r,100))
 assert.deepEqual(installed,{source:{host_file:(await pkg()).file}})
 await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/Installing on PS5[\s\S]*42%\n3 B \/ 7 B/);await snap('install')
 installState='done';await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/DEMO\.PKG[\s\S]*Title registration unverified/i)
 for(const n of [1,2])await js("api('pull',42,"+(n+10)+",'Set.part"+n+".rar')")
 const parts=(await js("api('list')")).filter(j=>j.name.startsWith('Set.'))
 assert.equal(new Set(parts.map(j=>require('node:path').dirname(j.file))).size,1,'parts share a folder')
 for(let n=0;n<60&&!(await js("api('list')")).find(j=>j.name==='Set.part1.rar').extractError;n++)await new Promise(r=>setTimeout(r,100))
 assert((await js("api('list')")).find(j=>j.name==='Set.part1.rar').extractError,'tried once all parts arrived')
 await js("cache.set('sample',[{title:'Hades 2',id:'PPSA36082',cover:'"+(process.env.RELAY_COVER||'relay.png')+"',links:[{name:'USA 5.xx Base',url:'https://example.org/demo'},{name:'Fpkg - Viki',url:'https://example.org/small'}]}]);rebuild();detail(games[0])")
 for(let n=0;n<50&&!await js("!!$('[data-a=fullSize]')");n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await js("$('#suggestion').innerText"),/FPKG[\s\S]*Smaller version[\s\S]*Full-size version/i);await snap('smaller')
 installed=null;installState='running'
 cloudRows=[{id:43,name:'Hades 2 PPSA36082.pkg',size:45e9,download_state:'cached',progress:1,download_present:true,files:[{id:7,name:'Hades_2_PPSA36082.pkg',size:45e9}]},{id:44,name:'Split',size:9,download_state:'cached',progress:1,download_present:true,files:[{id:1,name:'Game_0.pkg',size:4},{id:2,name:'Game_1.pkg',size:5}]}]
 await js("go('TorBox')");for(let n=0;n<60&&!await js("!!$('#cloudList [data-a=stream]')");n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(await js("document.querySelectorAll('#cloudList [data-a=stream]').length"),1,'split packages are not streamed');await new Promise(r=>setTimeout(r,600));await snap('stream')
 const before=(await js("api('list')")).length
 const cancelled=async(why,key='PPSA36082')=>{
 confirmation=null;answer=0
 assert.equal(await js("api('stream','43','7','Hades.pkg',"+JSON.stringify(key)+",'192.0.2.1')"),false,why)
 assert.equal(installed,null,why);assert.equal((await js("api('list')")).length,before,why)
 return confirmation.installOptions
 }
 let offer
 for(const broken of ['bad','down']){
 badPackage=broken==='bad';probeDown=broken==='down';probeLinks=[]
 offer=await cancelled(broken+' package, cancelled')
 assert.equal(offer.localOnly,true,'a package TorBox cannot serve is only offered through this PC')
 assert.match(offer.notes.join(' '),/goes through this PC/);assert.doesNotMatch(JSON.stringify(confirmation),/example\.org/)
 assert.equal(new Set(probeLinks).size,broken==='bad'?1:3,'a fresh link for each try')
 }
 assert.deepEqual(probeLinks.map(l=>new URL(l).pathname),['/file','/named','/batch'])
 badPackage=probeDown=false;probeLinks=[];failuresLeft=1
 offer=await cancelled('works on the second link')
 assert.equal(probeLinks.length,2);assert.equal(offer.localOnly,false)
 probeLinks=null
 freeBytes=10e9
 offer=await cancelled('console is full')
 assert.equal(offer.psLow,true);assert.deepEqual(offer.drives.map(d=>d.free),[10e9])
 freeBytes=60e9
 for(const key of ['PPSA21564','PPSA36082',null]){
 offer=await cancelled('cancelled for '+key,key)
 if(key==='PPSA21564')assert.match(offer.notes.join(' '),/PPSA21564.*PPSA36082.*Saves and DLC/)
 else assert.deepEqual(offer.notes,[])
 }
 answer=1
 await js("localStorage.addr='192.0.2.1';$('#cloudList [data-a=stream]').click()")
 for(let n=0;n<50&&!installed;n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(probed,'https://example.org/file')
 assert.deepEqual([installed.source,installed.options],[{url:'https://example.org/file'},{proxy_link:true}])
 await assert.rejects(win.webContents.executeJavaScript("api('stream','43','7','Hades.pkg',null,'192.0.2.1')"),/already on its way/)
 await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/TORBOX → PC → PS5\nHADES 2\nInstalling on PS5/);await snap('streaming')
 assert.doesNotMatch(await js("$('#jobs').innerText"),/No pending downloads/)
 const saved=JSON.parse(fs.readFileSync(app.getPath('userData')+'/queue.json')).find(j=>j.cloud)
 assert(!JSON.stringify(saved).includes('https://example.org/'),'signed download URL is not saved')
 assert.equal(require('../desktop/queue').restore(app.getPath('userData')+'/queue.json').find(j=>j.cloud).status,'Complete')
 installState='failed';await new Promise(r=>setTimeout(r,2500));installed=null
 await js('jobs()')
 const failedText=await js("$('#jobs').innerText")
 assert.match(failedText,/Check the console address[\s\S]*Retry install/i)
 assert.doesNotMatch(failedText,/example.org\/private/)
 await js(`$('#jobs [data-a=doctor][data-i="${saved.id}"]').click()`)
 for(let n=0;n<30&&!await js("modal.open");n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await js("modal.innerText"),/Transfer Doctor[\s\S]*Transfer needs attention/i)
 assert.doesNotMatch(await js("modal.innerText"),/example.org|private/)
 await js("modal.close()")

 answer=0
 assert.equal(await js("api('stream','43','7','Hades.pkg','PPSA21564','192.0.2.1')"),false)
 assert.match(confirmation.installOptions.notes.join(' '),/Saves and DLC/)
 assert.equal(installed,null)
 answer=1;installState='running'
 await js("api('list').then(l=>api('send',l.find(j=>j.cloud).id,'192.0.2.1'))");assert(installed,'retry asks for a new link')
 installStalled=true;installState='failed';await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/stalled stream[\s\S]*1% served[\s\S]*before retrying/)
 assert.match(await js("$('#jobs').innerText"),/Switch to direct/i)
 installState='running';installed=null
 const tracker=require('../desktop/files'),sample=tracker.streamSample
 tracker.streamSample=(...args)=>{
 const reading=sample(...args)
 return reading&&{...reading,stalled:true}
 }
 installStalled=false
 await js("api('list').then(l=>api('send',l.find(j=>j.cloud).id,'192.0.2.1'))");assert(installed)
 await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/Stream stalled[\s\S]*Switch to direct/i)
 const switchJob="api('list').then(l=>api('switchDirect',l.find(j=>j.cloud).id))"
 answer=0
 assert.equal(await js(switchJob),false)
 assert.equal(installState,'running')
 answer=1
 rangeDown=true
 await assert.rejects(win.webContents.executeJavaScript(switchJob),/package server returned HTTP 404/)
 assert.equal(installState,'running','a broken direct link must not stop the PC stream')
 assert.equal(installed.options.proxy_link,true)
 rangeDown=false
 assert.equal(await js(switchJob),true)
 assert.equal(installState,'cancelled')
 assert.equal(confirmation.defaultId,0)
 assert.equal(installed.options.proxy_link,false)
 tracker.streamSample=sample
 installState='done'
 await new Promise(r=>setTimeout(r,2500))
 installState='running'
 await js("api('stream','43','7','Hades.pkg',null,'192.0.2.1')")
 installState='done';await new Promise(r=>setTimeout(r,2500));await js('jobs()');assert.match(await js("$('#jobs').innerText"),/From TorBox[\s\S]*Title registration unverified/i)
 answer=2;installState='running';probeLinks=[];failuresLeft=1
 assert.equal(await js("api('stream','43','7','Hades.pkg',null,'192.0.2.1')"),true)
 assert.equal(installed.options.proxy_link,false,'direct mode sends the URL to the console')
 assert.equal(installed.source.url,probeLinks[1],'direct mode keeps the checked alternate link')
 probeLinks=null
 installState='done';await new Promise(r=>setTimeout(r,2500))
 await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/TORBOX → PS5 · DIRECT\nHADES 2\nInstall reported complete/i)
 answer=2;installState='running'
 assert.equal(await js("api('stream','43','7','Hades.pkg','PPSA36082','192.0.2.1')"),true)
 assert.equal(installed.options.proxy_link,false)
 assert.equal(installed.title_id,'PPSA36082')
 consoleTasks=[{kind:'install',state:'running',title_id:'PPSA36082',name:'Hades II',bytes_done:250,bytes_total:1000}]
 unverifiedMode=true;installState='done';await new Promise(r=>setTimeout(r,2500))
 await js('jobs()')
 assert.match(await js("$('#jobs').innerText"),/TORBOX → PS5 · DIRECT\nHADES 2\nDownloading on PS5[\s\S]*25%\n250 B \/ 1000 B/)
 assert.match(await js("directLine({consoleProgress:{state:'running',bytes:250,total:1000,speed:10,left:75}})"),/About 1m 15s left/)
 assert.match(await js("directLine({consoleProgress:{state:'waiting'}})"),/pulsing[\s\S]*directWait/)
 assert(!await js("!!$('#jobs .transferCard [data-a=resend]')"),'a running install is not offered again')
 assert.match(await js("directLine({consoleProgress:{state:'missing',bytes:250,total:1000}})"),/Last known 25%/)
 assert.doesNotMatch(await js("directLine({consoleProgress:{state:'missing',bytes:250,total:1000,speed:10,left:75}})"),/left|pulsing/)
 assert.doesNotMatch(await js("directLine({consoleProgress:{state:'waiting'}},false)"),/directWait|pulsing/)
 assert.match(await js("directLine({consoleProgress:{state:'completed'}})"),/task complete · Install unverified/)
 assert.match(await js("directSummary({verdict:'installed',consoleProgress:{state:'running',bytes:1,total:10}})"),/PS5 task · 10%/)
 assert.match(await js("directSummary({verdict:'installed',consoleProgress:{state:'failed',titleSeen:true}})"),/PS5 task failed/)
 await snap('live-direct')
 unverifiedMode=false;consoleTasks=[]
 await js("api('clear',"+JSON.stringify(saved.id)+")")
 cloudRows=[];submitted.length=0
 await js("cache.set('sample',[{title:'Hades 2',id:'PPSA36082',cover:'"+(process.env.RELAY_COVER||'relay.png')+"',links:[{name:'Fpkg - A',url:'https://example.org/dead'},{name:'Fpkg - B',url:'https://example.org/good'},{name:'Fpkg - C',url:'https://example.org/held-gone'}]}]);rebuild();detail(games[0])")
 for(let n=0;n<50&&!await js("!!suggestion");n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await js("$('#suggestion').innerText"),/Ready on TorBox/i);await snap('get')
 installed=null;installState='running'
 await js("$('[data-a=recommended]').click()")
 for(let n=0;n<250&&!await js("!!document.querySelector('[data-a=grabInstall]')");n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(installed,null,'nothing opens by itself');await js("document.querySelector('[data-a=grabInstall]').click()")
 for(let n=0;n<100&&!installed;n++)await new Promise(r=>setTimeout(r,100))
 assert.deepEqual(submitted,['https://example.org/held-gone','https://example.org/dead','https://example.org/good'],'held link first, then the rest in order')
 assert(installed,'installs from the ready button once a link works')
 for(let n=0;n<50&&await js("view!=='Downloads'");n++)await new Promise(r=>setTimeout(r,100))
 installState='done';await new Promise(r=>setTimeout(r,2500));await js("api('list').then(l=>api('clear',l.find(j=>j.cloud).id))")
 answer=0;installed=null;confirmation=null
 cloudRows=[];await js("api('grab',{game:{k:'y',title:'Manual'},routes:[{host:'example.org',urls:['https://example.org/good']}]});go('TorBox')")
 for(let n=0;n<150&&!/Ready to install/.test(await cloudText());n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await cloudText(),/MANUAL[\s\S]*Ready to install[\s\S]*Install on PS5/i);await snap('grabbed')
 await new Promise(r=>setTimeout(r,1500));assert.equal(confirmation,null,'the install window waits for a click');assert.equal(installed,null)
 answer=1
 await js("$('#cloudList [data-a=grabDrop]').click()");await new Promise(r=>setTimeout(r,1200));assert.doesNotMatch(await cloudText(),/Ready to install/)
 cloudRows=[]
 await js("api('grab',{game:{k:'x',title:'Broken'},routes:[{host:'example.org',urls:['https://example.org/dead']}],full:[{host:'example.org',urls:['https://example.org/good']}]})")
 for(let n=0;n<60&&!/No working link/.test(await cloudText());n++)await new Promise(r=>setTimeout(r,100))
 assert.match(await cloudText(),/BROKEN[\s\S]*No working link right now · Tried 1 link[\s\S]*Try again[\s\S]*Full-size version/i);await snap('grab-failed')
 await js("api('grabs').then(d=>api('grabDrop',d.grabs[0].id))")
 cloudRows=[];submitted.length=0;installed=null;installState='running'
 await js("localStorage.fw='14.42';localStorage.ready=JSON.stringify({time:0,rows:[['https://example.org/held-good','Hades_2_PPSA36082.pkg',45e9]]});cache.set('sample',[{title:'Hades 2',id:'PPSA36082',cover:'"+(process.env.RELAY_COVER||'relay.png')+"',links:[{name:'Fpkg - C',url:'https://example.org/held-good'}]}]);rebuild();heldCheckDelay=1200;void scanReady(true)")
 await js("go('Discover')");assert.match(await js("$('#readyShelf').innerText"),/READY TO INSTALL[\s\S]*HADES 2[\s\S]*41\.9 GB[\s\S]*Install/i)
 assert(await js("!!$('#readyShelf .instant')"),'Cached Ready to install result renders from saved TorBox data')
 await snap('ready')
 for(let n=0;n<30&&await js('readyBusy');n++)await new Promise(r=>setTimeout(r,100))
 heldCheckDelay=0
 await js("go('Ready')");assert.match(await js("main.innerText"),/All of them 1 GAMES/i)
 await js("$('[data-a=installNow]').click()")
 for(let n=0;n<250&&!await js("!!document.querySelector('[data-a=grabInstall]')");n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(installed,null,'nothing opens by itself');await js("document.querySelector('[data-a=grabInstall]').click()")
 
 for(let n=0;n<150&&!installed;n++)await new Promise(r=>setTimeout(r,100))
 assert.deepEqual([installed?.source.url,submitted],['https://example.org/file',['https://example.org/held-good']],'the ready button installs it')
 await new Promise(r=>setTimeout(r,2500));assert.equal((await js("api('grabs')")).grabs.length,0);assert.equal(await js('view'),'Downloads')
 installState='done';await new Promise(r=>setTimeout(r,2500));await js("api('list').then(l=>api('clear',l.find(j=>j.cloud).id))")
 installed=null;installState='running';answer=1
 assert.equal(await js("api('stream','43','7','Hades.pkg',null,'192.0.2.1')"),true)
 await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 const stoppable=(await js("api('list')")).find(j=>j.cloud&&j.ps?.status==='running')
 assert(stoppable,'PC stream is tracked as running')
 assert.match(await js("$('#jobs').innerHTML"),/cancelTransfer[^>]*aria-label="Stop Hades II PC stream"/)
 await js(`$('#jobs [data-a=cancelStream][data-i="${stoppable.id}"]').click()`)
 for(let n=0;n<30&&installState!=='cancelled';n++)await new Promise(r=>setTimeout(r,100))
 assert.equal(installState,'cancelled','X stops the active PC stream through PS5Upload')
 assert.equal(confirmation.buttons[1],'Stop stream')
 installed=null;installStalled=false;installStalledBytes=50959433;installStalledTotal=4733178953;installState='running';answer=1;forcedHosts=['cdn-a.example.org']
 assert.equal(await js("api('stream','43','7','Hades.pkg','PPSA36082','192.0.2.1')"),true)
 await new Promise(r=>setTimeout(r,2500));installStalledBytes=40.95e9;installStalledTotal=45e9;installStalled=true;installState='failed'
 await new Promise(r=>setTimeout(r,2500));await js('jobs()')
 const stalledJob=(await js("api('list')")).find(j=>j.cloud&&j.ps?.sourceHost==='cdn-a.example.org')
 assert.equal(stalledJob?.ps.reason,'stalled')
 assert.match(await js("$('#jobs').innerText"),/Retry PC stream/)
 answer=1;installStalled=false;installState='running';forcedHosts=['cdn-a.example.org','cdn-b.example.org']
 assert.equal(await js(`api('retryPCStream',${JSON.stringify(stalledJob.id)})`),true)
 assert.equal(new URL(installed.source.url).hostname,'cdn-b.example.org','retry skips the stalled CDN host')
 assert.equal(installed.options.proxy_link,true,'retry stays on the PC stream route')
 assert.match(confirmation.detail,/remove this unfinished download from PS5 Downloads/i)
 installState='done';await new Promise(r=>setTimeout(r,2500))
 console.log('Ready to install: one click passed')
 console.log('Smart links: held first, dead and failed links skipped, passed')
 console.log('Install straight from TorBox passed')
 console.log('Package install, shared parts and smaller version passed')
 console.log('Extract, send folder, clear and delete passed')
 console.log('Mirror, automatic extraction and PS5 progress passed')
 console.log('Mock TorBox and PS5Upload submission passed')
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
