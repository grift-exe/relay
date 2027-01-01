// A download that Relay's browser caught may be able to go straight to the PS5. The PS5 has to
// be able to ask for it again on its own, in pieces, with what the browser would have sent.
const {http}=require('./catalog')
const {checkRanges}=require('./stream-check')
const LIMITS={cookie:4095,referer:1023,agent:255}
const PIECE=65536

async function linkOf(item,page,profile){
 const url=http(item.getURL())
 if(!url?.startsWith('https://')||url.length>4095)return null
 const cookies=await profile.cookies.get({url})
 const referer=http(page.getURL())||''
 const link={url,cookie:cookies.map(c=>c.name+'='+c.value).join('; '),referer,agent:page.getUserAgent()}
 if(Object.keys(LIMITS).some(k=>link[k].length>LIMITS[k]||/[^\x20-\x7e]/.test(link[k])))return null
 return link
}
// Asks the way the PS5 will: the cookie only for the link's own site, and no browser around it.
const asPs5=(link,fetcher)=>(url,options={})=>fetcher(url,{...options,headers:{...options.headers,
 'User-Agent':link.agent,...(link.cookie?{Cookie:link.cookie}:{}),...(link.referer?{Referer:link.referer}:{})}})

async function identity(fetcher,url){
 const r=await fetcher(url,{headers:{Range:'bytes=0-'+(PIECE-1)},signal:AbortSignal.timeout(12000)})
 if(r.status!==206){await r.body?.cancel().catch(()=>{});return null}
 const head=Buffer.from(await r.arrayBuffer()).toString('latin1')
 if(!/^\x7f(CNT|FIH|LIH)$/.test(head.slice(0,4)))return null
 const id=head.match(/[A-Z]{2}\d{4}-((?:PPSA|CUSA)\d{5})_\d\d-[A-Z0-9_]{16}/)
 return id&&{content_id:id[0],title_id:id[1]}
}
// How many pieces the host serves at the same time. The PS5 needs at least two.
async function together(fetcher,url,size,count){
 const step=Math.floor(size/(count+1))
 const got=await Promise.all(Array.from({length:count},async(_,i)=>{
  try{
   const start=step*(i+1),r=await fetcher(url,{headers:{Range:'bytes='+start+'-'+(start+1023)},signal:AbortSignal.timeout(12000)})
   if(r.status!==206){await r.body?.cancel().catch(()=>{});return false}
   return (await r.arrayBuffer()).byteLength===1024
  }catch{return false}
 }))
 return got.every(Boolean)
}
// {info,connections} when the PS5 can take it, otherwise null. Nothing here throws a link.
async function checkLink(link,total,fetcher=fetch){
 const ask=asPs5(link,fetcher)
 try{
  const ranges=await checkRanges(ask,link.url,total>0?total:null)
  if(!ranges.ok||!ranges.packageHeader||ranges.size<4*PIECE)return null
  const id=await identity(ask,link.url)
  if(!id)return null
  for(const connections of [4,2])if(await together(ask,link.url,ranges.size,connections))
   return {info:{...id,total_size:ranges.size},connections}
 }catch{}
 return null
}
module.exports={linkOf,checkLink}
