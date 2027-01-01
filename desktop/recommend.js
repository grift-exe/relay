function firmware(raw){
 const match=String(raw||'').match(/^(\d{2})(\d{2})\d{4}$/)
 return match?Number(match[1])+'.'+match[2]:null
}

function bundles(links){
 const groups=new Map()
 links.forEach((link,index)=>{
 const host=new URL(link.url).hostname.replace(/^www\./,'')
 const m=String(link.name||'').match(/^(.+?)[\s·-]+(?:part|pt\.?)\s*#?(\d+)(\s*\([\w ]+\))?$/i)
 const title=m?m[1]+(m[3]||''):String(link.name||host)
 const k=m?title+'@'+host:index
 if(!groups.has(k))groups.set(k,{title,host,items:[]})
 groups.get(k).items.push({index,num:m?Number(m[2]):1,url:link.url})
 })
 return [...groups.values()].map(group=>{
 group.items.sort((a,b)=>a.num-b.num)
 group.valid=group.items.every((item,i)=>item.num===i+1)&&new Set(group.items.map(x=>x.url)).size===group.items.length
 return group
 })
}

const FORMATS=[['fpkg',/\bfpkg\b|\bpkg\b/i],['compressed',/\bzstd\b|\blz4\b|\blizard\b|\bffpfsc\b/i],['image',/\bexfat\b/i],['full',/\bdump\b|\bfolder\b/i]]
const formatOf=text=>/\bfolder\b|\bdump\b/i.test(text||'')&&/ffpfsc/i.test(text)?'full':FORMATS.find(([,pattern])=>pattern.test(String(text||'')))?.[0]||null
// What a file really is, going by its own name instead of the listing's label.
function realFormat(name){
 const n=String(name||'')
 return /\.pkg$/i.test(n)?'fpkg':/ffpfsc|zstd|lz4|lizard/i.test(n)?'compressed':/\.exfat$/i.test(n)?'image':/-app\.(part\d+\.)?(rar|7z|zip)$/i.test(n)?'full':null
}
const volume=name=>{const m=String(name).match(/^(.*?)\.(?:part(\d+)\.rar|(?:7z|zip|rar)\.(\d{3}))$/i);return m?{set:m[1].toLowerCase(),num:Number(m[2]||m[3])}:null}
const STUB=20e6
const compact=format=>format==='fpkg'||format==='compressed'
// Fake packages stop working above this firmware.
const FPKG_LIMIT=[14,42]
function fitFor(format,profile,packageName=''){
 const packageId=String(packageName||'').toUpperCase().match(/(?:PPSA|CUSA)\d{5}/)?.[0]||null
 const gameId=String(profile.gameId||'').toUpperCase().match(/^(?:PPSA|CUSA)\d{5}$/)?.[0]||null
 const reasons=[]
 if(packageId&&gameId&&packageId!==gameId)return {status:'blocked',reasons:['Package title ID '+packageId+' does not match '+gameId]}
 if(packageId&&gameId)reasons.push('Package ID matches')
 const required={fpkg:['fakePackage','kstuff'],compressed:['compressedGames','AMPR Emu'],image:['shadowMount','ShadowMount+'],full:['shadowMount','ShadowMount+']}[format]
 if(required&&profile.capabilities?.[required[0]]===false)return {status:'blocked',reasons:[required[1]+' is not active on the PS5']}
 if(format==='fpkg'){
  const [major,minor]=String(profile.fw||'0.0').split('.').map(Number)
  if((major>FPKG_LIMIT[0]||(major===FPKG_LIMIT[0]&&minor>FPKG_LIMIT[1]))&&profile.capabilities?.fakePackage!==true)
   return {status:'blocked',reasons:['FPKG is outside Relay’s conservative firmware range; kstuff is not confirmed active']}
 }
 if(required){
  const [key,label]=required,value=profile.capabilities?.[key]
  reasons.push(value===true?label+' is active':label+' status is unknown')
 }else reasons.push('Package format requirements are unknown')
 if(gameId&&!packageId)reasons.push('Package title ID has not been verified')
 return {status:reasons.some(reason=>/unknown|not been verified/i.test(reason))?'uncertain':'supported',reasons}
}
function minimum(title){
 const m=title.match(/(?:^|\s)(\d{1,2})\.(xx|\d{2})(?=[\s+]|$)/i)
 return m?{major:+m[1],minor:/x/i.test(m[2])?null:+m[2],text:m[1]+'.'+m[2]}:null
}
function recommend(variants,profile){
 if(!profile.fw)return null
 const held=new Map((profile.held||[]).map(h=>typeof h==='string'?[h,null]:[h.url,h.files]))
 const weigh=url=>(held.get(url)||[]).reduce((n,f)=>n+(f.size||0),0)
 const [major,minor]=profile.fw.split('.').map(Number)
 const choices=[],largest=Math.max(0,...[...held.keys()].map(weigh))
 for(const v of variants){
 // Some listings call separate complete copies 'part 1' and 'part 2'. Take those one by one.
 const groups=bundles(v.links).flatMap(g=>g.items.length>1&&g.items.some(i=>held.get(i.url)?.length===1&&!volume(held.get(i.url)[0].name))?g.items.map(i=>({...g,items:[i],valid:true})):[g])
 // A listing's size only describes a link when everything in it is one format.
 const kinds=new Set(groups.map(g=>formatOf(g.title)||formatOf(v.format)))
 for(const group of groups){
 const {title,items,host,valid}=group
 const known=items.map(i=>held.get(i.url)),real=known.every(f=>f?.length)?known.flat():null
 const total=real?real.reduce((n,f)=>n+(f.size||0),0):0
 if(real){
 const parts=real.map(f=>volume(f.name))
 if(total<STUB||total<largest*.15)continue
 if(parts.some(Boolean)&&!parts.every((p,i)=>p&&p.set===parts[0].set&&p.num===i+1))continue
 if(parts[0]&&parts.length===1)continue
 }
 // A backport is a small patch unless its size shows it's the whole game.
 if(!valid||!real&&/back\s?port/i.test(title)||/original files|patch|update|dlc|part\s*\d|#\s*\d|fix|demo|trial|psvr|arabic|\[?apr-emu/i.test(title)||/psvr|arabic/i.test(v.format||''))continue
 const format=real&&realFormat(real[0].name)||formatOf(title)||formatOf(v.format)
 const base=title.match(/^(?:(USA|EUR|JPN|ASIA|KOR|UK|US|EU)\s+)?(?:FW\s*)?(\d{1,2})\.(xx|\d{2})\s+(?:Base|Game)\b/i)
 if(!base&&!compact(format))continue
 const need=base?{major:+base[2],minor:/x/i.test(base[3])?null:+base[3],text:base[2]+'.'+base[3]}:minimum(title)
 if(need&&(need.major>major||(need.major===major&&(need.minor===null||need.minor>minor))))continue
 const packageName=real?.[0]?.name||''
 const fit=fitFor(format,profile,packageName)
 const ready=items.every(item=>held.has(item.url))
 const cloud=ready||profile.domains.some(d=>host===d||host.endsWith('.'+d))
 const direct=items.every(item=>/\.(zip|7z|rar|pkg|ffpfsc|exfat|\d{3})$/i.test(new URL(item.url).pathname))
 if(!cloud&&!direct)continue
 choices.push({...group,cloud,held:ready,source:v.source,format,region:base?.[1]||'',requirement:need?.text||'',direct:!!real&&real.length===1&&/\.pkg$/i.test(real[0].name),size:total||kinds.size===1&&v.bytes||null,fit})
 }
 }
 // Smaller kinds first, then what TorBox already holds, then a known smaller size, then the easier download.
 // A plain .pkg installs without touching this PC, so it beats one inside an archive.
 const tier=c=>c.direct?0:c.format==='fpkg'?1:c.format==='compressed'?2:3
 const kind=c=>tier(c)<3?0:1
 const fitRank=c=>c.fit.status==='supported'?0:c.fit.status==='uncertain'?1:2
 const order=(a,b)=>fitRank(a)-fitRank(b)||kind(a)-kind(b)||Number(b.held)-Number(a.held)||tier(a)-tier(b)||Number(b.cloud)-Number(a.cloud)||(tier(a)<3?(a.size||Infinity)-(b.size||Infinity)||0:0)||a.items.length-b.items.length
 choices.sort(order)
 const best=choices[0]||null
 for(const pick of [best,choices.find(c=>tier(c)===3)])if(pick&&!pick.cloud&&pick.items.length===1){
 const filename=url=>new URL(url).pathname.split('/').pop()
 const release=c=>c.title.split(' - ')[0].trim().toLowerCase()
 pick.mirrors=choices.filter(c=>c.source===pick.source&&c.host!==pick.host&&
 !c.cloud&&c.items.length===1&&release(c)===release(pick)&&
 filename(c.items[0].url)===filename(pick.items[0].url)).map(c=>c.items[0].url)
 }
 // Everything else worth trying, never switching to a much bigger version unasked.
 const routes=pick=>pick.cloud?choices.filter(c=>c.cloud&&kind(c)===kind(pick)).slice(0,12):[]
 if(best){
 best.full=tier(best)<3&&choices.find(c=>tier(c)===3)||null
 if(best.full)best.full.routes=routes(best.full)
 best.routes=routes(best)
 }
 return best
}
// Links worth asking TorBox about when looking for packages that stream.
const packageLinks=game=>/^PPSA\d{5}$/.test(game.id)?(game.variants||[]).flatMap(v=>(v.links||[]).filter(l=>/\.pkg\b/i.test(l.name+' '+l.url)||(formatOf(l.name)||formatOf(v.format))==='fpkg')):[]
// The game's own packages that are ready to stream, or nothing.
function ready(game,files,fw){
 const held=packageLinks(game).filter(l=>files.has(l.url)).map(l=>({url:l.url,files:files.get(l.url)}))
 const profile=typeof fw==='object'?fw:{fw,domains:[]}
 const choice=held.length?recommend(game.variants,{...profile,gameId:game.id,domains:[],held}):null
 return choice?.direct&&choice.fit.status==='supported'?choice:null
}
// Other releases of exactly the same game, such as another region.
const plainTitle=title=>String(title||'').normalize('NFKD').toLowerCase().replace(/[^\p{L}\p{N}]/gu,'')
const twins=(game,games)=>/^PPSA\d{5}$/.test(game.id)?games.filter(g=>g!==game&&g.id!==game.id&&/^PPSA\d{5}$/.test(g.id)&&g.variants?.length&&plainTitle(g.title)===plainTitle(game.title)).slice(0,5):[]
// One that streams to the console, for when this release can't.
function streaming(game,games,profile){
 return twins(game,games).map(g=>({game:g,choice:recommend(g.variants,{...profile,gameId:g.id})})).filter(t=>t.choice?.direct&&t.choice.cloud&&t.choice.fit.status==='supported').sort((a,b)=>a.choice.size-b.choice.size)[0]||null
}
if(typeof module!=='undefined')module.exports={recommend,bundles,firmware,formatOf,realFormat,STUB,twins,streaming,packageLinks,ready,fitFor}
