const editions=/\b(directors cut|remake|remastered|complete edition|definitive edition|ultimate edition|deluxe edition|gold edition|premium edition|special edition|digital deluxe|of thieves collection)\b/g
const roman={ii:2,iii:3,iv:4,v:5,vi:6,vii:7,viii:8,ix:9,x:10,xi:11,xii:12,xiii:13,xiv:14,xv:15,xvi:16}
function split(title){
 return String(title).normalize('NFD').replace(/\p{M}/gu,'').toLowerCase().replace(/['’]/g,'')
  .split(/[^\p{L}\p{N}]+/u).filter(Boolean).map(w=>String(roman[w]||w))
}
function words(title){
 return split(split(title).join(' ').replace(editions,' '))
}
// IGDB's spelling for curated names its search misses.
const spelling={
 'Dragon Ball Fighter Z':'Dragon Ball FighterZ',
 'Hollow Knight Voidheart Edition':'Hollow Knight',
 'Nioh Remastered The Complete Edition':'Nioh Remastered: Complete Edition',
 'Tomb Raider I-III Remastered':'Tomb Raider I•II•III Remastered'
}
const onPlatform=(game,number)=>(game.platforms||[]).some(p=>p.name==='PlayStation '+number)
// Picks the PlayStation release for a curated title. Exact names win, then edition, possessive or subtitle differences.
function pick(name,found,strict=false){
 name=spelling[name]||name
 const full=split(name).join(''),wanted=words(name),key=wanted.join('')
 const loose=list=>list.map(w=>w.replace(/s$/,'')).join('')
 const score=game=>{
  const own=words(game.name)
  if(split(game.name).join('')===full)return 4
  if(own.join('')===key)return 3
  if(loose(own)===loose(wanted))return 2
  if(strict)return 0
  const main=!game.game_type||[0,3,8,9,10,11].includes(game.game_type.id??game.game_type)
  if(main&&wanted.length>1&&own.length>wanted.length&&wanted.every((w,i)=>own[i]===w)&&!/^\d+$/.test(own[wanted.length]))return 1
  return 0
 }
 return (found||[]).filter(g=>onPlatform(g,4)||onPlatform(g,5)).map(game=>({game,score:score(game)})).filter(x=>x.score)
  .sort((a,b)=>b.score-a.score||onPlatform(b.game,5)-onPlatform(a.game,5)||(b.score<4?split(a.game.name).length-split(b.game.name).length:0)||!!b.game.cover-!!a.game.cover||(b.game.first_release_date||0)-(a.game.first_release_date||0))[0]?.game
}
function query(name){
 const escaped=String(spelling[name]||name).replaceAll('\\','\\\\').replaceAll('"','\\"')
 return 'search "'+escaped+'"; fields name,summary,first_release_date,game_type,cover.url,artworks.url,genres.name,platforms.name; where platforms = (48,167); limit 20;'
}
function row(name,game){
 const image=(url,size)=>url?String(url).replace(/^\/\//,'https://').replace(/\/t_[^/]+\//,'/t_'+size+'/'):''
 const cover=image(game.cover?.url,'cover_big')||image(game.artworks?.[0]?.url,'1080p')
 const art=image(game.artworks?.[0]?.url,'1080p')||cover
 return {title:game.name,titleId:'IGDB-'+game.id,aliases:[name],metadataOnly:true,cover,art,description:game.summary||'',release:game.first_release_date?new Date(game.first_release_date*1000).toISOString().slice(0,10):'',genre:(game.genres||[]).map(g=>g.name).join(' / '),platforms:(game.platforms||[]).map(p=>p.name),links:[]}
}
const delay=ms=>new Promise(r=>setTimeout(r,ms))
// IGDB allows 4 requests a second. `search` returns nothing inside a multiquery, so each title is its own request.
function client(send,{gap=300,backoff=1200}={}){
 let next=0
 async function request(name){
  for(let attempt=0;;attempt++){
   const at=Math.max(Date.now(),next);next=at+gap
   await delay(at-Date.now())
   const response=await send(query(name))
   if(response.ok)return response.json()
   if(response.status!==429)throw Error('IGDB search failed · HTTP '+response.status)
   if(attempt===3)throw Error('IGDB is still rate limiting requests. Wait a minute, then sync again.')
   next=Math.max(next,Date.now()+Math.max(backoff*2**attempt,(Number(response.headers.get('retry-after'))||0)*1000))
  }
 }
 return async (names,strict=false)=>{
  const rows=[]
  for(const name of names){
   const game=pick(name,await request(name),strict)
   if(game)rows.push(row(name,game))
  }
  return rows
 }
}
module.exports={client,pick,query,row}
