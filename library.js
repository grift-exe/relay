function version(value){
 const v=String(value||'').trim().match(/^v?(\d{1,3}\.\d{1,3}(?:\.\d{1,3})?)$/i)
 return v?.[1]
}
function compareVersions(a,b){
 const x=a.split('.').map(Number),y=b.split('.').map(Number)
 for(let i=0;i<3;i++){
 const diff=(x[i]||0)-(y[i]||0)
 if(diff)return diff
 }
 return 0
}
function newerUpdate(installed,variants){
 if(!version(installed))return null
 const candidates=[]
 for(const v of variants)for(const l of v.links){
 const label=String(l.name||'')
 if(/backport|dlc|fix/i.test(label))continue
 const match=label.match(/\b(?:update|patch)\s+v?(\d{1,3}\.\d{1,3}(?:\.\d{1,3})?)(?![\d.])/i)
 if(match&&compareVersions(match[1],version(installed))>0)candidates.push(match[1])
 }
 return candidates.sort((a,b)=>compareVersions(b,a))[0]||null
}
function writableDrives(storage){
 return (Array.isArray(storage?.volumes)?storage.volumes:[]).filter(v=>v?.writable&&!v.is_placeholder&&v.total_bytes>0&&!v.source_image)
 .map(v=>({name:v.drive_name||v.path,total:v.total_bytes,free:v.free_bytes}))
}
async function installCheck(read,addr,bytes){
 const host=encodeURIComponent(addr)
 const [storage,status]=await Promise.allSettled([
 read('ps5/volumes?addr='+host),
 read('ps5/power/ddp-status?console='+host)
 ])
 const drives=writableDrives(storage.value).filter(d=>Number.isSafeInteger(d.free)&&d.free>=0&&d.free<=d.total)
 const connected=!!(drives.length||status.value?.system_version)
 const low=drives.length>0&&drives.every(d=>d.free<bytes)
 const lines=[connected?'PS5 responded':'Could not verify the PS5 connection. Check that the console is awake and PS5Upload is connected.']
 if(!drives.length)lines.push('Free space unavailable. Check storage on the PS5.')
 for(const d of drives)lines.push((d.name||'Console drive')+' · '+(d.free/1e9).toFixed(2)+' GB free')
 if(low)lines.push('No reported drive has enough free space for this package.')
 else if(drives.length)lines.push('Check the install drive. Installation may require extra space.')
 return {low,drives:drives.map(d=>({name:d.name||'',free:d.free})),storageKnown:drives.length>0,warn:!connected||low,detail:lines.join('\n')}
}
async function inventory(read,addr){
 if(!addr)return {reason:'Select a console in Connections',titles:[],drives:[]}
 const query='?addr='+encodeURIComponent(addr)
 const [live,storage]=await Promise.all([
 read('ps5/apps/installed'+query).catch(()=>null),
 read('ps5/volumes'+query).catch(()=>null)
 ])
 const titles=new Map()
 const partial=!!(live?.incomplete||live?.registered_unavailable)
 let cached=false
 if(!live||partial){
 const saved=await read('games/installed').catch(()=>null)
 if(Array.isArray(saved)){
 cached=true
 for(const g of saved)if(g.hosts.includes(addr))titles.set(g.title_id,{id:g.title_id,title:g.title,cached:true})
 }
 }
 for(const g of live?.titles||[]){
 if(g.system){titles.delete(g.title_id);continue}
 titles.set(g.title_id,{id:g.title_id,title:g.title_name||g.title_id,cached:false})
 }
 const drives=writableDrives(storage)
 return {titles:[...titles.values()],drives,reason:live?(partial?'Partial console scan':'Live console'):cached?'Cached inventory · Console helper unavailable':'Console inventory unavailable'}
}
async function recompPreflight(read,addr,titleId,destination,bytes){
 if(!/^[A-Z]{4}\d{5}$/.test(titleId)||!Number.isSafeInteger(bytes)||bytes<=0)throw Error('Invalid recomp install request')
 const query='?addr='+encodeURIComponent(addr),host=encodeURIComponent(addr)
 const [installed,storage,target]=await Promise.all([
  read('ps5/apps/installed'+query),read('ps5/volumes'+query),read('ps5/fs/stat?'+new URLSearchParams({addr,path:destination,missing_ok:'true'}))
 ])
 if(!Array.isArray(installed?.titles))throw Error('Could not verify installed PS5 titles')
 if(installed.titles.some(t=>String(t.title_id||'').toUpperCase()===titleId))throw Error(titleId+' is already installed. Relay will not replace it.')
 if(target?.kind||target?.exists===true)throw Error('The destination already exists. Relay will not replace it.')
 if(target?.kind!==null&&target?.exists!==false&&target?.missing!==true)throw Error('Could not verify that the destination is empty')
 const drives=writableDrives(storage).filter(d=>Number.isSafeInteger(d.free)&&d.free>=0&&d.free<=d.total)
 if(!drives.length)throw Error('Could not verify free space on a writable PS5 drive')
 if(drives.every(d=>d.free<bytes))throw Error('No writable PS5 drive has enough free space for this port')
 return {drives,required:bytes,destination,titleId}
}
if(typeof module!=='undefined')module.exports={installCheck,inventory,recompPreflight,version,newerUpdate}

// A registered title can be left behind by a failed install. Keep the
// latest attempt separate from inventory evidence.
function recognition(titles,jobs,addr){
 const latest=new Map()
 for(const job of [...jobs].reverse()){
  const ps=job.ps,id=String(ps?.titleId||job.gameKey||'').toUpperCase()
  if(ps?.kind!=='install'||ps.console!==addr||!/^(PPSA|CUSA)\d{5}$/.test(id)||latest.has(id))continue
  const task=ps.consoleProgress?.state
  const failed=['failed','interrupted','cancelled','canceled','gone'].includes(ps.status)||
    ['failed','cancelled','canceled'].includes(ps.verdict)||['failed','cancelled','canceled'].includes(task)
  latest.set(id,failed?'failed':['queued','running'].includes(ps.status)?'active':'unverified')
 }
 return titles.map(t=>({...t,recognition:latest.get(t.id.toUpperCase())||'unverified'}))
}
function titleLabel(t){
 if(!t)return ''
 if(t.cached)return 'Cached PS5 entry'
 if(t.recognition==='failed')return 'Title detected · Last install failed'
 if(t.recognition==='active')return 'Install in progress'
 return 'Title detected · Launch unverified'
}
if(typeof module!=='undefined')Object.assign(module.exports,{recognition,titleLabel})
