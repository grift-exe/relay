const {app,Notification,BrowserWindow,ipcMain,dialog,shell,net,powerSaveBlocker,safeStorage}=require('electron')
const fs=require('node:fs'),path=require('node:path'),{pipeline}=require('node:stream/promises')
const {http,parse,direct}=require('./catalog')
const igdb=require('./igdb')
const {batch,save,restore,extract,tracker,archiveStart,tagPasswords,idPasswords}=require('./queue')
const files=require('./files')
const doctor=require('./doctor')
const {openBrowser,showBrowser,hideBrowser}=require('./relay-browser')
const handoff=require('./browser-handoff')
const {streamLink,prepareStream,samePackage}=require('./stream-check')
const rangeDownload=require('./range-download')
const {binaryPath,createBridge}=require('./engine-bridge')
const prospero=require('./prospero-bridge').createProspero({fetch:(...args)=>net.fetch(...args)})
let engineBridge
const engineUrl=route=>engineBridge.url(route)
let preferences={notifications:true}
function savePreferences(){store.write(path.join(app.getPath('userData'),'preferences.json'),preferences)}
const consoleInstall=require('./console-install'),installLine=require('./install-line'),store=require('./store')
const homebrew=require('./homebrew')
const recomp=require('./recomp')
const {grabber}=require('./grab')
// The two passwords the built-in sources use, tried after the listing's own.
const usualPasswords=['DLPSGAME.COM','SuperPSX','[DLPSGAME.COM]','(DLPSGAME.COM)']
const listedPasswords=new Map()
function learn(rows){
 for(const g of rows)if(g.passwords.length){
 const key=g.id||g.title.toLowerCase()
 listedPasswords.set(key,[...new Set([...(listedPasswords.get(key)||[]),...g.passwords])])
 }
 return rows
}
async function unpackJob(job,typed){
 const id=job.name.toUpperCase().match(/(?:PPSA|CUSA)\d{5}/)?.[0]
 const tries=typed?[typed]:[...new Set(['',...(listedPasswords.get(job.gameKey)||[]),...(listedPasswords.get(id)||[]),...tagPasswords(job.name),...tagPasswords(path.basename(job.file||'')),...usualPasswords,...idPasswords(job.name),...idPasswords(path.basename(job.file||''))])]
 const started=Date.now()
 job.unpacking=true;job.unpack={pct:null};delete job.extractError;delete job.needsPassword
 try{
 job.folder=await extract(job,tries,({dir,...p})=>{
 if(dir){job.partial=dir;persist()}
 const spent=(Date.now()-started)/1000
 job.unpack={...p,left:p.pct>1&&spent>3?spent*(100-p.pct)/p.pct:null}
 })
 delete job.transfer;delete job.sent;delete job.ps
 job.install=files.payload(job).kind==='install'
 return true
 }catch(e){
 job.needsPassword=e.code==='PASSWORD'
 job.extractError=job.needsPassword?(typed?'That password didn’t work':'This archive needs a password'):e.message
 return false
 }finally{delete job.unpacking;delete job.unpack;delete job.partial;persist()}
}
let state
function persist(){save(state,jobs)}
const jobs=[],active=new Map()
let win,key='',secretFile,savedKey=false,igdbFile,igdbClientId='',igdbClientSecret='',igdbToken='',igdbExpiry=0,igdbSaved=false
async function canStore(){
 try{return await safeStorage.isAsyncEncryptionAvailable()&&(process.platform!=='linux'||safeStorage.getSelectedStorageBackend()!=='basic_text')}catch{return false}
}
const delay=(ms,signal)=>new Promise(r=>{const t=setTimeout(r,ms);signal?.addEventListener('abort',()=>{clearTimeout(t);r()},{once:true})})
async function json(url,opts={}){
 const r=await net.fetch(url,{signal:AbortSignal.timeout(45000),...opts})
 if(!r.ok)throw Error('HTTP '+r.status)
 return r.json()
}
async function tor(route,options,token=key){
 if(!token)throw Error('Set your TorBox key in Connections')
 const r=await net.fetch('https://api.torbox.app/v1/api/webdl/'+route,{signal:AbortSignal.timeout(45000),...options,headers:{...options?.headers,Authorization:'Bearer '+token},redirect:'error'})
 const body=await r.json().catch(()=>null)
 // Keep TorBox's own reason, so a dead link isn't mistaken for a busy account.
 if(!r.ok||!body?.success)throw Object.assign(Error(typeof body?.detail==='string'&&body.detail||'TorBox error '+r.status),{status:r.ok?400:r.status,code:body?.error||''})
 return body.data
}
async function igdbAccessToken(clientId=igdbClientId,clientSecret=igdbClientSecret){
 if(!clientId||!clientSecret)throw Error('Connect IGDB in Connections first')
 const body=new URLSearchParams({client_id:clientId,client_secret:clientSecret,grant_type:'client_credentials'})
 const response=await net.fetch('https://id.twitch.tv/oauth2/token',{method:'POST',headers:{'content-type':'application/x-www-form-urlencoded'},body,signal:AbortSignal.timeout(15000)})
 if(!response.ok)throw Error('IGDB authentication failed · HTTP '+response.status)
 return response.json()
}
const igdbRows=igdb.client(body=>net.fetch('https://api.igdb.com/v4/games',{method:'POST',headers:{'Client-ID':igdbClientId,Authorization:'Bearer '+igdbToken,Accept:'application/json'},body,signal:AbortSignal.timeout(45000)}))
async function igdbSearch(names,strict=false){
 if(!Array.isArray(names))throw Error('Expected game titles')
 const wanted=[...new Set(names.map(String).map(n=>n.trim()).filter(Boolean))].slice(0,160)
 if(!wanted.length)return []
 if(Date.now()>igdbExpiry-60000){const token=await igdbAccessToken();igdbToken=token.access_token;igdbExpiry=Date.now()+(Number(token.expires_in)||3600)*1000}
 return igdbRows(wanted,strict)
}
const rate=tracker(),uploadRate=tracker()
function find(id){
 const job=jobs.find(j=>j.id===id)
 if(!job)throw Error('That download is no longer in the list')
 return job
}
let engineOffline=false,polling=false
const checking=new Set(),pulling=new Set()
const titleId=value=>String(value||'').toUpperCase().match(/^(?:PPSA|CUSA)\d{5}$/)?.[0]
const linkHash=url=>require('node:crypto').createHash('md5').update(url).digest('hex')
// Links from TorBox carry a personal token, so they never reach a message or the saved list.
const unlinked=text=>String(text||'').replace(/https?:\/\/\S+/gi,'the link')
const engine=(route,body,ms=10000)=>json(engineUrl(route),{method:'POST',redirect:'error',headers:{'content-type':'application/json'},body:JSON.stringify(body),signal:AbortSignal.timeout(ms)})
async function target(addr){
 try{addr=await consoleAddress(addr)}catch{throw Error(engineBridge.status().mode==='managed'?'Relay engine is offline. Restart Relay and try again.':'Start PS5Upload, then try again')}
 if(!addr||!require('node:net').isIP(addr))throw Error('Set your console IP in Connections')
 return addr
}
const relayPs5File=()=>{
 const file=app.isPackaged?path.join(process.resourcesPath,'relay-ps5','Relay-PS5.elf'):path.join(__dirname,'..','relay-ps5','dist','Relay-PS5.elf')
 if(!fs.existsSync(file))throw Error('This copy of Relay does not include Relay PS5.')
 return file
}
const autostart=require('./autostart').create({file:relayPs5File,
 read:route=>json(engineUrl(route),{redirect:'error',cache:'no-store',signal:AbortSignal.timeout(20000)}),
 post:(route,body,ms=20000)=>engine(route,body,ms)})
const cloudLink=c=>tor('requestdl?'+new URLSearchParams({token:key,web_id:c.id,file_id:c.file}),{cache:'no-store'})
const prompts=new Map()
function relayPrompt(options){
 if(!win||win.isDestroyed())return Promise.resolve({response:0})
 const id=require('node:crypto').randomUUID()
 return new Promise(resolve=>{
 prompts.set(id,{resolve,count:options.buttons.length,options:options.installOptions})
 win.webContents.send('relay-prompt',{id,options})
 if(win.isMinimized())win.restore()
 if(!win.isVisible())win.show()
 })
}
function closePrompts(){
 for(const {resolve} of prompts.values())resolve({response:0})
 prompts.clear()
}
function checkStream(job,directOnly=false,avoidHosts=[]){
 if(!key)throw Error('Set your TorBox key in Connections')
 return prepareStream({
  link:form=>streamLink(tor,key,job.cloud,form),fetcher:net.fetch.bind(net),total:job.total,
  avoidHosts,
  probe:directOnly?null:url=>net.fetch(engineUrl('pkg/remote/probe'),{method:'POST',redirect:'error',
   headers:{'content-type':'application/json'},body:JSON.stringify({url}),signal:AbortSignal.timeout(45000)})
 })
}
async function directLink(job){
 const checked=await checkStream(job,true)
 if(checked.problem)throw Error(checked.problem+' No direct install was submitted. Try again later or change the CDN in TorBox settings.')
 return checked
}
async function queueStream(addr,label,request){
 try{return await engine('queue',{console:addr,kind:'install',label,request})}
 catch(e){
  if(e.message==='HTTP 404')throw Error('PS5Upload returned HTTP 404 for its install queue. Check the engine in Connections.')
  throw e
 }
}
async function queueDirect(job,addr,expected,validate,checked){
 const {url}=checked&&Date.now()-checked.checkedAt<=60000?checked:await directLink(job)
 const label=job.ps?.name||job.name
 const request={source:{url},options:{proxy_link:false}}
 if(expected)request.title_id=expected
 if(validate)await validate()
 const queued=await queueStream(addr,label,request)
 delete job.sent
 if(expected)job.gameKey=expected
 if(!Number.isFinite(job.total))job.total=null
 job.transfer=queued.id;job.ps={status:'queued',kind:'install',name:label,target:'',bytes:0,total:job.total||0,speed:0,direct:true,metadataChecked:false,console:addr,titleId:expected,sourceHost:new URL(url).hostname}
 if(!jobs.includes(job))jobs.push(job)
 persist();followUploads()
 return true
}

const samples=new WeakMap(),streamRates=new WeakMap()
function switchAvailable(job){
 const ps=job.ps
 if(!job.cloud||!ps?.console||ps.direct!==false||ps.kind!=='install')return false
 if(ps.status==='cancelled'||(ps.status==='failed'&&ps.reason==='stalled'))return true
 const sample=samples.get(job)
 return ps.status==='running'&&!engineOffline&&!missingPolls.has(job)&&!!sample?.stalled&&
 sample.transfer===job.transfer&&Date.now()-sample.at<=10000
}
async function switchDirect(job){
 const id=job.cloud.id+','+job.cloud.file
 if(checking.has(id)||!switchAvailable(job))throw Error('Check the current stream status in Downloads.')
 checking.add(id)
 try{
 const {transfer,ps}=job,addr=await target(ps.console)
 let checked
 const description=(ps.name||job.name)+' · '+addr
 const changed=()=>{throw Error('The transfer changed. Check Downloads before trying again.')}
 const current=async()=>{
 const {items}=await readConsole('queue')
 const item=items.find(i=>i.id===transfer)
 if(!jobs.includes(job)||job.transfer!==transfer||item?.kind!=='install'||(item.console&&item.console!==addr))changed()
 return item
 }
 if(ps.status==='running'){
 const sample=samples.get(job)
 const stop=await relayPrompt({type:'warning',message:'Stop the PC stream?',
 detail:description+'\n\nPS5Upload reports no new data. The PS5 may be waiting or the package server may have stopped responding. You can keep waiting. Switching starts a new download from zero. Stopping PS5Upload leaves the old download on the PS5.',
 buttons:['Keep waiting','Stop PC stream'],cancelId:0,defaultId:0})
 if(stop.response!==1)return false
 if(sample&&samples.get(job)?.peak>sample.peak)throw Error('Progress resumed. Relay kept the PC stream running.')
 if(!switchAvailable(job))changed()
 // Do not stop a recoverable PC stream for an unreadable replacement.
 checked=await directLink(job)
 const item=await current()
 if(item.status!=='running'||!sample||sample.jobId!==item.job_id)changed()
 const detail=await readConsole('pkg/install/status?job='+encodeURIComponent(item.job_id)).catch(e=>{
  if(e.message==='HTTP 404')throw Error('PS5Upload no longer recognizes this job (HTTP 404). Check Downloads before retrying.')
  throw e
 })
 const latest=files.streamSample(samples.get(job),job,item,detail,Date.now())
 if(latest&&latest.peak>sample.peak)throw Error('Progress resumed. Relay kept the PC stream running.')
 if(!switchAvailable(job)||job.ps.status!=='running'||!latest?.stalled||latest.peak!==sample.peak||latest.since!==sample.since)changed()
 const result=await engine('pkg/install/stop',{job:item.job_id})
 if(!result.ok)throw Error('PS5Upload could not stop the PC stream.')
 for(let n=0;n<10&&files.uploading(job);n++){await followUploads();if(files.uploading(job))await delay(500)}
 }
 const verifyStopped=async()=>{
 const item=await current()
 if(!switchAvailable(job)||!['cancelled','failed'].includes(item.status)||job.ps.status!==item.status)changed()
 }
 await verifyStopped()
 const answer=await relayPrompt({type:'warning',message:'Switch to direct?',
 detail:description+'\n\nCheck Downloads on your PS5. Cancel and delete only this unfinished download if it is still there. If the game already works, choose Cancel.\n\nThe PS5 will restart from zero with a checked TorBox link. Relay will skip the PS5Upload metadata check.',
 buttons:['Cancel','Old download cleared · Stream direct'],cancelId:0,defaultId:0})
 if(answer.response!==1)return false
 return await queueDirect(job,addr,ps.titleId,verifyStopped,checked)
 }finally{checking.delete(id)}
}
async function cancelStream(job){
 const ps=job?.ps
 if(!job?.cloud||ps?.kind!=='install'||ps.direct!==false||!['queued','running'].includes(ps.status))return false
 const answer=await dialog.showMessageBox(win,{type:'warning',message:'Stop the PC stream?',
  detail:(ps.name||job.name)+'\n\nRelay will stop sending this package. The PS5 may keep its partial download; remove it from PS5 Downloads separately if needed.',
  buttons:['Keep streaming','Stop stream'],cancelId:0,defaultId:0})
 if(answer.response!==1)return false
 const {items}=await readConsole('queue')
 const item=items.find(entry=>entry.id===job.transfer)
 if(!item||item.kind!=='install')throw Error('This install is no longer in the PS5Upload queue. Refresh Downloads before retrying.')
 if(item.status==='running'&&item.job_id){
  const stopped=await engine('pkg/install/stop',{job:item.job_id})
  if(!stopped.ok)throw Error('PS5Upload could not stop the PC stream.')
 }else if(item.status==='queued'){
  await engine('queue/'+encodeURIComponent(item.id)+'/remove',{cancel:false})
 }else if(!['cancelled','failed','done','interrupted'].includes(item.status)){
  throw Error('The install changed state. Refresh Downloads and try again.')
 }
 await followUploads()
 return true
}
async function retryPCStream(job){
 const ps=job?.ps
 if(!job?.cloud||ps?.kind!=='install'||ps.direct!==false||ps.status!=='failed'||ps.reason!=='stalled')
  throw Error('Retry PC stream is available after a stalled PC install.')
 const id=job.cloud.id+','+job.cloud.file
 if(checking.has(id)||files.uploading(job))throw Error('This install is already on its way to your PS5.')
 checking.add(id)
 try{
  const previousTransfer=job.transfer,addr=await target(ps.console)
  const answer=await relayPrompt({type:'warning',message:'Retry the PC stream?',
   detail:(ps.name||job.name)+' · '+addr+'\n\nFirst remove this unfinished download from PS5 Downloads. Relay will request and verify a fresh TorBox link for the same package, prefer a different CDN host, then start the install again from the beginning.',
   buttons:['Cancel','PS5 download cleared · Retry PC stream'],cancelId:0,defaultId:0})
  if(answer.response!==1)return false
  if(job.transfer!==previousTransfer||job.ps!==ps)throw Error('The transfer changed. Refresh Downloads before retrying.')
  const checked=await checkStream(job,false,ps.sourceHost?[ps.sourceHost]:[])
  if(checked.problem)throw Error(checked.problem+' No new PC stream was submitted. Try again later or change the CDN in TorBox settings.')
  const info=checked.info
  const actual=titleId(info?.title_id)||titleId(String(info?.content_id||'').split('-')[1]?.split('_')[0])
  if(!info?.content_id||!actual||ps.titleId&&actual!==ps.titleId||ps.total>0&&info.total_size!==ps.total||
   ps.packageInfo&&!samePackage(ps.packageInfo,info))throw Error('TorBox returned a different package. No new PC stream was submitted.')
  const preflight=await require('./library').installCheck(readConsole,addr,info.total_size)
  if(preflight.warn){
   const confirm=await relayPrompt({type:'warning',message:'Check the PS5 install state',detail:preflight.detail+'\n\nRetry this package anyway?',
    buttons:['Cancel','Retry PC stream anyway'],cancelId:0,defaultId:0})
   if(confirm.response!==1)return false
  }
  if(job.transfer!==previousTransfer||job.ps!==ps)throw Error('The transfer changed. Refresh Downloads before retrying.')
  const label=info.title||ps.name||job.name
  const queued=await queueStream(addr,label,{source:{url:checked.url},content_id:info.content_id,title_id:info.title_id,
   category:info.category,package_app_ver:info.app_ver,options:{proxy_link:true}})
  delete job.sent
  job.transfer=queued.id
  job.total=info.total_size
  job.ps={status:'queued',kind:'install',name:label,target:'',bytes:0,total:info.total_size,speed:0,direct:false,
   console:addr,titleId:actual,sourceHost:new URL(checked.url).hostname,packageInfo:info}
  persist();followUploads()
  return true
 }finally{checking.delete(id)}
}
// A plan belongs to a local download. Only the confirmed dialog can create it.
const preparing=new Set()
const gb=n=>(n/1e9).toFixed(1)+' GB'
function pcSpace(bytes){
 const root=app.getPath('downloads')
 fs.mkdirSync(root,{recursive:true})
 const disk=fs.statfsSync(root),free=disk.bavail*disk.bsize
 const reserved=jobs.filter(j=>!j.cloud&&['Downloading','Waiting','Retrying'].includes(j.status))
  .reduce((sum,j)=>sum+Math.max(0,(j.total||j.plan?.bytes||0)-(j.parallel?rangeDownload.progressBytes(j):fs.statSync(j.file+'.part',{throwIfNoEntry:false})?.size||0)),0)
 return {low:bytes>free-reserved,free:Math.max(0,free-reserved),detail:'PC · '+gb(free)+' free'+(reserved?' · '+gb(reserved)+' queued':'')}
}
// Three ways to go: straight to the console, through this PC, or saved here for later.
// Straight to the console uses Relay PS5 when it is running, or PS5Upload when it is not.
async function installDialog({name,addr,bytes,archive=false,localOnly=false,warning='',check,prosperoReady=false,waits=false,gameKey}){
 const disk=pcSpace(bytes),pcOnly=archive||localOnly
 const problem=!addr?'Connect a PS5 in Connections to install. You can save it to this PC now.':
  check.low?'Your PS5 does not have enough free space. You can still save it to this PC.':
  disk.low&&pcOnly?'This PC does not have enough free space.':
  !check.storageKnown||check.warn?'Relay could not check the PS5. Make sure it is awake and PS5Upload is connected.':''
 const direct=prosperoReady?5:2
 const pick=check.low||!addr?(disk.low?0:3):pcOnly?(disk.low?0:4):prosperoReady||disk.low?direct:4
 const notes=[warning.trim(),problem].filter(Boolean)
 return relayPrompt({type:notes.length?'warning':'question',message:'Install '+name+' on your PS5?',
  detail:[(bytes?gb(bytes):'Unknown size')+(addr?' to '+addr:''),disk.detail,check.detail,...notes].join('\n'),
  installOptions:{name,gameKey,archive,localOnly:pcOnly,pcLow:disk.low,psLow:!!check.low,prosperoReady,waits,pick,notes,
   size:bytes?gb(bytes):'',pcFree:disk.free,drives:check.drives||[]},
  buttons:['Cancel','Stream via PC','Install on PS5','Save to this PC','Install on PS5',...(prosperoReady?[waits?'Add to queue':'Install on PS5']:[])],defaultId:notes.length?0:pick})
}
function sourceJob(f){
 return jobs.find(j=>j.source?.id===String(f.web)&&j.source.file===String(f.id)&&!j.erasing&&(j.status!=='Complete'||fs.existsSync(j.file)))
}
async function stageLocal(parts,gameKey,plan){
 const locks=parts.map(f=>String(f.web)+','+String(f.id))
 if(locks.some(k=>pulling.has(k)))throw Error('This download is already being prepared.')
 locks.forEach(k=>pulling.add(k))
 try{
 const existing=parts.map(sourceJob)
 if(existing.some(Boolean)){
  if(existing.some(j=>!j)||existing.some(j=>j.erasing||j.unpacking||j.plan||files.uploading(j)||j.sent||j.transfer))throw Error('This download is already in Transfers. Continue it there.')
  if(plan){
   if(existing.some(j=>path.dirname(j.file)!==path.dirname(existing[0].file)))throw Error('Archive parts are in different folders. Check Transfers.')
   existing[0].plan={...plan,remove:false}
   persist()
  }
  for(const j of existing)if(['Paused','Failed'].includes(j.status))actions.toggle(j.id)
  if(plan&&existing.every(j=>j.status==='Complete'))await finishBatch(existing[0])
  return true
 }
 const urls=[]
 for(const f of parts)urls.push(await cloudLink({id:f.web,file:f.id}))
 const names=parts.map(f=>String(f.name).split(/[\\/]/).pop().replace(/[^a-zA-Z0-9._-]/g,'_').slice(-140))
 if(names.some(n=>!n)||new Set(names.map(n=>n.toLowerCase())).size!==parts.length||new Set(urls).size!==parts.length)throw Error('Ambiguous file names or links. Review this package in TorBox.')
 const group=batch(urls.join('\n'),app.getPath('downloads'))
 if(group.length!==parts.length)throw Error('Could not prepare all download links.')
 group.forEach((j,i)=>{
  const f=parts[i]
  Object.assign(j,{name:names[i],file:path.join(path.dirname(j.file),'file-'+names[i]),gameKey,
   source:{id:String(f.web),file:String(f.id)},linked:Date.now(),total:Number(f.size)||0})
 })
 if(plan)group[0].plan=plan
 jobs.push(...group);persist();pump()
 return true
 }finally{locks.forEach(k=>pulling.delete(k))}
}
async function localOptions(parts,gameKey,addr,warning=''){
 const bytes=parts.reduce((n,f)=>n+(Number(f.size)||0),0)
 const archive=archiveStart(parts[0].name)
 const check=addr?await require('./library').installCheck(readConsole,addr,archive?0:bytes):
  {warn:true,low:true,detail:'No PS5 selected.'}
 const answer=await installDialog({name:parts[0].name,gameKey,addr,bytes,archive,localOnly:true,warning,check})
 if(![3,4].includes(answer.response))return false
 return stageLocal(parts,gameKey,answer.response===4?{addr,bytes,expected:titleId(gameKey),remove:answer.remove}:null)
}
async function archiveInstall(parts,gameKey,addr,downloadOnly=false){
 if(downloadOnly)return stageLocal(parts,gameKey,null)
 return localOptions(parts,gameKey,await target(addr).catch(()=>null))
}
function stamp(file){
 const s=fs.lstatSync(file)
 if(!s.isFile())throw Error('The package is no longer a regular file.')
 return [s.dev,s.ino,s.size,s.mtimeMs,s.ctimeMs].join(':')
}
function packageIdentity(src){
 const fd=fs.openSync(src,'r')
 try{
  const b=Buffer.alloc(65536)
  const n=fs.readSync(fd,b,0,b.length,0)
  if(!/^\x7f(CNT|FIH|LIH)$/.test(b.toString('latin1',0,4)))return null
  return b.toString('latin1',0,n).match(/[A-Z]{2}\d{4}-((?:PPSA|CUSA)\d{5})_\d\d-[A-Z0-9_]{16}/)
 }finally{fs.closeSync(fd)}
}
async function continueInstall(job){
 const plan=job.plan
 if(!plan||preparing.has(job)||job.transfer||job.erasing||job.unpacking||job.status!=='Complete'||job.extractError)return
 preparing.add(job)
 try{
  if(archiveStart(job.name)&&!job.folder)throw Error('Extract the archive before installing.')
  const item=files.payload(job)
  if(item.kind!=='install')throw Error(item.packages?'Choose a package to install.':'Review the extracted files before sending.')
  const before=stamp(item.src),identity=packageIdentity(item.src)
  const wrongSize=!job.folder&&plan.bytes&&plan.bytes!==item.bytes
  const wrongPackage=plan.contentId&&identity?.[0]!==plan.contentId
  const wrongTitle=plan.expected&&identity?.[1]!==plan.expected
  if(!item.bytes||!identity||wrongSize||wrongPackage||wrongTitle)throw Error('Package identity or size could not be confirmed. Review before installing.')
  const check=await require('./library').installCheck(readConsole,plan.addr,item.bytes)
  if(check.warn||!check.storageKnown)throw Error(check.detail)
  if(!jobs.includes(job)||job.plan!==plan||job.transfer||before!==stamp(item.src))throw Error('The download changed. Review it before installing.')
  const cleanup=plan.remove?files.setOf(job,jobs).map(j=>[j.file,stamp(j.file)]):[]
  if(plan.remove&&job.folder)cleanup.push([item.src,before])
  // Consume the intent before queueing. A lost reply must not submit twice on restart.
  delete job.plan;job.installNotice='Checking install queue. Check PS5 Downloads before retrying.';persist()
  const queued=await queueStream(plan.addr,item.name,item.request)
  job.transfer=queued.id
  job.ps={status:'queued',kind:'install',name:item.name,target:'',bytes:0,total:item.bytes,speed:0,
   console:plan.addr,titleId:identity[1],localInstall:true,cleanup}
  delete job.installNotice
  persist();followUploads()
 }catch(e){
  delete job.plan
  job.installNotice=job.installNotice||unlinked(e.message)
  persist();notify('Installation needs attention',job.installNotice)
 }finally{preparing.delete(job)}
}
function cleanVerified(job){
 const ps=job.ps
 if(!ps.cleanup?.length||ps.registration!=='registered'||ps.verdict!=='installed'||ps.titleId!==ps.confirmedTitle)return
 const set=files.setOf(job,jobs)
 try{
  if(set.some(j=>!ps.cleanup.some(([file])=>file===j.file)))throw Error()
  const allowed=new Set(set.map(j=>j.file))
  if(job.folder)allowed.add(files.payload(job).src)
  if(ps.cleanup.some(([file,id])=>!allowed.has(file)||stamp(file)!==id))throw Error()
  for(const [file] of ps.cleanup)fs.unlinkSync(file)
  for(const j of set)if(j!==job)jobs.splice(jobs.indexOf(j),1)
  job.cleaned=true
 }catch{job.installNotice='Automatic cleanup incomplete. Review local files.'}
 delete ps.cleanup
}

// Hands one checked package to Relay PS5. The follower takes it from there.
async function startOnConsole(job,{console:addr,name,titleId:title,expected,total,packageInfo},checked,wanted=()=>true){
 const filename=String(checked.info.name||job.name).split(/[\\/]/).pop()
 if(!/\.pkg$/i.test(filename))throw Error('Relay PS5 direct install needs a single .pkg file.')
 // Send TorBox file identity instead of the signed CDN URL. Relay PS5 can
 // then use its own saved TorBox key to mint fresh links and switch CDNs.
 let ps
 try{
  const started=await prospero.startStream(addr,{url:checked.url,name:filename,dir:'/data/homebrew',webId:job.cloud.id,fileId:job.cloud.file,link:checked.link,connections:checked.connections,
   submitting:before=>{
    if(!wanted())throw Error('This game left the queue')
    delete job.sent;delete job.installNotice;delete job.line
    if(expected)job.gameKey=expected
    job.total=total;job.completed=Date.now()
    job.transfer=consoleInstall.BACKEND+':'+require('node:crypto').randomUUID()
    ps=job.ps=consoleInstall.begin({console:addr,name,file:filename,total,titleId:title,packageInfo,before:before?.id,now:Date.now()})
    if(!jobs.includes(job))jobs.push(job)
    persist()
   }})
  if(job.ps===ps)job.ps.streamId=started.id
 }catch(e){
  if(!ps)throw e
  // An unclear answer stays queued. The follower asks the console what happened.
  if(!e.ambiguous&&job.ps===ps){job.ps={...ps,status:'failed',error:unlinked(e.message)};persist();throw e}
 }
 persist();followConsoleInstalls()
}
// The install queue. lineState says what each console is doing, for Transfers to show.
const launching=new Set(),lineState=new Map()
const streaming=now=>['probing','streaming','paused'].includes(now?.stream?.state)
const installingOn=addr=>jobs.find(j=>consoleInstall.live(j)&&j.ps.console===addr)
const lineBusy=addr=>launching.has(addr)||!!installingOn(addr)||installLine.waiting(jobs,addr).length>0
const consoleTaken=async addr=>{
 if(lineBusy(addr))return true
 const now=await prospero.status(addr)
 return lineBusy(addr)||streaming(now)||now.installing
}
let awake=null
function advanceLine(){
 const hosts=new Set(installLine.waiting(jobs).map(j=>j.line.console))
 // A sleeping PC cannot start the next game.
 if(hosts.size&&awake===null)awake=powerSaveBlocker.start('prevent-app-suspension')
 else if(!hosts.size&&awake!==null){powerSaveBlocker.stop(awake);awake=null}
 for(const host of hosts)startNext(host).catch(e=>console.warn(unlinked(e.message)))
}
async function startNext(host){
 if(launching.has(host))return
 const current=installingOn(host)
 if(current){lineState.set(host,current.ps.status==='paused'?'paused':'installing');return}
 const job=installLine.next(jobs,host,Date.now())
 if(!job)return
 const line=job.line,wanted=()=>job.line===line&&!line.problem&&jobs.includes(job)
 launching.add(host)
 try{
  const now=await prospero.status(host).catch(()=>null)
  lineState.set(host,!now?'offline':now.stream?.state==='paused'?'paused':streaming(now)||now.installing?'installing':'ready')
  if(lineState.get(host)!=='ready')return
  if(!key){lineState.set(host,'key');return}
  lineState.set(host,'checking')
  const checked=await checkStream(job)
  if(!wanted())return
  if(checked.problem)throw Error(checked.problem)
  const stop=text=>{line.problem=text;persist();notify('A queued game needs a look',line.name)}
  if(!samePackage(line.packageInfo,checked.info))return stop('The package changed since you queued it. Remove it and install it again.')
  const space=await require('./library').installCheck(readConsole,host,line.total)
  if(!wanted())return
  if(space.low)return stop('Not enough space on your PS5. Free some up, then try again.')
  await startOnConsole(job,line,checked,wanted)
  notify('Next game started',line.name)
 }catch(e){
  if(job.ps?.status==='failed'){notify('PS5 install needs a look',line.name);return}
  if(wanted()){
   if(installLine.setback(line,unlinked(e.message),Date.now()))notify('A queued game needs a look',line.name)
   persist()
  }
 }finally{
  launching.delete(host)
  if(lineState.get(host)==='checking')lineState.set(host,'ready')
 }
}
const lined=id=>{const job=find(id);if(!job.line)throw Error('This game is no longer in the queue');return job}

async function stream(job,addr,selection){
 if(job.cloud.browser)return reopenBrowser(job)
 const id=job.cloud.id+','+job.cloud.file
 if(job.line&&!job.line.problem)throw Error('This is already in the install queue')
 if(checking.has(id)||files.uploading(job))throw Error('This is already on its way to your PS5')
 checking.add(id)
 try{
 addr=await target(addr).catch(()=>null)
 const expected=titleId(selection)||titleId(job.gameKey)
 let checked=addr?await checkStream(job).catch(e=>({problem:unlinked(e.message)})):null
 if(!checked||checked.problem){
  const row=(await cloudRows()).find(c=>String(c.id)===job.cloud.id)
  const f=row?.files?.find(f=>String(f.id)===job.cloud.file)
  if(!f)throw Error('Refresh TorBox to locate this package.')
  const parts=[{web:job.cloud.id,id:job.cloud.file,name:job.name,size:f.size}]
  return localOptions(parts,job.gameKey,addr,addr?'TorBox could not serve this straight to your PS5 just now, so it goes through this PC.':'')
 }
 const {info}=checked
 const actual=titleId(info.title_id)||titleId(String(info.content_id).split('-')[1]?.split('_')[0])
 const mismatch=expected&&actual&&expected!==actual
 const packageSize=Number.isFinite(info.total_size)&&info.total_size>0?info.total_size:null
 const check=await require('./library').installCheck(readConsole,addr,packageSize)
 const warning=mismatch?'You selected '+expected+', but this package is '+actual+'. Saves and DLC may not carry over.':''
 const relayPs5=await prospero.status(addr).catch(()=>null),prosperoReady=!!relayPs5
 const waits=prosperoReady&&(lineBusy(addr)||streaming(relayPs5)||relayPs5.installing)
 const answer=await installDialog({name:info.title||job.name,gameKey:job.gameKey,addr,bytes:packageSize,warning,check,prosperoReady,waits})
 if(answer.response===4||answer.response===3){
  const parts=[{web:job.cloud.id,id:job.cloud.file,name:job.name,size:packageSize}]
  return stageLocal(parts,job.gameKey,answer.response===4?{addr,bytes:packageSize,expected:actual||expected,contentId:info.content_id,remove:answer.remove}:null)
 }
 if(answer.response===5){
  if(!prosperoReady)throw Error('Relay PS5 is not responding. Check it in Connections before submitting.')
  if(Date.now()-checked.checkedAt>60000){
   checked=await checkStream(job)
   if(checked.problem)throw Error(checked.problem+' No install was submitted.')
   if(!samePackage(info,checked.info))throw Error('The package changed. Review it again before installing.')
  }
  const details={console:addr,name:info.title||job.name,titleId:actual||expected,expected,total:packageSize,packageInfo:info}
  // Something may have started while the window was open.
  if(await consoleTaken(addr)){
   if(!jobs.includes(job))jobs.push(job)
   job.total=packageSize;job.completed=Date.now();if(expected)job.gameKey=expected
   installLine.add(job,jobs,details);persist();advanceLine();return 'queued'
  }
  launching.add(addr)
  try{await startOnConsole(job,details,checked)}finally{launching.delete(addr)}
  notify('Relay PS5 started',details.name);return true
 }
 if(![1,2].includes(answer.response))return false
 // Both routes use the checked URL. If the prompt sat open, re-probe
 // before accepting the old confirmation for a new link.
 if(Date.now()-checked.checkedAt>60000){
  checked=await checkStream(job)
  if(checked.problem)throw Error(checked.problem+' No install was submitted.')
  if(!samePackage(info,checked.info))throw Error('The package changed. Review it again before installing.')
 }
 const label=info.title||job.name
 const queued=await queueStream(addr,label,{source:{url:checked.url},content_id:info.content_id,title_id:info.title_id,category:info.category,package_app_ver:info.app_ver,options:{proxy_link:answer.response===1}})
 delete job.sent
 if(expected)job.gameKey=expected
 job.total=packageSize;job.completed=Date.now()
 job.transfer=queued.id
 job.ps={status:'queued',kind:'install',name:label,target:'',bytes:0,total:packageSize||0,speed:0,direct:answer.response===2,console:addr,titleId:actual||expected,
  sourceHost:new URL(checked.url).hostname,packageInfo:info}
 if(!jobs.includes(job))jobs.push(job)
 persist();followUploads()
 return true
 }finally{checking.delete(id)}
}
// PS5Upload does the sending. Relay follows its queue and remembers how each item ended.
const missingPolls=new WeakMap()
let checkingConsole=false
const consoleSamples=new WeakMap()
async function followConsole(){
 if(checkingConsole)return
 const recent=jobs.filter(j=>files.watchConsole(j,Date.now()))
 const attempts=new Map(recent.map(j=>[j,j.ps]))
 const current=j=>attempts.get(j)===j.ps&&jobs.includes(j)
 if(!recent.length)return
 checkingConsole=true
 try{
 // Older Relay records did not save the console address or stream mode.
 if(recent.some(j=>j.ps.direct==null)){
 const queue=await json(engineUrl('queue'),{redirect:'error',signal:AbortSignal.timeout(3000)}).catch(()=>null)
 for(const j of recent.filter(j=>current(j)&&j.ps.direct==null)){
 const item=queue?.items?.find(x=>x.id===j.transfer),r=item?.request
 if(r?.options?.proxy_link!==false)continue
 const addr=item.console||r.ps5_addr||r.console||r.addr
 if(!require('node:net').isIP(addr||''))continue
 j.ps.direct=true;j.ps.console=addr;j.ps.titleId=r.title_id||j.gameKey
 }
 }
 const consoles=[...new Set(recent.filter(j=>j.ps.direct&&require('node:net').isIP(j.ps.console||'')).map(j=>j.ps.console))]
 for(const addr of consoles){
 const group=recent.filter(j=>current(j)&&j.ps.direct&&j.ps.console===addr)
 const query=new URLSearchParams({addr})
 const data=await readConsole('ps5/console-tasks?'+query).catch(()=>null)
 const missing=group.filter(j=>!data?.supported||!files.consoleTask(data.tasks,j))
 const native=await files.nativeTasks(addr,missing,readConsole,engine)
 const inventory=data?.supported&&group.some(j=>!files.consoleTask(data.tasks,j)&&!j.ps.consoleProgress?.titleSeen)
 ?await readConsole('ps5/apps/installed?'+query).catch(()=>null):null
 let changed=false
 for(const j of group){
 if(!current(j))continue
 const old=j.ps.consoleProgress||{},task=(data?.supported&&files.consoleTask(data.tasks,j))||native.get(j.ps.packageInfo?.content_id)
 const seen=old.titleSeen||!!(j.ps.titleId&&inventory?.titles?.some(t=>t.title_id===j.ps.titleId))
 const estimate=files.consoleEstimate(consoleSamples.get(j.ps),task,Date.now())
 if(estimate.samples.length)consoleSamples.set(j.ps,estimate.samples)
 else consoleSamples.delete(j.ps)
 const next=files.consoleReading(old,task,!!task||data?.supported,seen,estimate,Date.now())
 if(JSON.stringify(old)!==JSON.stringify(next)){j.ps.consoleProgress=next;changed=true}
 }
 if(changed)persist()
 }
 }finally{checkingConsole=false}
}
let followingInstalls=false
const consoleRetry=new Map()
let reviveAt=0
async function followConsoleInstalls(){
 const running=jobs.filter(j=>consoleInstall.live(j)||Date.now()>=reviveAt&&consoleInstall.lost(j,Date.now()))
 if(followingInstalls||!running.length)return
 if(Date.now()>=reviveAt)reviveAt=Date.now()+10000
 followingInstalls=true
 try{
 for(const addr of new Set(running.map(j=>j.ps.console))){
 if(Date.now()<(consoleRetry.get(addr)||0))continue
 const group=running.filter(j=>j.ps.console===addr).map(job=>({job,was:job.ps}))
 const now=await prospero.status(addr).catch(()=>null)
 // A sleeping console is asked less often.
 if(now)consoleRetry.delete(addr);else consoleRetry.set(addr,Date.now()+10000)
 let changed=false
 for(const {job,was} of group){
 if(job.ps!==was||!jobs.includes(job))continue
 const next=job.ps=consoleInstall.live(job)?consoleInstall.follow(was,now,Date.now()):consoleInstall.revive(was,now,Date.now())
 changed||=['status','streamId','offlineSince'].some(k=>next[k]!==was[k])
 if(next.status===was.status)continue
 if(next.status==='done'){
 job.sent=Date.now()
 if(next.titleId){next.registration='checking';next.registrationUntil=Date.now()+25000}
 else{next.registration='unverified';notify('Check the PS5 library',next.name)}
 }else if(['failed','interrupted'].includes(next.status))notify('PS5 install needs a look',next.name)
 }
 if(changed)persist()
 }
 }finally{followingInstalls=false}
}
const verifyingSelected=new WeakSet()
async function verifySelectedInstall(job){
 if(verifyingSelected.has(job))return
 verifyingSelected.add(job)
 const ps=job.ps
 try{
 const inventory=await readConsole('ps5/apps/installed?'+new URLSearchParams({addr:ps.console})).catch(()=>null)
 if(job.ps!==ps||!jobs.includes(job))return
 const registered=inventory?.source==='console'&&!inventory.registered_unavailable&&
 inventory.titles?.some(title=>title.title_id===ps.titleId)
 if(registered||Date.now()>=ps.registrationUntil){
 ps.registration=registered?'registered':'unverified'
 delete ps.registrationUntil
 if(registered&&ps.localInstall)cleanVerified(job)
 persist()
 notify(registered?'Title registered on PS5':'Check the PS5 library',ps.name)
 }
 }finally{verifyingSelected.delete(job)}
}
async function followUploads(){
 for(const job of jobs)if(job.ps?.registration==='checking')verifySelectedInstall(job).catch(()=>{})
 const live=jobs.filter(j=>files.uploading(j)&&!consoleInstall.tracked(j))
 if(polling||!live.length)return
 polling=true
 try{
 const {items}=await json(engineUrl('queue'),{redirect:'error',signal:AbortSignal.timeout(3000)})
 if(!Array.isArray(items))throw Error("Invalid PS5Upload queue")
 engineOffline=false
 let changed=false
 for(const job of live){
 if(!job.ps)continue
 const item=items.find(x=>x.id===job.transfer)
 // An engine restart can briefly return an empty queue.
 if(!item?.status){
 const misses=(missingPolls.get(job)||0)+1
 samples.delete(job)
 if(misses<3){missingPolls.set(job,misses);continue}
 }
 missingPolls.delete(job)
 let detail
 if(item?.kind==='install'&&item.job_id&&['running','done','failed','interrupted'].includes(item.status)){
 detail=await json(engineUrl('pkg/install/status?job='+encodeURIComponent(item.job_id)),{redirect:'error',signal:AbortSignal.timeout(3000)}).catch(()=>null)
 }
 const status=item?.status||'gone'
 changed||=status!==job.ps.status
 job.ps={...job.ps,status,phase:detail?.phase||item?.phase||job.ps.phase,
 reason:detail?.reason||item?.code||job.ps.reason,verdict:detail?.verdict||item?.verdict||job.ps.verdict,
 route:detail?.route||job.ps.route,stopped:detail?.stopped||job.ps.stopped,
 waiting:detail?.waiting||item?.waiting_for||'',error:unlinked(item?.error||(status==='failed'&&item?.hint)||detail?.hint),
 ...files.uploadProgress(item,detail,job.ps)}
 if(job.ps.selectedPackage||job.ps.localInstall){
 if(job.ps.localInstall){
 const reported=titleId(detail?.title_id)||titleId(String(detail?.content_id||'').split('-')[1]?.split('_')[0])
 if(reported){job.ps.confirmedTitle=reported;job.ps.titleId||=reported}
 }else job.ps.titleId=titleId(detail?.title_id)||titleId(String(detail?.content_id||'').split('-')[1]?.split('_')[0])||job.ps.titleId
 }
 // Without a package identity the engine may report "installed" on daemon
 // acceptance alone. Keep watching the console after that handoff.
 if(job.ps.metadataChecked===false&&job.ps.verdict==='installed')job.ps.verdict='unverified'
 // The engine handles a refused direct URL in the same install job.
 // Served bytes prove that the PC is now delivering the package.
 if(job.cloud&&job.ps.direct&&detail?.metrics?.served_bytes>0){
  job.ps.direct=false
  job.ps.fellBack=true
  changed=true
  notify('Streaming through this PC','Keep Relay open until the transfer finishes.')
 }
 const now=Date.now(),previous=samples.get(job)
 const sample=files.streamSample(previous,job,item,detail,now)
 samples.set(job,sample)
 if(sample?.stalled&&!previous?.stalled)notify('Stream stalled','Open Downloads to review recovery options.')
 if(job.cloud&&job.ps.kind==='install'){
 const prior=sample&&previous?.jobId===sample.jobId&&previous.transfer===job.transfer&&now-previous.at<=10000?streamRates.get(job):null
 const estimate=files.consoleEstimate(prior,sample&&{bytes:sample.peak,total:sample.total,state:status},now)
 streamRates.set(job,estimate.samples)
 job.ps.speed=sample&&now-sample.since<15000?estimate.speed||0:0
 }else job.ps.speed=uploadRate(job,job.ps.bytes,now,status==='running')
 if(status==='done'){
 job.sent=Date.now()
 if(job.ps.selectedPackage||job.ps.localInstall){
 if(job.ps.verdict==='installed'&&job.ps.titleId&&(!job.ps.localInstall||job.ps.confirmedTitle===job.ps.titleId)){
 job.ps.registration='checking';job.ps.registrationUntil=Date.now()+25000
 }else{
 job.ps.registration='unverified'
 notify('Check the PS5 library',job.ps.name)
 }
 }else notify(job.ps.kind==='install'?(job.ps.verdict==='installed'?'Install reported complete':'PS5 link handed off'):'Sent to PS5',job.ps.name||job.name)
 if(job.ps.direct)followConsole().catch(()=>{})
 }
 else if(['failed','interrupted'].includes(status))notify(job.ps.kind==='install'?'PS5 install failed':'Send to PS5 failed',job.name)
 }
 if(changed)persist()
 }catch{engineOffline=true;for(const job of live)samples.delete(job)}
 finally{polling=false}
}
const busy=job=>!!job.line||preparing.has(job)||job.ps?.registration==='checking'||active.has(job)||job.unpacking||job.erasing||['Waiting','Downloading','Retrying'].includes(job.status)||files.uploading(job)
function idleSet(id){
 const set=files.setOf(find(id),jobs)
 if(set.some(busy))throw Error('Wait for this download to finish or pause it first')
 return set
}
function forget(set){
 for(const job of set){const at=jobs.indexOf(job);if(at>=0)jobs.splice(at,1)}
 persist()
}
function notify(title,body){
 if(!preferences.notifications)return
 if(win&&!win.isDestroyed()&&!win.isFocused()&&Notification.isSupported()){
 const message=new Notification({title,body})
 message.on('click',()=>{if(!win.isDestroyed()){win.restore();win.show();win.focus()}})
 message.show()
 }
}
// Archives unpack on their own, one at a time so they don't fight over the disk.
let unpacking=Promise.resolve()
function autoUnpack(job){
 job.unpacking=true;job.unpack={queued:true}
 return unpacking=unpacking.then(()=>unpackJob(job)).catch(e=>console.warn(e.message))
}
let grabFile,rowsAt=0,rowsNow
function cloudRows(){
 if(!rowsNow||Date.now()-rowsAt>2500){rowsAt=Date.now();rowsNow=tor('mylist?bypass_cache=true').catch(e=>{rowsNow=null;throw e})}
 return rowsNow
}
const grabs=grabber({
 submit:url=>actions.submit(url),
 rows:async()=>{const rows=await cloudRows();return Array.isArray(rows)?rows:[]},
 save:()=>{if(grabFile)save(grabFile,grabs.dump())},
 changed:g=>{
 if(g.status==='ready')notify('Ready to install on your PS5',g.game.title)
 if(g.status==='failed')notify('Needs a look: '+g.game.title,g.error)
 },
 // A package can go straight to the console. Everything else is needed on this PC first.
 ready:async g=>{
 const all=g.items.flatMap(i=>i.files.map(f=>({...f,web:i.id})))
 if(all.length===1&&/\.pkg$/i.test(all[0].name))return {web:all[0].web,file:all[0].id,name:all[0].name}
 const first=all.find(f=>archiveStart(f.name))
 if(first&&(all.length===1||files.volumeKey(first.name)&&all.every(f=>files.volumeKey(f.name)===files.volumeKey(first.name)))){
  return {web:first.web,file:first.id,name:first.name,archive:[first,...all.filter(f=>f!==first)]}
 }
 const waiting=all.filter(f=>!jobs.some(j=>j.source?.id===f.web&&j.source.file===f.id))
 const disk=fs.statfsSync(app.getPath('downloads')),free=disk.bavail*disk.bsize,need=waiting.reduce((n,f)=>n+f.size,0)
 if(need>free)throw Error('Needs '+(need/2**30).toFixed(1)+' GB on this PC, but only '+(free/2**30).toFixed(1)+' GB is free')
 for(const f of waiting)await actions.pull(f.web,f.id,f.name,g.game.k)
 }
})
async function finishBatch(j){
 const group=jobs.filter(other=>!other.cloud&&!other.cleaned&&path.dirname(other.file)===path.dirname(j.file))
 if(!group.length||!group.every(x=>x.status==='Complete'))return
 const due=group.filter(job=>!job.unpacking&&!job.erasing&&!job.folder&&archiveStart(job.name)&&
 // A first volume on its own is still missing the rest.
 !(/\.(part0*1\.rar|001)$/i.test(job.name)&&files.setOf(job,jobs).length<2))
 await Promise.all(due.map(autoUnpack))
 if(group.some(x=>x.unpacking))return
 const planned=group.find(x=>x.plan)
 if(planned&&!planned.extractError){await continueInstall(planned);return}
 notify(group.some(x=>x.extractError)?'Extraction needs attention':due.length?'Extracted and ready for PS5':'Download complete',group.length===1?j.name:group.length+' files')
}
function failedDirectJob(id){
 const job=find(id)
 if(job.status!=='Failed'||job.source||job.cloud||busy(job))throw Error('This download is no longer available for retry.')
 return job
}
// The browser caught a single package. If the PS5 can fetch it on its own, offer that. The
// download here only waits meanwhile, and carries on when the answer is no.
async function offerConsole(job,item,{page,profile,changed},wanted){
 let sent=false,held=0
 item.pause();job.handing=true
 // Chromium can miss a pause made while the download is still being set up, so ask again if data arrives.
 const hold=()=>{
  const got=item.getReceivedBytes()
  if(!job.handing||got<=held)return
  held=got;item.resume();item.pause()
 }
 item.on('updated',hold)
 try{
  const link=await handoff.linkOf(item,page,profile)
  const addr=link&&await target().catch(()=>null)
  if(!addr||!await prospero.status(addr).catch(()=>null)||await consoleTaken(addr))return
  const checked=await handoff.checkLink(link,item.getTotalBytes())
  if(!checked||!wanted())return
  const {info}=checked,expected=titleId(job.gameKey)
  const check=await require('./library').installCheck(readConsole,addr,info.total_size)
  if(check.low||!wanted())return
  hideBrowser(job)
  const answer=await relayPrompt({type:'question',message:'Install '+job.name+' on your PS5?',
   detail:[gb(info.total_size)+' to '+addr,check.detail,
    expected&&expected!==info.title_id?'You selected '+expected+', but this package is '+info.title_id+'. Saves and DLC may not carry over.':'',
    'Your PS5 downloads it straight from the host, so nothing is saved on this PC.'].filter(Boolean).join('\n'),
   buttons:['Download to this PC','Install on PS5'],defaultId:1})
  if(answer.response!==1||!wanted())return
  if(await consoleTaken(addr))throw Error('Your PS5 just started something else, so this downloads to this PC.')
  launching.add(addr)
  try{
   job.cloud={browser:true};job.status='Complete'
   await startOnConsole(job,{console:addr,name:job.name,titleId:info.title_id,expected,total:info.total_size,packageInfo:info},
    {url:link.url,link,connections:checked.connections,info:{...info,name:job.name}},wanted)
   sent=true
  }finally{launching.delete(addr)}
 }catch(e){
  if(wanted())notify('Downloading to this PC instead',unlinked(e.message))
 }finally{
  delete job.handing;item.removeListener('updated',hold)
  if(sent){
   win?.webContents.send('relay-browser-downloads',null)
   notify('Relay PS5 started',job.name);item.cancel()
  }else if(wanted()){
   for(const k of ['cloud','ps','transfer'])delete job[k]
   job.status='Downloading';job.total=item.getTotalBytes();persist()
   showBrowser(job);item.resume();changed();setTimeout(()=>wanted()&&changed(),500)
  }
 }
}
// A host's link does not last, so another try starts at its page again.
function reopenBrowser(job){
 if(files.uploading(job))throw Error('This is already on its way to your PS5')
 for(const k of ['cloud','ps','transfer','completed'])delete job[k]
 job.status='Failed';job.error='';persist()
 actions.browser(job.id)
 return false
}
function browserDownload(job,item,context){
 failedDirectJob(job.id)
 const filename=item.getFilename().replace(/[^a-zA-Z0-9._-]/g,'_').slice(-140)
 if(filename.toLowerCase()!==job.name.toLowerCase()||/text\/html/i.test(item.getMimeType())){
 throw Error('Download blocked. Relay is waiting for '+job.name+'.')
 }
 if(active.size>=3)throw Error('Wait for an active download to finish or pause it first.')
 const temp=job.file+'.browser-part'
 fs.rmSync(temp,{force:true})
 item.setSavePath(temp)
 const controller=new AbortController()
 active.set(job,controller)
 controller.signal.addEventListener('abort',()=>item.cancel(),{once:true})
 job.status='Downloading';job.browserDownloading=true;job.error='';job.total=item.getTotalBytes()
 persist()
 item.on('updated',()=>{job.total=item.getTotalBytes()})
 item.once('done',(_,result)=>{
 if(job.cloud?.browser){
  fs.rmSync(temp,{force:true})
  delete job.browserDownloading
  active.delete(job);persist();pump()
  return
 }
 try{
 if(result!=='completed')throw Error('Browser download interrupted. Open the mirror to try again.')
 fs.rmSync(job.file+'.part',{force:true})
 fs.renameSync(temp,job.file)
 job.status='Complete';job.completed=Date.now()
 finishBatch(job).catch(error=>console.warn(error.message))
 }catch(error){
 job.status='Failed';job.error=error.code?'Could not save the browser download. Check disk space and permissions.':error.message
 try{fs.rmSync(temp,{force:true})}catch{}
 }finally{
 delete job.browserDownloading
 active.delete(job);persist();pump()
 }
 })
 if(context&&/\.pkg$/i.test(job.name)&&item.getURL().startsWith('https:'))offerConsole(job,item,context,()=>active.get(job)===controller&&!controller.signal.aborted)
}
function pump(){
 while(active.size<3){
 const j=jobs.find(x=>x.status==='Waiting')
 if(!j||active.size>=3)return
 const c=new AbortController()
 active.set(j,c)
 let needsBrowser=false
 withMirrors(j,c.signal).then(()=>finishBatch(j).catch(e=>console.warn(e.message))).catch(e=>{
 j.status=c.signal.aborted?'Paused':'Failed'
 j.error=c.signal.aborted?'':unlinked(e.message)
 needsBrowser=!c.signal.aborted&&!key&&!j.source&&e.code==='BROWSER_REQUIRED'
 if(!c.signal.aborted&&!needsBrowser)notify('Download failed',j.name)
 }).finally(()=>{
 active.delete(j);persist()
 if(needsBrowser&&win&&!win.isDestroyed()){
 try{actions.browser(j.id)}catch{notify('Download needs a browser',j.name)}
 }
 pump()
 })
 }
}
async function withMirrors(j,signal){
 const temp=j.file+'.part'
 if(!key&&!j.source&&j.mirrors?.length&&!fs.statSync(temp,{throwIfNoEntry:false})?.size){
 j.status='Downloading';j.error=''
 const candidates=[...new Set([j.url,...j.mirrors])]
 const ranked=await Promise.all(candidates.map(async url=>({url,rank:await mirrorRank(url,signal)})))
 signal.throwIfAborted()
 ranked.sort((a,b)=>a.rank-b.rank)
 j.mirrors=ranked.slice(1).map(candidate=>candidate.url)
 if(ranked[0].url!==j.url)useMirror(j,ranked[0].url)
 else persist()
 }
 for(;;){
 try{return await run(j,signal)}
 catch(error){
 if(signal.aborted||!j.mirrors?.length||error.code==='ENOSPC'||error.code==='EACCES')throw error
 if(fs.existsSync(temp))fs.truncateSync(temp,0)
 useMirror(j,j.mirrors.shift())
 }
 }
}
function useMirror(job,url){
 job.url=url;job.validator=null;job.total=0
 job.fallbackHost=new URL(url).hostname
 persist()
}
const browserPage=type=>/\b(?:text\/html|application\/xhtml\+xml)\b/i.test(type||'')
async function mirrorRank(url,signal){
 const probe=new AbortController()
 try{
 const response=await net.fetch(direct(url),{
 signal:AbortSignal.any([signal,probe.signal,AbortSignal.timeout(3500)]),
 headers:{Range:'bytes=0-0','Accept-Encoding':'identity'}
 })
 const type=response.headers.get('content-type')||''
 if(browserPage(type))return 3
 if(!response.ok||!response.body)return 2
 const range=response.status===206&&/^bytes 0-0\/[1-9]\d*$/i.test(response.headers.get('content-range')||'')
 const attachment=/^attachment\b/i.test(response.headers.get('content-disposition')||'')
 const fileType=/^application\/octet-stream\b|^application\/(?:x-)?(?:zip|7z-compressed|rar|vnd\.rar)\b/i.test(type)
 if(!range&&(response.status!==200||!(attachment||fileType)))return 2
 const {value}=await response.body.getReader().read()
 return value?.byteLength?range?0:1:2
 }catch{return 2}
 finally{probe.abort()}
}
const REFUSED=/browser|HTTP (40[134]|410)/
async function run(j,signal){
 j.status='Downloading';j.error=''
 const tmp=j.file+'.part',have=()=>fs.statSync(tmp,{throwIfNoEntry:false})?.size||0
 let failures=0,renewed=0
 // TorBox links stop accepting new connections after a while, so start with a new one.
 const renew=async()=>{j.url=await cloudLink(j.source);j.linked=Date.now();j.validator=null}
 for(;;){
 const before=have()
 try{
 if(j.source&&Date.now()-(j.linked||0)>3600000)await renew()
 if(j.source&&(j.parallel||before===0)){
  const ranged=await rangeDownload.download({fetcher:net.fetch.bind(net),url:direct(j.url),file:tmp,job:j,signal,persist})
  if(ranged){
   if(j.total&&fs.statSync(tmp).size!==j.total)throw Error('Incomplete response')
   fs.renameSync(tmp,j.file);j.status='Complete';j.completed=Date.now()
   delete j.parallel;delete j.rangeTotal;delete j.rangeProgress;delete j.rangeValidator;delete j.rangePersistAt
   persist();return
  }
  fs.rmSync(tmp,{force:true})
  delete j.parallel;delete j.rangeTotal;delete j.rangeProgress;delete j.rangeValidator;delete j.rangePersistAt
  j.total=0;j.validator=null
  await fetchRest(j,tmp,0,signal)
 }else await fetchRest(j,tmp,before,signal)
 return
 }catch(e){
 if(signal.aborted||['ENOSPC','EACCES'].includes(e.code))throw e
 if(REFUSED.test(e.message)){
 if(!j.source||++renewed>3)throw e
 j.linked=0
 }
 if(have()>before){failures=0;renewed=0}
 // Being offline is nobody's fault, so it never uses up the tries.
 const offline=!net.isOnline()
 if(!offline&&++failures>=(j.mirrors?.length?4:8))throw e
 const wait=offline?5000:Math.min(60000,1000*2**(failures-1))
 j.status='Retrying';j.error=offline?'Waiting for your connection':REFUSED.test(e.message)?'Refreshing the TorBox link':/HTTP 429/.test(e.message)?'Host is limiting requests':'Connection dropped'
 j.retryAt=Date.now()+wait
 await delay(wait,signal);delete j.retryAt;signal.throwIfAborted()
 j.status='Downloading';j.error=''
 }
 }
}
async function fetchRest(j,tmp,n,signal){
 const headers={'Accept-Encoding':'identity'}
 if(n){headers.Range='bytes='+n+'-';if(j.validator)headers['If-Range']=j.validator}
 const quiet=new AbortController()
 let timer
 const alive=()=>{clearTimeout(timer);timer=setTimeout(()=>quiet.abort(Error('The connection went quiet')),Number(process.env.RELAY_QUIET)||45000)}
 alive()
 try{
 const r=await net.fetch(direct(j.url),{signal:AbortSignal.any([signal,quiet.signal]),headers})
 if(r.status===416&&n){fs.truncateSync(tmp,0);throw Error('Restarting incomplete transfer')}
 if(!r.ok)throw Error('HTTP '+r.status)
 if(browserPage(r.headers.get('content-type'))){
 throw Object.assign(Error('Host requires a browser or TorBox'),{code:'BROWSER_REQUIRED'})
 }
 const resume=r.status===206
 if(resume&&!r.headers.get('content-range')?.startsWith('bytes '+n+'-'))throw Error('Invalid range')
 const validator=r.headers.get('etag')||r.headers.get('last-modified')
 const total=resume?Number(r.headers.get('content-range').split('/')[1]):Number(r.headers.get('content-length'))
 if(resume&&(j.validator&&validator&&validator!==j.validator||j.total&&total&&total!==j.total)){fs.truncateSync(tmp,0);j.total=0;j.validator=null;throw Error('Remote file changed')}
 j.validator=validator
 j.total=total
 const disk=fs.statfsSync(path.dirname(tmp)),free=disk.bavail*disk.bsize,need=total-(resume?n:0)
 if(need>free+(resume?0:n))throw Object.assign(Error('Needs '+(need/2**30).toFixed(1)+' GB, but only '+(free/2**30).toFixed(1)+' GB is free'),{code:'ENOSPC'})
 persist()
 const watch=new (require('node:stream').Transform)({transform(chunk,_,done){alive();done(null,chunk)}})
 await pipeline(r.body,watch,fs.createWriteStream(tmp,{flags:resume?'a':'w'}),{signal:AbortSignal.any([signal,quiet.signal])})
 if(j.total&&fs.statSync(tmp).size!==j.total)throw Error('Incomplete response')
 fs.renameSync(tmp,j.file);j.status='Complete';j.completed=Date.now()
 }finally{clearTimeout(timer)}
}
const readConsole=route=>json(engineUrl(route),{redirect:'error',signal:AbortSignal.timeout(4500)})
async function consoleAddress(addr){
 if(addr)return addr
 const {consoles}=await readConsole('consoles')
 if(!addr){
 const defaultHost=engineBridge.status().mode==='managed'?null:(await readConsole('version')).default_console
 addr=defaultHost|| (consoles?.length===1?consoles[0].host:null)
 }
 return addr
}
async function consoleProfile(addr){
 addr=await consoleAddress(addr)
 if(!addr)return {addr:null,reason:'Select a console in Connections'}
 const status=await readConsole('ps5/power/ddp-status?console='+encodeURIComponent(addr))
 const fw=require('./recommend').firmware(status.system_version)
 return {addr,fw,reason:fw?'':'Firmware unavailable'}
}
const projectReferral=()=>require('./referral').referralUrl(require('./project-config.json').torboxReferralUrl)
const actions={
 diagnose:id=>{
 const job=find(id),sample=samples.get(job)
 return doctor.diagnose(job,{engineOffline,stalled:!!sample?.stalled&&Date.now()-sample.at<=10000})
 },
 moveWaiting:(id,direction)=>{
 const moved=doctor.moveWaiting(jobs,id,direction,j=>active.has(j))
 if(moved)persist()
 return moved
 },
 validateProfile:profile=>{
 const name=String(profile?.name||'').trim().slice(0,48),addr=String(profile?.addr||'').trim(),dest=String(profile?.dest||'').trim()
 if(!name||!require('node:net').isIP(addr)||!dest.startsWith('/')||dest.includes('..')||dest.includes('\0'))throw Error('Enter a name, console IP and absolute destination.')
 return {name,addr,dest}
 },
 preferences:()=>({...preferences}),
 setNotifications:enabled=>{
 preferences.notifications=enabled===true
 savePreferences()
 return {...preferences}
 },
 referral:()=>projectReferral(),
 donations:()=>require("./project-config.json").donations||{},
 promptReply:(id,response,remove=false)=>{
 const p=prompts.get(id)
 if(!p||!Number.isInteger(response)||response<0||response>=p.count)return false
 if(p.options&&response){
 const {localOnly,pcLow,psLow}=p.options
 if(localOnly&&response<3||pcLow&&[3,4].includes(response)||psLow&&response!==3)return false
 if(response===5&&(!p.options.prosperoReady||psLow))return false
 }
 prompts.delete(id);p.resolve({response,remove:!!p.options&&response===4&&remove===true});return true
 },
 inventory:async addr=>{
 addr=await consoleAddress(addr)
 const library=require('./library'),data=await library.inventory(readConsole,addr)
 data.titles=library.recognition(data.titles,jobs,addr)
 return data
 },
 installedVersion:async(addr,id)=>{
 if(!/^[a-z]{4}\d{5}$/i.test(id))return null
 addr=await consoleAddress(addr)
 if(!addr)return null
 const info=await readConsole('ps5/appinfo?'+new URLSearchParams({addr,title_id:id}))
 if(!info.ok||info.title_id!==id)return null
 for(const field of ['contentversion','appver','appversion']){
 const row=info.rows.find(r=>r.key.toLowerCase().replace(/_/g,'')===field)
 const v=require('./library').version(row?.val)
 if(v)return v
 }
 return null
 },
 profile:async addr=>{
 const [info,hosts]=await Promise.all([
 consoleProfile(addr).catch(()=>({reason:'Check PS5Upload and console power'})),
 key?tor('hosters',{signal:AbortSignal.timeout(5000)}).catch(()=>[]):[]
 ])
 let payloads={state:'unavailable',names:[]},capabilities={fakePackage:null,compressedGames:null,shadowMount:null}
 if(info.addr)try{
  const status=await readConsole('ps5/process/list?addr='+encodeURIComponent(info.addr))
  const processes=Array.isArray(status.processes)?status.processes:[],live=processes.filter(p=>p.kind==='payload')
  const complete=Array.isArray(status.processes)&&status.truncated!==true
  const has=pattern=>live.some(p=>pattern.test(String(p.name||p.comm||'')))
  payloads={state:complete?'live':'partial',names:[...new Set(live.map(p=>String(p.name||p.comm||'').slice(0,80)).filter(Boolean))].slice(0,32)}
  capabilities={
   fakePackage:has(/(?:^|\/)kstuff(?:\.elf)?$/i)?true:complete?false:null,
   compressedGames:has(/ampr.*emu|emu.*ampr/i)?true:null,
   shadowMount:has(/shadowmount(?:plus|\+)?(?:\.elf)?$/i)?true:complete?false:null
  }
 }catch{}
 const domains=hosts.filter(h=>h.status===true&&(!h.daily_link_limit||h.daily_link_used<h.daily_link_limit)).flatMap(h=>h.domains||[])
 return {...info,payloads,capabilities,domains,connected:!!key}
 },
 catalogs:async()=> (await json('https://pegasus-dl.dev/api/catalogs')).catalogs,
 read:async url=>{
 if(url)return learn(parse(await json(http(url)||fail())))
 const [f]=(await dialog.showOpenDialog(win,{filters:[{name:'JSON',extensions:['json']}]})).filePaths
 if(f&&f.endsWith('.json'))return learn(parse(JSON.parse(fs.readFileSync(f,'utf8'))))
 },
 pairing:async(op,addr,code)=>{
 if(!['start','confirm','cancel'].includes(op)||!require('node:net').isIP(addr))throw Error('Enter a valid console IP first')
 if(op==='confirm'&&!/^\d{6}$/.test(String(code||'')))throw Error('Enter the six digits shown on the PS5')
 return engine('ava1/pairing/'+op,{addr,...(op==='confirm'?{code:String(code)}:{})},20000)
 },
 prosperoStatus:host=>prospero.status(host),
 // The file for people whose autoloader is not Payload Manager.
 saveRelayPs5:()=>{
  const file=path.join(app.getPath('downloads'),'Relay-PS5.elf')
  fs.copyFileSync(relayPs5File(),file)
  shell.showItemInFolder(file)
  return file
 },
 startRelayPs5:async addr=>{
  addr=await target(addr)
  const running=await prospero.status(addr).catch(()=>null)
  if(running&&(running.stream&&!['done','failed','cancelled'].includes(running.stream.state)||running.installing||running.downloads.some(d=>['running','queued'].includes(d.state))))throw Error('Relay PS5 is busy with a download. Wait for it to finish first.')
  const answer=await dialog.showMessageBox(win,{type:'question',message:running?'Restart Relay PS5?':'Start Relay PS5 on your PS5?',
   detail:'It starts right away on '+addr+' with full access to the console, and adds a Relay tile to the home screen. A copy stays in Payload Manager, so the tile can start it next time. Save your game first.',buttons:['Cancel',running?'Restart':'Start'],cancelId:0,defaultId:0})
  if(answer.response!==1)return false
  const r=await net.fetch(engineUrl('payload/send?'+new URLSearchParams({host:addr})),{method:'POST',headers:{'content-type':'application/octet-stream'},body:fs.readFileSync(relayPs5File()),redirect:'error',signal:AbortSignal.timeout(60000)})
  const body=await r.json().catch(()=>({}))
  if(!r.ok||body.ok===false)throw Error('The PS5 did not accept it. Check that your jailbreak is running.')
  for(let n=0;n<20;n++){
   await new Promise(r=>setTimeout(r,1000))
   if(!await prospero.status(addr).catch(()=>null))continue
   // Only the tile needs the copy, so a console without Payload Manager is fine.
   await autostart.store(addr).catch(e=>console.warn(unlinked(e.message)))
   return true
  }
  throw Error('It was sent, but Relay PS5 has not answered yet. Check your PS5 for a message.')
 },
 autostart:async addr=>autostart.status(await target(addr)),
 autostartOn:async addr=>autostart.on(await target(addr),async others=>(await dialog.showMessageBox(win,{type:'question',message:'Turn on loading at startup?',
  detail:'Payload Manager has it switched off. Turning it on also starts what is already in its list:\n\n'+others.join('\n'),buttons:['Cancel','Turn on'],cancelId:0,defaultId:0})).response===1),
 autostartOff:async addr=>autostart.off(await target(addr)),
 engineStatus:()=>engineBridge.status(),
 engine:async()=>{
 const base=engineUrl('version').slice(0,-'version'.length)
 const [v,q]=await Promise.all(['version','queue'].map(route=>json(base+route,{redirect:'error'})))
 return {version:v.version,count:q.items?.length||0,addr:engineBridge.status().mode==='managed'?null:v.default_console,...engineBridge.status()}
 },
 connection:async()=>({connected:!!key,saved:savedKey,secure:await canStore()}),
 igdbStatus:async()=>({connected:!!igdbClientId&&!!igdbClientSecret,saved:igdbSaved,secure:await canStore(),clientId:igdbClientId}),
 igdbConnect:async(clientId,clientSecret)=>{
  clientId=String(clientId||'').trim();clientSecret=String(clientSecret||'').trim()
  const token=await igdbAccessToken(clientId,clientSecret)
  igdbClientId=clientId;igdbClientSecret=clientSecret;igdbToken=token.access_token;igdbExpiry=Date.now()+(Number(token.expires_in)||3600)*1000
  let saved=false
  if(await canStore())try{fs.writeFileSync(igdbFile+'.tmp',await safeStorage.encryptStringAsync(JSON.stringify({clientId,clientSecret})),{mode:0o600});fs.renameSync(igdbFile+'.tmp',igdbFile);saved=true}catch{}
  else{fs.rmSync(igdbFile,{force:true})}
  igdbSaved=saved
  return {connected:true,saved,clientId}
 },
 igdbDisconnect:()=>{igdbClientId='';igdbClientSecret='';igdbToken='';igdbExpiry=0;igdbSaved=false;fs.rmSync(igdbFile,{force:true});return true},
 igdbSearch,
 gameSummary:async name=>{
 if(!igdbClientId||!igdbClientSecret)throw Error('Connect IGDB first')
 const [game]=await igdbSearch([String(name).slice(0,240)],true)
 return game?.description?.trim()||''
 },
 connect:async k=>{
 const token=k.trim()
 if(!token)throw Error('Enter a TorBox API key')
 try{await tor('mylist?limit=1',{},token)}
 catch{throw Error('Could not verify the key. Check your key and network, then try again.')}
 const secure=await canStore()
 if(secure){
 fs.writeFileSync(secretFile+'.tmp',await safeStorage.encryptStringAsync(token),{mode:0o600})
 fs.renameSync(secretFile+'.tmp',secretFile)
 }else fs.rmSync(secretFile,{force:true})
 key=token;savedKey=secure
 return actions.connection()
 },
 disconnect:()=>{
 fs.rmSync(secretFile,{force:true})
 key='';savedKey=false
 },
 retryCloud:async id=>{
 const job=find(id)
 if(job.status!=='Failed')throw Error('Only failed jobs can be sent')
 return actions.submit(job.url)
 },
 browser:id=>{
 if(showBrowser(find(id)))return
 const job=failedDirectJob(id)
 openBrowser(win,job,(item,context)=>browserDownload(job,item,context),()=>files.step(job,jobs))
 },
 retryDirect:(id,input)=>{
 const job=failedDirectJob(id)
 const url=typeof input==='string'&&http(input.trim())
 if(!url)throw Error('Enter an HTTP or HTTPS download URL.')
 fs.rmSync(job.file+'.part',{force:true})
 Object.assign(job,{url,mirrors:[],validator:null,total:0,error:'',status:'Waiting'})
 delete job.fallbackHost
 delete job.retryAt
 persist();pump()
 },
 cloud:()=>cloudRows(),
 grab:({game,routes,full,auto}={})=>{
 if(!key)throw Error('Set your TorBox key in Connections')
 const tidy=list=>(Array.isArray(list)?list:[]).slice(0,12).map(r=>({host:String(r.host||''),title:String(r.title||''),format:r.format||'',size:Number(r.size)||0,held:r.held===true,urls:(r.urls||[]).map(http)})).filter(r=>r.urls.length&&r.urls.every(Boolean))
 const g=grabs.start({game:{k:String(game?.k||''),title:String(game?.title||'Game'),cover:http(game?.cover)||''},routes:tidy(routes),full:full?tidy(full):null,auto:auto===true})
 grabs.tick();return g.id
 },
 grabs:()=>({dead:[...grabs.dead],grabs:grabs.grabs.map(({routes,full,items,...g})=>({...g,count:routes.length,host:routes[g.at]?.host,hasFull:!!full?.length,parts:items.length,
 ids:items.map(i=>i.id).filter(Boolean),queued:items.some(i=>i.queued),size:items.reduce((n,i)=>n+(i.size||0),0),speed:items.reduce((n,i)=>n+(i.speed||0),0),
 progress:items.length?items.reduce((n,i)=>n+Math.max(0,i.progress||0),0)/items.length:0}))}),
 grabAgain:id=>{grabs.retry(id);grabs.tick()},
 grabFull:id=>{const g=grabs.grabs.find(g=>g.id===id);if(g?.status!=='failed'||!g.full?.length)return;grabs.drop(id);grabs.start({game:g.game,routes:g.full});grabs.tick()},
 grabDrop:id=>{if(grabs.grabs.some(g=>g.id===id))grabs.drop(id)},
 // Links TorBox already holds. They start at once and never touch the file host.
 held:async urls=>{
 const list=[...new Set((Array.isArray(urls)?urls:[]).map(http).filter(Boolean))].slice(0,400)
 if(!key||!list.length)return []
 const byHash=new Map(list.map(url=>[linkHash(url),url]))
 const found=await tor('checkcached?format=object&list_files=true',{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({hashes:[...byHash.keys()]}),signal:AbortSignal.timeout(12000)})
 return Object.entries(found||{}).map(([h,d])=>({url:byHash.get(h.toLowerCase()),files:(d?.files?.length?d.files:d?.name?[d]:[]).map(f=>({name:String(f.short_name||f.name||'').split('/').pop(),size:Number(f.size)||0}))})).filter(d=>d.url)
 },
 submit:url=>tor('createwebdownload',{method:'POST',body:new URLSearchParams({link:http(url)||fail()})}),
 grabArchive:(id,addr,downloadOnly)=>{
 const g=grabs.grabs.find(g=>g.id===id)
 if(!g?.install?.archive)throw Error('Refresh TorBox and try again.')
 return archiveInstall(g.install.archive,g.game.k,addr,downloadOnly)
 },
 archiveInstall:async(id,file,gameKey,addr)=>{
 const row=(await cloudRows()).find(c=>String(c.id)===String(id))
 const f=row?.files?.find(f=>String(f.id)===String(file))
 const name=f?.short_name||f?.name
 if(!f||!archiveStart(name)||files.volumeKey(name))throw Error('Download all archive parts together first.')
 return archiveInstall([{web:id,id:file,name,size:f.size}],gameKey,addr)
 },
 pull:async(id,file,name,gameKey=null)=>{
 // A second click on the same file joins the first one.
 const twin=jobs.find(j=>j.source?.id===String(id)&&j.source.file===String(file)&&!j.erasing&&(j.status!=='Complete'||fs.existsSync(j.file)))
 if(twin){if(['Paused','Failed'].includes(twin.status))actions.toggle(twin.id);return}
 const lock=id+','+file
 if(pulling.has(lock))return
 pulling.add(lock)
 let url
 try{url=await cloudLink({id,file})}finally{setImmediate(()=>pulling.delete(lock))}
 const [job]=batch(url,app.getPath('downloads'))
 const safe=String(name||'').split(/[\\/]/).pop().replace(/[^a-zA-Z0-9._-]/g,'_').slice(-140)
 if(safe){job.name=safe;job.file=path.join(path.dirname(job.file),'file-'+safe)}
 job.gameKey=gameKey;job.source={id:String(id),file:String(file)};job.linked=Date.now()
 const part=files.volumeKey(job.name)
 const sibling=part&&jobs.find(j=>j.gameKey===gameKey&&j.name!==job.name&&files.volumeKey(j.name)===part&&!j.erasing&&fs.existsSync(path.dirname(j.file)))
 if(sibling){
 const empty=path.dirname(job.file),file=path.join(path.dirname(sibling.file),path.basename(job.file))
 if(!fs.existsSync(file)&&!jobs.some(j=>j.file===file)){job.file=file;fs.rmdirSync(empty)}
 }
 jobs.push(job);persist();pump()
 },
 stream:(id,file,name,gameKey=null,addr)=>{
 id=String(id);file=String(file)
 const safe=String(name||'').split(/[\\/]/).pop().replace(/[^a-zA-Z0-9._-]/g,'_').slice(-140)
 if(!/\.pkg$/i.test(safe))throw Error('Only .pkg files can be streamed')
 return stream(jobs.find(j=>j.cloud?.id===id&&j.cloud.file===file)||{id:require('node:crypto').randomUUID(),cloud:{id,file},name:safe,file:'',status:'Complete',gameKey},addr,gameKey)
 },
 open:url=>shell.openExternal(http(url)||fail()),
 add:(input,mirrors=[],gameKey=null)=>{
 const group=batch(input,app.getPath('downloads'))
 if(group.length===1)group[0].mirrors=[...new Set(mirrors.map(http).filter(Boolean))].slice(0,3)
 for(const job of group)job.gameKey=gameKey
 jobs.push(...group)
 persist();pump()
 },
 unpack:async(id,password)=>{
 const job=find(id)
 if(files.step(job,jobs)!=='extract'||job.erasing)return
 const ok=await unpackJob(job,password)
 if(ok&&job.plan){await continueInstall(job);return {ok}}
 notify(ok?'Ready to send to PS5':'Extraction needs attention',job.name)
 return {ok,needsPassword:!!job.needsPassword}
 },
 folder:id=>find(id).folder&&shell.openPath(find(id).folder),
 storageReview:()=>files.storageReview([...jobs],busy),
 downloaded:()=>[...new Set(jobs.filter(j=>j.gameKey&&j.status==='Complete'&&fs.existsSync(j.file)).map(j=>j.gameKey))],
 switchDirect:id=>switchDirect(find(id)),
 cancelStream:id=>cancelStream(find(id)),
 resumeConsole:async id=>{
  const job=find(id)
  if(!consoleInstall.tracked(job)||job.ps.status!=='paused')throw Error('This install is not paused')
  await prospero.resume(job.ps.console,job.ps.streamId);return followConsoleInstalls()
 },
 retryPCStream:id=>retryPCStream(find(id)),
 lineMove:(id,step)=>{if(installLine.move(jobs,lined(id),step<0?-1:1))persist()},
 lineAgain:id=>{installLine.again(lined(id),jobs);persist();advanceLine()},
 lineRemove:id=>{
  const job=lined(id);delete job.line
  // Nothing of it is on this PC, so only the entry goes. TorBox keeps the package.
  if(job.cloud)jobs.splice(jobs.indexOf(job),1)
  persist();advanceLine()
 },
 list:()=>jobs.map(job=>{
 const waiting=jobs.filter(j=>j.status==='Waiting'&&!j.cloud&&!active.has(j))
 const waitingIndex=waiting.indexOf(job)
 const {url,mirrors,parallel,rangeTotal,rangeProgress,rangeValidator,rangePersistAt,...j}=job
 const downloadPath=j.browserDownloading?j.file+'.browser-part':j.file+'.part'
 const bytes=parallel?rangeDownload.progressBytes(job):fs.statSync(j.status==='Complete'?j.file:downloadPath,{throwIfNoEntry:false})?.size||0
 const next=files.step(job,jobs)
 const turns=job.line?installLine.waiting(jobs,job.line.console):[],turn=turns.indexOf(job)
 const canChoosePackage=!!job.folder&&!job.install&&!job.recompTitleId&&!job.recompRom&&['send','sent'].includes(next)&&
 files.archivePackages(job).length>0
 const sample=samples.get(job),now=Date.now()
 const quiet=sample&&sample.transfer===job.transfer&&now-sample.at<=10000&&!engineOffline?Math.floor((now-sample.since)/1000):0
 return {...j,...(job.line?{turn,turns:turns.length,lineState:lineState.get(job.line.console)||'ready'}:{}),canChoosePackage,headerOnly:!!sample?.headerOnly,canMoveUp:waitingIndex>0,canMoveDown:waitingIndex>=0&&waitingIndex<waiting.length-1,quiet,monitoring:files.watchConsole(job,now),canSwitch:switchAvailable(job),fromCloud:!!j.source,installs:files.installs(job),set:files.setOf(job,jobs)[0].id,bytes,speed:rate(job,bytes),step:next,idle:!busy(job),checkingQueue:missingPolls.has(job),onDisk:!j.cleaned&&(bytes>0||!!(j.folder&&fs.existsSync(j.folder))),engineOffline}
 }),
 pauseAll:()=>{
 for(const job of jobs){
 if(job.status==='Waiting')job.status='Paused'
 active.get(job)?.abort()
 }
 persist()
 },
 resumeAll:()=>{
 for(const job of jobs)if(job.status==='Paused')job.status='Waiting'
 persist();pump()
 },
 toggle:id=>{
 const job=find(id)
 if(job.erasing)return
 if(active.has(job))active.get(job).abort()
 else if(job.status==='Waiting'){job.status='Paused';persist()}
 else if(['Paused','Failed'].includes(job.status)){job.status='Waiting';persist();pump()}
 },
 show:id=>{
 const job=find(id)
 const file=files.setOf(job,jobs).flatMap(j=>[j.file,j.file+'.part',j.folder]).find(f=>f&&fs.existsSync(f))
 if(!file)throw Error('File moved or deleted')
 shell.showItemInFolder(file)
 },
 clear:id=>forget(idleSet(id)),
 deckTools:()=>homebrew.deckTools,
 homebrew:async force=>{
 const file=path.join(app.getPath('userData'),'homebrew.json')
 let cached
 try{cached=JSON.parse(fs.readFileSync(file,'utf8'))}catch{}
 if(!force&&cached&&Date.now()-cached.time<6*3600000)return {rows:homebrew.merge(cached.items),live:true}
 try{
 const {items}=await json(homebrew.statsUrl,{headers:{Accept:'application/vnd.github+json'},signal:AbortSignal.timeout(15000)})
 const slim=items.map(r=>({full_name:r.full_name,stargazers_count:r.stargazers_count,pushed_at:r.pushed_at,archived:r.archived,owner:{avatar_url:http(r.owner?.avatar_url)}}))
 fs.writeFileSync(file,JSON.stringify({time:Date.now(),items:slim}))
 return {rows:homebrew.merge(slim),live:true}
 }catch{return {rows:homebrew.merge(cached?.items),live:false}}
 },
 recompCatalog:()=>({
  ports:recomp.recipes.map(({name,titleId,repository,input})=>({title:name,titleId,repo:repository,revision:input.revision,group:'Recomps'})),
  discovery:fs.readFileSync(path.join(__dirname,'RECOMP-COMPATIBILITY.md'),'utf8').split(/\r?\n/).flatMap(line=>{
   const match=line.match(/^\d+\. (.+)$/)
   return match?[match[1]]:[]
  }).filter(title=>!recomp.recipes.some(port=>port.name===title))
 }),
 homebrewRelease:async repo=>{
 const recipe=recomp.recipes.find(entry=>entry.repository===repo)
 if(!recipe&&!homebrew.listed(repo))throw Error('Unknown project')
 let list
 try{list=await json('https://api.github.com/repos/'+repo+'/releases?per_page=15',{headers:{Accept:'application/vnd.github+json'},signal:AbortSignal.timeout(15000)})}
 catch{throw Error('GitHub isn’t answering right now. Try again later or open the project page.')}
 const assets=r=>homebrew.assets(r).filter(asset=>!recipe||asset.name===recipe.asset)
 const usable=list.filter(r=>!r.draft&&assets(r).length),release=usable.find(r=>!r.prerelease)||usable[0]
 return release?{tag:release.tag_name,date:release.published_at,early:release.prerelease,assets:assets(release)}:null
 },
 chooseRecompRom:async titleId=>{
 const recipe=recomp.byId(titleId)
 if(!recipe)throw Error('Unknown recomp')
 const result=await dialog.showOpenDialog(win,{title:'Choose your '+recipe.input.revision+' ROM for '+recipe.name,properties:['openFile'],filters:[{name:'Nintendo 64 ROM',extensions:['z64','n64','v64']}]})
 if(result.canceled||!result.filePaths[0])return null
 const file=result.filePaths[0],checked=recomp.identifyRom(file,recipe)
 const id=require('node:crypto').randomUUID(),name=recipe.input.stageAs
 const root=fs.mkdtempSync(path.join(app.getPath('downloads'),'Relay-'))
 const staged=path.join(root,'file-'+name)
 fs.writeFileSync(staged,checked.bytes,{flag:'wx',mode:0o600})
 jobs.push({id,name,file:staged,status:'Complete',completed:Date.now(),total:checked.bytes.length,recompRom:recipe.titleId})
 persist()
 return {id,name:path.basename(file)}

 },
 run:async(id,addr)=>{
 const job=find(id)
 const ready=()=>['run','ran'].includes(files.step(job,jobs))&&!job.erasing&&!job.running
 if(!ready())throw Error('This download is not ready to run')
 addr=await target(addr)
 const answer=await dialog.showMessageBox(win,{type:'question',message:'Run '+job.name+' on your PS5?',
 detail:'It starts right away on '+addr+' with full access to the console. Check that the project supports your firmware, and only run files you trust. Save your game first.',
 buttons:['Cancel','Run on PS5'],cancelId:0,defaultId:0})
 if(answer.response!==1||!ready())return false
 job.running=true
 try{
 const r=await net.fetch(engineUrl('payload/send?'+new URLSearchParams({host:addr})),{method:'POST',headers:{'content-type':'application/octet-stream'},body:fs.readFileSync(job.file),redirect:'error',signal:AbortSignal.timeout(60000)})
 const body=await r.json().catch(()=>({}))
 if(!r.ok||body.ok===false)throw Error(body.message||body.error||'The PS5 didn’t accept it. Check that your jailbreak is running.')
 job.sent=Date.now();return true
 }finally{delete job.running;persist()}
 },
 erase:async id=>{
 const targets=files.owned(idleSet(id)),bytes=targets.reduce((n,f)=>n+files.measure(f),0)
 const answer=await dialog.showMessageBox(win,{type:'warning',message:'Delete '+find(id).name+' from this PC?',
 detail:'This frees '+(bytes/1e9).toFixed(1)+' GB and can’t be undone. Nothing on your PS5 is touched.\n\n'+targets.join('\n'),
 buttons:['Cancel','Delete from PC'],cancelId:0,defaultId:0})
 if(answer.response!==1)return false
 const set=idleSet(id)
 for(const job of set)job.erasing=true
 try{await files.erase(set);forget(set)}
 finally{for(const job of set)delete job.erasing}
 return true
 },
 packageChoices:id=>{
 const job=find(id)
 if(job.recompTitleId||job.recompRom||!['send','sent'].includes(files.step(job,jobs)))return []
 return files.archivePackages(job).map(({choice,src})=>({choice,bytes:fs.statSync(src).size}))
 },
 send:async(id,addr,dest='/data',choice)=>{
 const job=find(id)
 const ready=()=>!job.cleaned&&!job.plan&&!preparing.has(job)&&['send','sent'].includes(files.step(job,jobs))&&!job.erasing&&job.ps?.registration!=='checking'
 if(!ready())throw Error(files.step(job,jobs)==='extract'?'Extract this archive first':'This download is not ready to send')
 const selecting=choice!==undefined
 if(selecting&&(typeof choice!=='string'||job.cloud||job.recompTitleId||job.recompRom))throw Error('Choose a package from the extracted archive.')
 if(job.cloud)return stream(job,addr)
 if(!dest.startsWith('/')||dest.includes('..'))throw Error('Check the destination in Connections')
 addr=await target(addr)
 if(job.recompRom){
  if(checking.has(id))return false
  checking.add(id)
  try{
   const recipe=job.recompRom===true?recomp.recipe:recomp.byId(job.recompRom)
   if(!recipe)throw Error('Unknown recomp')
   if(!['/data','/data/homebrew'].includes(dest.replace(/\/+$/,'')))throw Error('ROM setup requires the default homebrew location')
   const romTarget=recipe.destination+'/'+recipe.input.stageAs
   const stat=remote=>engine('ps5/fs/stat',{addr,path:remote,missing_ok:true})
   async function checkRomDestination(){
    const [boot,...existing]=await Promise.all([
     stat(recipe.destination+'/eboot.bin'),stat(romTarget),stat(recipe.destination+'/'+recipe.firstLaunchCreates)
    ])
    if(boot?.kind!=='file')throw Error(recipe.name+' is missing from '+recipe.destination)
    for(const entry of existing){
     if(entry?.kind||entry?.exists===true)throw Error(recipe.name+' already has a ROM. Open the game on your PS5.')
     if(entry?.ok===false||!(entry?.kind===null||entry?.exists===false||entry?.missing===true))throw Error('Could not confirm the ROM destination is empty')
    }
   }
   await checkRomDestination()
   const answer=await relayPrompt({type:'question',message:'Send ROM to '+recipe.name+'?',detail:'Send your verified ROM to '+addr+'. Start the game from the PS5 home screen to import it.',buttons:['Cancel','Send ROM'],cancelId:0,defaultId:0})
   if(answer.response!==1||!ready()||!jobs.includes(job))return false
   await checkRomDestination()
   const bytes=recomp.identifyRom(job.file,recipe).bytes.length
   const queued=await engine('queue',{console:addr,kind:'upload_file',label:recipe.name+' ROM',request:{src:job.file,dest:romTarget}})
   delete job.sent
   job.transfer=queued.id
   job.ps={status:'queued',kind:'upload_file',name:recipe.name+' ROM',target:romTarget,bytes:0,total:bytes,speed:0,console:addr}
   persist();followUploads();return true
  }finally{checking.delete(id)}
 }
 if(checking.has(id))return false
 checking.add(id)
 try{
 const item=files.payload(job,dest,choice)
 const selectedStat=selecting?fs.lstatSync(item.src):null
 const installing=item.kind==='install'
 const recompId=job.recompTitleId
 if(recompId){
  if(item.kind!=='upload_dir'||item.name!==recompId||item.target!=='/data/homebrew/'+recompId)throw Error('The staged recomp folder does not match its install recipe')
  const preflight=await require('./library').recompPreflight(readConsole,addr,recompId,item.target,item.bytes)
  const answer=await relayPrompt({type:'question',message:'Install '+job.name+' on your PS5?',detail:(item.bytes/1e9).toFixed(2)+' GB to '+item.target+'\n\nThe title is not installed, the destination is empty and a writable drive has enough reported space. The port will import your own ROM on first launch. Existing files will never be replaced.',buttons:['Cancel','Install to PS5'],cancelId:0,defaultId:0})
  if(answer.response!==1||!ready())return false
  // Recheck immediately before queueing so a change during confirmation cannot overwrite a title.
  await require('./library').recompPreflight(readConsole,addr,recompId,item.target,item.bytes)
  const queued=await engine('queue',{console:addr,kind:'upload_dir',label:job.name,request:item.request})
  delete job.sent;job.transfer=queued.id;job.recompTitleId=recompId
  job.ps={status:'queued',kind:'upload_dir',name:job.name,target:item.target,bytes:0,total:item.bytes,speed:0,console:addr,titleId:recompId}
  persist();followUploads();return true
 }
 const check=installing?await require('./library').installCheck(readConsole,addr,item.bytes):null
 const there=installing?null:await engine('ps5/fs/stat',{addr,path:item.target,missing_ok:true}).catch(()=>null)
 const extracted=!installing&&item.kind==='upload_dir'&&!!job.folder
 const message=extracted?'Send extracted files to your PS5?':(installing?'Install ':'Send ')+item.name+' on your PS5?'
 const packages=item.packages>1?'\n\nRelay will copy '+item.packages+' packages. Use PS5Upload to install the package you want.':''
 const answer=await relayPrompt({type:check?.warn?'warning':'question',message,
 detail:(item.bytes/1e9).toFixed(1)+' GB to '+addr+'\n'+(installing?check.detail+'\n\nIt streams from this PC and installs to the home screen. Keep the PS5 awake until it finishes.':item.target)+packages+(there?.kind?'\n\nThis is already on the PS5. Files with the same names will be replaced.':''),
 buttons:['Cancel',check?.warn?'Install anyway':installing?'Install':'Send'],cancelId:0,defaultId:check?.warn?0:1})
 if(answer.response!==1||!ready()||!jobs.includes(job))return false
 if(selecting){
 const current=files.payload(job,dest,choice)
 const stat=fs.lstatSync(current.src)
 if(!stat.isFile()||current.src!==item.src||['dev','ino','size','mtimeMs','ctimeMs'].some(field=>stat[field]!==selectedStat[field])){
 throw Error('The selected package changed. Choose it again before installing.')
 }
 }
 delete job.plan;delete job.installNotice
 const queued=await engine('queue',{console:addr,kind:item.kind,label:item.name,request:item.request})
 delete job.sent
 job.transfer=queued.id
 job.ps={status:'queued',kind:item.kind,name:item.name,target:item.target,bytes:0,total:item.bytes,speed:0,
 ...(installing?{console:addr,localInstall:true}:{}),
 ...(selecting?{selectedPackage:choice,console:addr}:{})}
 persist();followUploads()
 return true
 }finally{checking.delete(id)}
 }
}
function fail(){throw Error('Expected an HTTP or HTTPS URL')}
if(!app.requestSingleInstanceLock())app.quit()
else app.whenReady().then(async()=>{
 engineBridge=createBridge({binary:process.env.RELAY_ENGINE_EXTERNAL==='1'?null:binaryPath({packaged:app.isPackaged,resources:process.resourcesPath}),dataDir:path.join(app.getPath('userData'),'engine'),fetchVersion:url=>json(url,{redirect:'error',signal:AbortSignal.timeout(1000)})})
 app.on('before-quit',()=>engineBridge.stop())
 await engineBridge.start()
 try{
 const saved=store.read(path.join(app.getPath('userData'),'preferences.json'),{})
 preferences.notifications=saved.notifications!==false
 }catch{}
 state=path.join(app.getPath('userData'),'queue.json')
 secretFile=path.join(app.getPath('userData'),'torbox.enc')
 igdbFile=path.join(app.getPath('userData'),'igdb.enc')
 const secure=await canStore()
 if(fs.existsSync(secretFile)&&secure){
 try{key=(await safeStorage.decryptStringAsync(fs.readFileSync(secretFile))).result;savedKey=true}catch{}
 }
 if(fs.existsSync(igdbFile)&&secure){
  try{const credentials=JSON.parse((await safeStorage.decryptStringAsync(fs.readFileSync(igdbFile))).result);igdbClientId=credentials.clientId||'';igdbClientSecret=credentials.clientSecret||'';igdbSaved=true}catch{}
 }
 jobs.push(...restore(state))
 for(const job of jobs){
 // Clear the half-extracted folder a shutdown left behind, then start that archive over.
 if(job.partial&&path.dirname(job.partial)===path.dirname(job.file)&&path.basename(job.partial).startsWith('Extracted-')&&job.partial!==job.folder)fs.rmSync(job.partial,{recursive:true,force:true})
 delete job.partial
 const again=job.resumeUnpack;delete job.resumeUnpack
 if(job.plan&&job.status==='Complete'&&!job.transfer&&!job.extractError)setImmediate(()=>finishBatch(job).catch(e=>console.warn(unlinked(e.message))))
 else if(again&&job.status==='Complete'&&archiveStart(job.name))autoUnpack(job)
 }
 grabFile=path.join(app.getPath('userData'),'grabs.json')
 try{grabs.load(store.read(grabFile,null))}catch{}
 setInterval(()=>key&&grabs.tick(),5000)
 pump()
 setInterval(followUploads,2000)
 setInterval(()=>followConsoleInstalls().catch(()=>{}),2500)
 setInterval(advanceLine,4000)
 setTimeout(()=>followConsole().catch(()=>{}),1000)
 setInterval(()=>followConsole().catch(()=>{}),5000)
 win=new BrowserWindow({icon:require('./desktop').icon,width:1340,height:890,minWidth:900,minHeight:650,backgroundColor:'#090909',autoHideMenuBar:true,webPreferences:{preload:path.join(__dirname,'preload.js')}})
 win.webContents.on('will-navigate',e=>e.preventDefault())
 win.webContents.on('did-start-loading',closePrompts)
 win.on('closed',closePrompts)
 win.webContents.setWindowOpenHandler(()=>({action:'deny'}))
 require('./deck-main').setup(win,actions,readConsole)
 ipcMain.handle('relay',(event,name,...args)=>event.sender===win.webContents&&event.senderFrame===win.webContents.mainFrame&&Object.hasOwn(actions,name)?actions[name](...args):fail())
 require('./desktop').setup(win,jobs,actions)
 win.loadFile(path.join(__dirname,'index.html'))
})
