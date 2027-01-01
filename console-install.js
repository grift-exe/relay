// Installs that run on the console through Relay PS5. The console does the work and
// this record follows it. Success is only ever what the console reports.
const BACKEND='relay-ps5',WAIT=30000,OFFLINE=30*60000
const tracked=job=>job.ps?.backend===BACKEND
const live=job=>tracked(job)&&['queued','running','paused'].includes(job.ps.status)
// A console can pick an install back up after Relay gave up on it.
const lost=(job,now)=>tracked(job)&&['failed','interrupted'].includes(job.ps.status)&&now-job.ps.started<24*3600000
function revive(ps,state,now){
 if(ps.streamId==null||!mine(ps,state?.stream)||!['probing','streaming','paused','done'].includes(state.stream.state))return ps
 const {reason,error,offlineSince,...rest}=ps
 return follow({...rest,status:'running'},state,now)
}
// Saved before the request goes out, so a timeout or crash can be reconciled.
function begin({console:host,name,file,total,titleId,packageInfo,before,now}){
 return {backend:BACKEND,kind:'install',status:'queued',console:host,name,file,titleId,packageInfo,target:'',
  bytes:0,total:total||0,speed:0,left:null,streamId:null,before:before??null,started:now}
}
const STATES={probing:['running','preparing'],streaming:['running','installing'],paused:['paused','paused'],
 done:['done','done'],failed:['failed','failed'],cancelled:['cancelled','cancelled']}
function mine(ps,stream){
 if(!stream||stream.name!==ps.file)return false
 // Stream numbers restart with the payload, so the number alone never identifies an install.
 return ps.streamId==null?stream.id!==ps.before:stream.id===ps.streamId
}
function follow(ps,state,now){
 if(!state){
  const since=ps.offlineSince||now
  if(now-since>=OFFLINE)return {...ps,status:'interrupted',reason:'console_offline',speed:0,left:null}
  return {...ps,offlineSince:since,speed:0,left:null}
 }
 const {offlineSince,...known}=ps,stream=state.stream
 if(!mine(ps,stream)){
  if(ps.streamId==null&&now-ps.started<WAIT)return known
  return {...known,status:'interrupted',reason:ps.streamId==null?'not_accepted':'console_lost',speed:0,left:null}
 }
 const next=STATES[stream.state]
 if(!next)return {...known,streamId:stream.id}
 const moving=stream.state==='streaming'
 return {...known,streamId:stream.id,status:next[0],phase:next[1],
  // Paused at nothing means the PS5 dropped its half.
  bytes:stream.state==='paused'?stream.bytes??known.bytes:stream.state==='probing'?known.bytes:stream.bytes||known.bytes,total:stream.total||known.total,
  speed:moving?stream.speed||0:0,left:moving&&stream.left>0?stream.left:null}
}
module.exports={BACKEND,tracked,live,lost,begin,follow,revive}
