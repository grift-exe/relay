// Keeps Relay PS5 in Payload Manager's startup list. Only Relay's own entry is ever added,
// updated or removed: the rest of the list is the user's, and may change between two reads.
const fs=require('node:fs'),zlib=require('node:zlib')
const NAME='relay-ps5.elf',SLOT='local/relay'
const ours=p=>p.filename===NAME&&(p.slot||p.folder)===SLOT
const names=p=>[p.slot,p.path,p.filename].filter(Boolean)
const same=(a,b)=>a.length===b.length&&a.every((x,i)=>x===b[i])
function create({read,post,file}){
 async function look(host){
  const data=await read('ps5/pldmgr?'+new URLSearchParams({host}))
  if(!data?.present)return null
  const list=data.autoload?.list
  if(data.autoload_error||data.payloads_error||!Array.isArray(list)||!Array.isArray(data.payloads))throw Error('Relay could not read the startup list on your PS5, so nothing was changed. Try again in a moment.')
  const copy=data.payloads.find(ours),entry=copy&&list.find(x=>names(copy).includes(x))
  return {list,enabled:!!data.autoload.enabled,copy,entry,crowded:!copy&&data.payloads.some(p=>(p.slot||p.folder)===SLOT)}
 }
 async function current(host,copy){
  if(!copy?.path)return null
  const answer=await post('ps5/fs/hash',{addr:host,path:copy.path,algo:'crc32'},60000).catch(()=>null)
  return Number.isInteger(answer?.crc32)?answer.crc32===zlib.crc32(fs.readFileSync(file())):null
 }
 async function status(host){
  const now=await look(host)
  if(!now)return {manager:false,on:false,current:null}
  const on=now.enabled&&!!now.entry
  return {manager:true,on,current:on?await current(host,now.copy):null}
 }
 async function write(host,enabled,list){
  const kept=(await post('ps5/pldmgr/autoload',{host,enabled,list}))?.autoload
  if(!kept||kept.enabled!==enabled||!same(kept.list||[],list))throw Error('Payload Manager did not keep the change. Check its startup list on your PS5.')
 }
 // Stores this version, for the startup list and for the Relay tile, which starts it from there.
 async function store(host,now){
  now??=await look(host)
  if(!now)return null
  if(now.crowded)throw Error('Payload Manager already has something else stored as “relay”. Remove it there first.')
  if(now.copy&&await current(host,now.copy)===true)return now
  const stored=await post('ps5/pldmgr/store',{host,filename:NAME,local_path:file(),confirmed:!!now.copy},60000)
  if(!stored?.ok||!(now=await look(host))?.copy)throw Error('Payload Manager did not store Relay PS5.')
  return now
 }
 // approve(others) is asked when startup loading is switched off: turning it on starts those too.
 async function on(host,approve){
  let now=await look(host)
  if(!now)throw Error('Payload Manager is not running on this PS5.')
  if(now.crowded)throw Error('Payload Manager already has something else stored as “relay”. Remove it there first.')
  const others=now.list.filter(x=>x!==now.entry&&!x.startsWith('!'))
  if(!now.enabled&&others.length&&!await approve(others))return false
  now=await store(host,now)
  if(now.enabled&&now.entry)return true
  await write(host,true,now.entry?now.list:[...now.list,names(now.copy)[0]])
  return true
 }
 async function off(host){
  const now=await look(host)
  if(!now)throw Error('Payload Manager is not running on this PS5.')
  if(now.entry)await write(host,now.enabled,now.list.filter(x=>x!==now.entry))
  return true
 }
 return {status,on,off,store}
}
module.exports={create,NAME,SLOT}
