const fs=require('node:fs'),path=require('node:path')
const {archiveStart}=require('./queue')
const LIVE=['queued','running','paused']

// Volumes of one archive share a key. Single files have none.
function volumeKey(name){
 const n=name.toLowerCase()
 for(const [kind,pattern] of [['part',/\.part\d+\.rar$/],['rar',/\.(rar|r\d{2,3})$/],['zip',/\.(zip|z\d{2,3})$/],['split',/\.\d{3}$/]])
 if(pattern.test(n))return kind+':'+n.replace(pattern,'')
 return null
}
function setOf(job,jobs){
 const key=volumeKey(job.name)
 if(!key)return [job]
 return jobs.filter(j=>!j.cloud&&path.dirname(j.file)===path.dirname(job.file)&&volumeKey(j.name)===key)
}
const uploading=job=>!!job.transfer&&LIVE.includes(job.ps?.status)
// Queue progress for installs may be nested under metrics. The status endpoint
// provides the final counters even after the queue item has stopped running.
function uploadProgress(item,detail,previous={}){
 const metrics=detail?.metrics||{},progress=item?.progress||{},queued=progress.metrics||{}
 const valid=n=>Number.isFinite(n)&&n>=0
 const total=[metrics.total_bytes,queued.total_bytes,progress.total_bytes,previous.total].find(n=>valid(n)&&n>0)||0
 const raw=[metrics.served_bytes,queued.served_bytes,progress.bytes_sent,previous.bytes].find(valid)||0
 return {bytes:total?Math.min(raw,total):raw,total}
}
// Match console tasks only when the title ID or full name identifies one task.
function consoleTask(tasks,job){
 const id=String(job.ps?.titleId||job.gameKey||'').toUpperCase()
 const clean=s=>String(s||'').toLowerCase().replace(/\.pkg$/,'').replace(/[^a-z0-9]+/g,'')
 const names=[job.ps?.name,job.name].map(clean).filter(n=>n.length>=5)
 const matches=(Array.isArray(tasks)?tasks:[]).filter(t=>{
 if(!t||t.kind&&!/install|download|pkg/i.test(t.kind))return false
 const name=String(t.name||''),tid=String(t.title_id||'').toUpperCase()
 if(tid&&/^(PPSA|CUSA)\d{5}$/.test(id)&&tid!==id)return false
 if(/^(PPSA|CUSA)\d{5}$/.test(id)&&(tid===id||name.toUpperCase().includes(id)))return true
 return names.includes(clean(name))
 })
 if(matches.length!==1)return null
 const t=matches[0],valid=n=>Number.isFinite(n)&&n>=0
 const total=valid(t.bytes_total)?t.bytes_total:0
 return {state:String(t.state||'unknown').toLowerCase(),bytes:valid(t.bytes_done)?t.bytes_done:total?null:0,total}
}
// Estimate from recent console readings. Discard samples after pauses, resets or stalls.
function consoleEstimate(previous,task,now){
 const idle={samples:[],speed:null,left:null}
 if(!task||!Number.isFinite(task.total)||task.total<=0||!Number.isFinite(task.bytes)||task.bytes<=0||
 task.bytes>=task.total||['queued','paused','failed','cancelled','canceled','done','completed'].includes(task.state))return idle
 let samples=Array.isArray(previous)?previous.filter(s=>now-s.at<=120000&&now>=s.at):[]
 const last=samples.at(-1)
 if(last&&(last.total!==task.total||task.bytes<last.bytes||now-last.at>45000))samples=[]
 if(!samples.length||now>samples.at(-1).at)samples.push({at:now,bytes:task.bytes,total:task.total})
 const first=samples[0],latest=samples.at(-1)
 let movedAt=first.at
 for(let i=1;i<samples.length;i++)if(samples[i].bytes>samples[i-1].bytes)movedAt=samples[i].at
 const elapsed=(latest.at-first.at)/1000,delta=latest.bytes-first.bytes
 if(elapsed<10||delta<=0||now-movedAt>45000)return {samples,speed:null,left:null}
 const speed=delta/elapsed
 return {samples,speed,left:Math.ceil((task.total-task.bytes)/speed)}
}
// The one thing a finished download needs next.
function step(job,jobs){
 if(job.cleaned)return 'sent'
 if(job.status!=='Complete')return null
 if(job.unpacking)return 'extracting'
 if(uploading(job))return 'sending'
 if(job.line)return 'lined'
 const set=setOf(job,jobs)
 if(!archiveStart(job.name)&&set.some(j=>archiveStart(j.name)))return 'part'
 if(archiveStart(job.name)&&!(job.folder&&fs.existsSync(job.folder)))return set.every(j=>j.status==='Complete')?'extract':'waiting'
 if(/\.elf$/i.test(job.name))return job.sent?'ran':'run'
 return job.sent?'sent':'send'
}
function measure(target){
 const info=fs.lstatSync(target,{throwIfNoEntry:false})
 if(!info?.isDirectory())return info?.isFile()?info.size:0
 return fs.readdirSync(target).reduce((total,name)=>total+measure(path.join(target,name)),0)
}
// Packages are installed; everything else is copied.
const installs=job=>job.folder?!!job.install:/\.pkg$/i.test(job.name)
const image=/\.(exfat|ffpkg|ffpfs|ffpfsc)$/i
function titleId(dir){
 try{
 const param=JSON.parse(fs.readFileSync(path.join(dir,'sce_sys','param.json'),'utf8'))
 const id=[param.titleId,param.contentId].map(v=>String(v||'').match(/[A-Z]{4}\d{5}/)?.[0]).find(Boolean)
 if(id)return id
 }catch{}
 return path.basename(dir).match(/[A-Z]{4}\d{5}/)?.[0]
}
const clean=name=>name.replace(/[^a-zA-Z0-9._-]+/g,'_').replace(/^[_.]+|[_.]+$/g,'')||'files'
function scan(dir,found,depth=0){
 for(const entry of fs.readdirSync(dir,{withFileTypes:true})){
 const full=path.join(dir,entry.name)
 if(entry.isFile()&&(image.test(entry.name)||/\.pkg$/i.test(entry.name)))found.push({kind:'upload_file',src:full,name:entry.name,game:image.test(entry.name),pkg:/\.pkg$/i.test(entry.name)})
 if(!entry.isDirectory())continue
 if(['param.json','param.sfo'].some(f=>fs.existsSync(path.join(full,'sce_sys',f))))found.push({kind:'upload_dir',src:full,name:titleId(full)||clean(entry.name),game:true})
 else if(depth<4)scan(full,found,depth+1)
 }
 return found
}
function archivePackages(job){
 if(!job.folder)return []
 try{
 if(!fs.lstatSync(job.folder).isDirectory())return []
 return scan(job.folder,[]).filter(item=>item.pkg).map(item=>({
 ...item,choice:path.relative(job.folder,item.src).split(path.sep).join('/')
 })).sort((a,b)=>a.choice.split('/').length-b.choice.split('/').length||a.choice.localeCompare(b.choice))
 }catch(error){
 if(['ENOENT','ENOTDIR'].includes(error.code))return []
 throw error
 }
}
// Games and images go where ShadowMount+ looks unless another folder was chosen.
function payload(job,dest='/data',choice){
 dest=dest.replace(/\/+$/,'')||'/data'
 let item
 if(choice!==undefined){
 item=archivePackages(job).find(candidate=>candidate.choice===choice)
 if(!item)throw Error('That package is no longer available in the extracted archive.')
 }else if(!job.folder){
 const name=path.basename(job.file).replace(/^file-/,'')
 item={kind:'upload_file',src:job.file,name,game:image.test(name),pkg:/\.pkg$/i.test(name)}
 }else if(['param.json','param.sfo'].some(f=>fs.existsSync(path.join(job.folder,'sce_sys',f)))){
 item={kind:'upload_dir',src:job.folder,name:titleId(job.folder)||clean(job.name.replace(/\.[^.]+$/,'')),game:true}
 }else{
 const found=scan(job.folder,[])
 item=found.length===1?found[0]:{kind:'upload_dir',src:job.folder,name:clean(job.name.replace(/(\.part\d+)?\.[^.]+$/i,'')),game:false,packages:found.filter(f=>f.pkg).length}
 }
 if(item.pkg)return {...item,kind:'install',target:'',bytes:measure(item.src),request:{source:{host_file:item.src}}}
 const target=(item.game&&dest==='/data'?'/data/homebrew':dest)+'/'+item.name
 return {...item,target,bytes:measure(item.src),
 request:item.kind==='upload_dir'?{src_dir:item.src,dest_root:target}:{src:item.src,dest:target}}
}
// Everything a set owns on disk, limited to Relay's own batch folder.
function owned(set){
 const list=[]
 for(const job of set){
 const root=path.dirname(job.file)
 if(!path.isAbsolute(root)||!path.basename(root).startsWith('Relay-'))throw Error('This file is outside a Relay download folder. Use Reveal to delete it.')
 list.push(job.file,job.file+'.part')
 if(job.folder){
 if(path.dirname(job.folder)!==root||!path.basename(job.folder).startsWith('Extracted-'))throw Error('The extracted folder was moved. Use Open folder to delete it.')
 list.push(job.folder)
 }
 }
 return list.filter(f=>fs.lstatSync(f,{throwIfNoEntry:false}))
}
async function erase(set){
 for(const target of owned(set))await fs.promises.rm(target,{recursive:true,force:true})
 // Only goes if nothing else is left inside.
 for(const root of new Set(set.map(j=>path.dirname(j.file))))await fs.promises.rmdir(root).catch(()=>{})
}
module.exports={installs,volumeKey,setOf,uploading,uploadProgress,consoleTask,consoleEstimate,step,payload,archivePackages,measure,owned,erase}

// A storage review can involve thousands of extracted files. Keep the UI responsive.
async function treeBytes(file){
 const stat=await fs.promises.lstat(file)
 if(!stat.isDirectory())return stat.isFile()?stat.size:0
 let bytes=0
 for(const name of await fs.promises.readdir(file))bytes+=await treeBytes(path.join(file,name))
 return bytes
}
async function storageReview(jobs,busy){
 const seen=new Set(),rows=[]
 let skipped=0
 for(const job of jobs){
 if(job.cloud||seen.has(job))continue
 const set=setOf(job,jobs)
 set.forEach(j=>seen.add(j))
 const first=set.find(j=>archiveStart(j.name))||job
 try{
 const paths=new Set(owned(set))
 if(!paths.size)continue
 let bytes=0,extracted=0
 for(const file of paths){
 const n=await treeBytes(file)
 bytes+=n
 if(set.some(j=>j.folder===file))extracted+=n
 }
 const complete=set.every(j=>j.status==='Complete'&&paths.has(j.file)&&j.gameKey===first.gameKey)
 rows.push({complete,id:first.id,name:first.name,gameKey:first.gameKey,bytes,extracted,parts:set.length,idle:!set.some(busy)})
 }catch{skipped++}
 }
 return {rows:rows.sort((a,b)=>b.bytes-a.bytes),skipped}
}
module.exports.storageReview=storageReview

// Only count consecutive, measured PC delivery samples. A missing reading
// must not turn the last known byte count into evidence of a stall.
function streamSample(previous,job,item,detail,now){
 const ps=job.ps
 if(!job.cloud||ps?.direct!==false||ps.kind!=='install'||item?.status!=='running'||
 !item.job_id||!['install','deliver'].includes(detail?.phase))return null
 const bytes=detail.metrics?.served_bytes
 if(!Number.isFinite(bytes)||bytes<0||!Number.isFinite(ps.total)||ps.total<=0||bytes>=ps.total)return null
 const same=previous&&previous.transfer===job.transfer&&previous.jobId===item.job_id&&
 previous.total===ps.total&&now>=previous.at&&now-previous.at<=10000
 const peak=same?Math.max(previous.peak,bytes):bytes
 const since=same&&bytes<=previous.peak?previous.since:now
 return {transfer:job.transfer,jobId:item.job_id,total:ps.total,peak,since,at:now,headerOnly:detail.waiting==='header_only',stalled:detail.waiting==='header_only'||now-since>=90000}
}
module.exports.streamSample=streamSample

// A link handoff is complete before the console finishes. Keep polling a
// long-running task while it is still present, but expire unconfirmed links.
const terminalTask=state=>['done','completed','failed','cancelled','canceled'].includes(state)
function watchConsole(job,now){
 const ps=job.ps,c=ps?.consoleProgress
 if(!job.cloud||ps?.backend||ps?.kind!=='install'||ps.status!=='done'||ps.direct===false||!job.sent||
 ['failed','may_not_launch'].includes(ps.verdict)||terminalTask(c?.state))return false
 return now-job.sent<7200000||!!(c?.lastActive&&now-c.lastActive<120000)
}
function consoleReading(old,task,supported,seen,estimate,now){
 const titleSeen=!!(old?.titleSeen||seen)
 if(task){
 const movedAt=old?.bytes===task.bytes&&old?.total===task.total?old.movedAt||now:now
 const quiet=task.id&&task.state==='downloading'&&now-movedAt>=45000
 return {...task,...(task.id?{movedAt}:{}),state:quiet?'no_progress':task.state,speed:quiet?null:estimate.speed,left:quiet?null:estimate.left,titleSeen,stale:false,lastActive:quiet?movedAt:now}
 }
 if(!supported)return {...old,state:old?.state||'unavailable',speed:null,left:null,stale:true}
 if(old?.lastActive&&now-old.lastActive<30000)return {...old,stale:true,speed:null,left:null}
 if(titleSeen)return {state:'title_seen',bytes:0,total:0,titleSeen,stale:false}
 // The task can disappear briefly during installation. Never infer success.
 if(old?.lastActive)return {...old,state:'missing',speed:null,left:null,stale:false}
 return {state:'waiting',bytes:0,total:0,titleSeen,stale:false}
}
Object.assign(module.exports,{watchConsole,consoleReading})

// Native PS5 downloads can be absent from the helper's console task list.
// Read only bounded task metadata. Never persist the record or its signed URL.
function nativeProgress(data,ids){
 const b=Buffer.from(data||'','base64')
 if(b.length<16||b.length>=16384||b.readUInt32LE(0)!==0)return
 const fields=new Map()
 for(let i=4;i<b.length;){
  if(i+12>b.length)return
  const key=b.readUInt32LE(i),len=b.readUInt32LE(i+4)
  if(len!==b.readUInt32LE(i+8)||i+12+len>b.length)return
  if(len===8&&[122,123,5002,5003].includes(key))fields.set(key,Number(b.readBigUInt64LE(i+12)))
  i+=12+len
 }
 const bytes=fields.get(122),total=fields.get(123)
 if(!Number.isSafeInteger(total)||total<=0||!Number.isSafeInteger(bytes)||bytes<0||bytes>total||
    fields.get(5002)!==total||fields.get(5003)!==bytes)return
 const matches=ids.filter(id=>b.includes(id))
 if(matches.length===1)return {id:matches[0],bytes,total,state:bytes===total?'installing':'downloading'}
}
async function nativeTasks(addr,group,read,post){
 const ids=[...new Set(group.map(j=>j.ps.packageInfo?.content_id).filter(id=>/^[A-Z]{2}\d{4}-(PPSA|CUSA)\d{5}_\d{2}-[A-Z0-9_]{16}$/.test(id)))]
 const results=new Map()
 if(!ids.length)return results
 const root='/user/bgft/task'
 const list=await read('ps5/list-dir?'+new URLSearchParams({addr,path:root,limit:16})).catch(()=>null)
 if(!list?.entries||list.truncated)return results
 const dirs=list.entries.filter(e=>e.kind==='dir'&&/^[a-f0-9]{8}$/i.test(e.name))
 for(let i=0;i<dirs.length;i+=2){
  const pair=await Promise.allSettled(dirs.slice(i,i+2).map(async e=>{
   const record=await post('ps5/fs/read-preview',{addr,path:root+'/'+e.name+'/d0.pdb',max_bytes:16384},3000)
   return nativeProgress(record.base64,ids)
  }))
  for(const {value:t} of pair)if(t)results.set(t.id,results.has(t.id)?null:t)
 }
 return results
}
module.exports.nativeTasks=nativeTasks
