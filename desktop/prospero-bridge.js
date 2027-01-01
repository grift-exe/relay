const {isIP}=require('node:net')
const PORT=8135,MAX_BODY=1024*1024
function address(host){
 if(typeof host!=='string'||isIP(host)!==4)throw Error('Enter a valid PS5 IPv4 address')
 return 'http://'+host+':'+PORT
}
const number=v=>typeof v==='number'&&Number.isFinite(v)&&v>=0?v:null
const text=(v,max=256)=>typeof v==='string'?v.replace(/https?:\/\/\S+/gi,'[link]').replace(/[\x00-\x1f\x7f]/g,'').slice(0,max):''
function job(raw,stream=false){
 if(!raw||typeof raw!=='object'||Array.isArray(raw)||!Number.isSafeInteger(raw.id)||raw.id<1)throw Error('Unsupported Relay PS5 job response')
 const known=stream?['probing','streaming','paused','done','failed','cancelled']:['queued','running','paused','done','failed','cancelled']
 const state=known.includes(raw.state)?raw.state:'unknown'
 const running=state==='running'||state==='streaming'
 return {id:raw.id,name:text(raw.name),state,bytes:number(stream?raw.inst_bytes:raw.done),total:number(raw.size),
  speed:running?number(raw.speed):null,left:running?number(raw.eta):null,
  // Raw error strings and provider/auth objects may contain credentials.
  attention:state==='failed',kind:stream?'stream':'download'}
}
function normalize(raw){
 if(!raw||typeof raw!=='object'||!/^\d+\.\d+\.\d+(?:[-+][\w.-]+)?$/.test(raw.version)||
 !Number.isSafeInteger(raw.build)||raw.build<0||!Array.isArray(raw.downloads)||raw.downloads.length>1024||
 !Object.hasOwn(raw,'stream')||number(raw.uptime)===null)throw Error('Unsupported Relay PS5 state response')
 return {version:raw.version,build:raw.build,firmware:/^[\d.]{1,20}$/.test(raw.firmware)?raw.firmware:null,
  uptime:raw.uptime,downloads:raw.downloads.map(r=>job(r)),stream:raw.stream===null?null:job(raw.stream,true),
  installing:raw.pkg_active===true,mode:'monitor'}
}
function createProspero({fetch:fetcher=globalThis.fetch,timeout=5000}={}){
 async function read(url,signal,limit){
  let response,reader
  try{
   response=await fetcher(url,{method:'GET',signal,redirect:'error',credentials:'omit',cache:'no-store',headers:{Accept:'application/json, text/plain'}})
   if(!response.ok)throw Error('Relay PS5 returned HTTP '+response.status)
   if(Number(response.headers.get('content-length'))>limit)throw Error('Relay PS5 response is too large')
   reader=response.body?.getReader()
   if(!reader)throw Error('Empty Relay PS5 response')
   const chunks=[];let size=0
   for(;;){
    const {done,value}=await reader.read()
    if(done)break
    size+=value.byteLength
    if(size>limit)throw Error('Relay PS5 response is too large')
    chunks.push(Buffer.from(value))
   }
   return Buffer.concat(chunks).toString('utf8')
  }finally{if(reader)await reader.cancel().catch(()=>{})}
 }
 async function status(host){
  const base=address(host),signal=AbortSignal.timeout(timeout)
  try{
   if((await read(base+'/ping',signal,64)).trim()!=='relayps5-ok')throw Error('This service is not a supported Relay PS5 service')
   let raw
   try{raw=JSON.parse(await read(base+'/api/state',signal,MAX_BODY))}catch(e){
    if(e instanceof SyntaxError)throw Error('Invalid Relay PS5 response')
    throw e
   }
   return {host,url:base+'/',...normalize(raw),checkedAt:Date.now()}
  }catch(e){
   // Never forward network exception text (which may include URLs) to the renderer.
   if(signal.aborted)throw Error('Relay PS5 did not respond in time')
   if(/^(Unsupported Relay PS5|Invalid Relay PS5|Empty Relay PS5|Relay PS5 (response|returned)|This service)/.test(e.message))throw Error(e.message)
   throw Error('Could not reach Relay PS5 on this PS5')
  }
 }
 async function startStream(host,{url,name,dir='/data/homebrew',webId,fileId,link,connections,submitting=()=>{}}={}){
  const base=address(host)
  const torboxFile=webId!==undefined||fileId!==undefined
  if(torboxFile){
   // TorBox numbers files from 0; only the download itself starts at 1.
   const validId=value=>/^(?:0|[1-9]\d{0,14})$/.test(String(value))
   if(!validId(webId)||Number(webId)===0||!validId(fileId))throw Error('TorBox file identity is invalid')
   const source=new URL('https://api.torbox.app/v1/api/webdl/requestdl')
   source.searchParams.set('web_id',String(webId));source.searchParams.set('file_id',String(fileId));url=source.href
  }
  let target
  try{target=new URL(url)}catch{throw Error('Package link is invalid')}
  if(target.protocol!=='https:'||target.username||target.password||torboxFile&&target.hostname!=='api.torbox.app')throw Error(torboxFile?'Relay PS5 requires a secure TorBox package link':'Relay PS5 requires a secure package link')
  if(typeof name!=='string'||!name.toLowerCase().endsWith('.pkg')||name.length>240)throw Error('Package name is invalid')
  const before=await status(host)
  if(before.stream&&['probing','streaming','paused'].includes(before.stream.state))throw Error('Relay PS5 already has a stream in progress')
  submitting(before.stream)
  // Past this point the console may have the request even if the answer is lost.
  const unsure=message=>Object.assign(Error(message),{ambiguous:true})
  const signal=AbortSignal.timeout(timeout)
  let response,body
  try{
   response=await fetcher(base+'/api/stream',{method:'POST',signal,redirect:'error',credentials:'omit',cache:'no-store',headers:{Accept:'application/json','Content-Type':'application/json'},body:JSON.stringify({url:target.href,name,dir,...(torboxFile?{}:{cookie:link?.cookie,referer:link?.referer,agent:link?.agent,connections})})})
   body=await response.text()
  }catch(e){throw unsure(signal.aborted?'Relay PS5 submission timed out; check its dashboard before retrying.':'Could not submit to Relay PS5; check its dashboard before retrying.')}
  let result
  try{result=JSON.parse(body)}catch{throw unsure('Relay PS5 returned an invalid submission response; check its dashboard before retrying.')}
  if(!response.ok||result.ok!==true)throw Error(text(result.error||'Relay PS5 refused the stream',180))
  // Do not report success from an acknowledgement alone; reconcile with the named stream.
  const after=await status(host).catch(e=>{throw unsure(e.message)})
  if(!after.stream||after.stream.name!==name||!['probing','streaming','paused','done','failed'].includes(after.stream.state))throw unsure('Relay PS5 accepted the request but its stream is not visible yet. Check its dashboard before retrying.')
  return after.stream
 }
 // Carries on a paused install. The caller has checked that it is the right one.
 async function resume(host,id){
  const now=await status(host)
  if(now.stream?.id!==id||now.stream.state!=='paused')throw Error('This install is no longer paused on the PS5')
  let result
  try{
   const response=await fetcher(address(host)+'/api/stream/resume',{method:'POST',signal:AbortSignal.timeout(timeout),redirect:'error',credentials:'omit',cache:'no-store',headers:{Accept:'application/json','Content-Type':'application/json'},body:'{}'})
   result=await response.json()
  }catch{throw Error('Relay PS5 did not answer. Check the PS5 before trying again.')}
  if(result?.ok!==true)throw Error('Relay PS5 could not resume this install')
 }
 return {status,startStream,resume}
}
module.exports={address,normalize,createProspero}
