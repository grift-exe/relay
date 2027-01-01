// Keep signed links out of the renderer and Relay's saved queue. Retrying
// the identical TorBox request can return the same URL on a failing host.
const {http}=require('./catalog')
const {setTimeout:wait}=require('node:timers/promises')

async function streamLink(tor,token,cloud,form){
 const batch=form==='batch'
 const params=new URLSearchParams({token,web_id:cloud.id,[batch?'file_ids':'file_id']:cloud.file})
 if(form==='named')params.set('append_name','true')
 const data=await tor((batch?'requestdl/batch?':'requestdl?')+params,{cache:'no-store'})
 const item=batch&&Array.isArray(data)&&data.length===1?data[0]:null
 const url=batch?(item?.success===true&&String(item.file_id)===String(cloud.file)&&item.url):data
 if(typeof url!=='string'||!http(url)?.startsWith('https://'))throw Error('Invalid TorBox link')
 return url
}

// A 206 alone is insufficient. Bound the read even if the server ignores Range,
// sends a different object, truncates the body or omits Content-Length.
async function readRange(fetcher,url,start,length,total){
 const end=start+length-1
 const r=await fetcher(url,{headers:{Range:'bytes='+start+'-'+end},cache:'no-store',credentials:'omit',
  redirect:'follow',signal:AbortSignal.timeout(12000)})
 const match=/^bytes (\d+)-(\d+)\/(\d+)$/i.exec(r.headers.get('content-range')||'')
 const size=Number(match?.[3]),bytes=r.headers.get('content-length')
 if(r.status!==206||!match||!Number.isSafeInteger(size)||size<=end||(total&&size!==total)||
    Number(match[1])!==start||Number(match[2])!==end||(bytes!==null&&Number(bytes)!==length)){
  await r.body?.cancel().catch(()=>{})
  return {reason:r.status===206?'invalid_range':'http_'+r.status}
 }
 if(!r.body)return {reason:'incomplete'}
 let received=0,prefix=''
 for await(const chunk of r.body){
  received+=chunk.byteLength
  if(received>length)return {reason:'invalid_range'}
  if(prefix.length<4)prefix+=String.fromCharCode(...chunk.subarray(0,4-prefix.length))
 }
 if(received!==length)return {reason:'incomplete'}
 return {size,prefix}
}

async function checkRanges(fetcher,url,total){
 const known=Number.isSafeInteger(total)&&total>0?total:null
 const length=known?Math.min(65536,Math.max(1,Math.floor(known/3))):65536
 try{
  const head=await readRange(fetcher,url,0,length,known)
  if(head.reason)return {ok:false,reason:head.reason}
  const size=head.size
  if(size>=3*length){
   for(const start of [Math.floor(size/2),size-length]){
    const part=await readRange(fetcher,url,start,length,size)
    if(part.reason)return {ok:false,reason:part.reason}
   }
  }
  return {ok:true,size,packageHeader:/^\x7f(CNT|FIH|LIH)$/.test(head.prefix)}
 }catch(e){
  return {ok:false,reason:e.name==='TimeoutError'?'timeout':'connection'}
 }
}
function rangeProblem(reason){
 if(reason.startsWith('http_'))return 'The package server returned HTTP '+reason.slice(5)+' for a byte range.'
 return {invalid_range:'The server returned a different size or byte range.',
  incomplete:'The package server sent an incomplete byte range.',
  timeout:'The package server timed out.'}[reason]||'The PC lost the connection to the package server.'
}

function probeProblem(status,error){
 if(!status)return 'PS5Upload could not be reached or its check timed out.'
 const upstream=/server answered (\d{3})\b/i.exec(error)
 if(upstream)return 'The package server returned HTTP '+upstream[1]+' during the PS5Upload check.'
 const message=/reset/i.test(error)?'The connection between PS5Upload and the package server was reset':
  /connection refused|could not reach|connect error/i.test(error)?'PS5Upload could not connect to the package server':
  /timed? ?out|timeout/i.test(error)?'The package check timed out':'PS5Upload could not read the package header'
 return message+' (HTTP '+status+').'
}

// No queue or console actions in this retry loop. Without a metadata probe
// (explicit direct fallback), require a readable package signature as well.
async function prepareStream({link,probe,fetcher,total,sleep=wait,avoidHosts=[]}){
 const forms=probe?['single','named','batch']:['named','batch','single']
 const hosts=new Set()
 const avoided=new Set(avoidHosts.map(host=>String(host).toLowerCase()))
 let problem,links=0
 for(const [attempt,form] of forms.entries()){
  if(attempt)await sleep(attempt===1?1000:3000)
  let url
  try{url=await link(form)}
  catch(e){
   const status=e.status
   problem='TorBox could not issue a download link'+(status?' (HTTP '+status+')':'')+'.'
   if([401,403,429].includes(status))throw Error(problem)
   continue
  }
  hosts.add(new URL(url).hostname)
  links++
  let info
  if(probe){
   const r=await probe(url).catch(()=>null)
   info=await r?.json().catch(()=>null)
   const error=String(info?.error||'')
   // The pinned engine also reports "no readable PKG header" when a
   // multi-connection read fails. Only explicit invalid packages are final.
   if(info?.reason==='not_a_package'||/not a package/i.test(error)||(r?.ok&&info&&!info.content_id))throw invalidPackage()
   if(!r?.ok||!info?.content_id){
    problem=probeProblem(r?.status,error)
    if(r&&!r.ok&&r.status<500&&r.status!==408)throw Error(problem)
    if(!/no readable pkg header|does not look like a .*package/i.test(error))continue
    info=null
   }
  }
  const ranges=await checkRanges(fetcher,url,info?.total_size||total)
  if(!ranges.ok){problem=rangeProblem(ranges.reason);continue}
  if(!ranges.packageHeader){
   if(!info?.content_id)throw invalidPackage()
   problem='The server returned different file data after the package check.'
   continue
  }
  if(probe&&!info?.content_id)continue
  if(avoided.has(new URL(url).hostname.toLowerCase())){
   problem='TorBox only returned a checked link on the CDN host that stalled previously.'
   continue
  }
  return {url,info,checkedAt:Date.now()}
 }
 const repeat=links>1&&hosts.size===1?' TorBox returned the same server each time.':''
 return {problem:problem+' Checked 3 times.'+repeat}
}

const invalidPackage=()=>Error('This can’t be streamed. Download it to this PC instead.')
function samePackage(a,b){
 return a.content_id===b.content_id&&a.title_id===b.title_id&&a.total_size===b.total_size&&
  a.app_ver===b.app_ver&&a.category===b.category&&(!a.fingerprint||a.fingerprint===b.fingerprint)
}
module.exports={streamLink,checkRanges,prepareStream,samePackage}
