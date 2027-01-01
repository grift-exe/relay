const discovery=(()=>{
 const day=86400000
 function key(g){
  return titleKey(g.title)
 }
 function titleKey(title){
  return String(title).normalize('NFD').replace(/\p{M}/gu,'').toLowerCase().replace(/^\[exfat\]\s*/,'')
   .replace(/\b(director.s cut|remake|remastered|enhanced edition|game of the year edition|goty edition|complete edition|definitive edition|ultimate edition|deluxe edition|gold edition|premium edition|special edition|digital deluxe|of thieves collection)\b/g,' ')
   .replace(/[^\p{L}\p{N}]/gu,'')
 }
 function quality(g){
  const votes=Number(g.rating?.votes)||0,score=Number(g.rating?.score)||0
  return (score*votes+4*400)/(votes+400)
 }
 function rank(a,b){return quality(b)-quality(a)||key(a).localeCompare(key(b))}
 function unique(list){
  const seen=new Set()
  return list.filter(g=>{const k=key(g);if(!k||seen.has(k))return false;seen.add(k);return true})
 }
 function build(list,editor,now=Date.now(),offset=0){
  const today=Math.floor(now/day)+offset
  const eligible=list.filter(g=>g.art&&g.cover&&Date.parse(g.release)<=now&&g.rating?.votes>=150&&g.rating.score>=4.2&&g.rating.score<=5&&!/\b(dlc|demo|trial|beta|soundtrack|add.on|season pass|upgrade|update)\b/i.test(g.title))
  const ranked=unique(eligible.sort(rank))
  const fresh=ranked.filter(g=>now-Date.parse(g.release)<120*day)
  const gems=ranked.filter(g=>g.rating.votes<2000&&g.rating.score>=4.5)
  const top=ranked.filter(g=>g.rating.votes>=500)
  const picks=[],used=new Set(),genres=new Map()
  function add(pool,label,step=1){
   for(let i=0;i<pool.length;i++){
    const g=pool[(today*step+i)%pool.length]
    const group=g.genre?.split(' / ')[0]
    if(used.has(key(g))||(group&&genres.get(group)>=2))continue
    const copy=editor.get(key(g))
    picks.push([g,copy?.[0]||g.title.replace(/^\[exfat\]\s*/i,''),copy?.[1]||[g.genre?.split(' / ')[0].replaceAll('_',' '),String(g.release).slice(0,4)].filter(Boolean).join(' · '),label])
    genres.set(group,(genres.get(group)||0)+1);used.add(key(g));return
   }
  }
  const newPool=fresh.slice(0,14)
  add(newPool,'NEW RELEASE',2)
  add(ranked.filter(g=>editor.has(key(g))),'EDITOR’S PICK')
  add(top.slice(0,30),'PLAYER FAVORITE',3)
  add(newPool,'NEW RELEASE',2)
  add(gems.slice(0,24),'HIDDEN GEM')
  for(let i=picks.length;i<5;i++)add(ranked.slice(0,60),'HIGHLY RATED',5)
  if(!picks.length&&!list.some(g=>g.rating?.votes)){
   for(const g of unique(list.filter(g=>g.art&&editor.has(key(g)))).slice(0,5))picks.push([g,...editor.get(key(g)),'EDITOR’S PICK'])
  }
  return {picks,fresh:fresh.sort((a,b)=>Date.parse(b.release)-Date.parse(a.release)||rank(a,b)),top,gems}
 }
 function forYou(list,library,recent){
  const weights=new Map(),known=new Set()
  function learn(g,weight){
   if(known.has(key(g)))return
   known.add(key(g))
   for(const genre of g.genre?.split(' / ')||[])weights.set(genre,(weights.get(genre)||0)+weight)
  }
  library.forEach(g=>learn(g,2))
  recent.forEach(g=>learn(g,1))
  if(!weights.size)return []
  const pool=[]
  for(const g of list){
   if(known.has(key(g))||!(g.cover||g.art)||/\b(dlc|demo|trial|beta|soundtrack|season pass|upgrade|update)\b/i.test(g.title))continue
   const score=(g.genre?.split(' / ')||[]).reduce((sum,t)=>sum+(weights.get(t)||0),0)
   if(score)pool.push({g,score})
  }
  return unique(pool.sort((a,b)=>b.score-a.score||rank(a.g,b.g)).map(x=>x.g))
 }
 return {build,rank,unique,key,titleKey,forYou}
})()
if(typeof module!=='undefined')module.exports=discovery

function collectionMatches(list,collections,findTitle){
 return collections.map(([title,description,names],id)=>{
  const items=names.map(name=>{
   const game=findTitle(list,name)
   return game?{...game,curatedName:name,available:true}:{curatedName:name,title:name,available:false}
  })
  const count=items.filter(item=>item.available).length
  return {title,description,id,items,count,complete:count>=6}
 })
}
discovery.collectionMatches=collectionMatches
if(typeof module!=='undefined')module.exports.collectionMatches=collectionMatches
