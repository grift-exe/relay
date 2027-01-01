// Gets one game through TorBox. When a link fails or stalls, it moves on to the next one by itself.
const {randomUUID}=require('node:crypto')
const {realFormat,STUB}=require('./recommend')
const MINUTE=60000,STALL=10*MINUTE,MISSING=3*MINUTE
const present=row=>!!row.download_present
const failed=row=>!present(row)&&/fail|missing|expired|error/i.test(row.download_state||'')
const queued=row=>/queue/i.test(row.download_state||'')
// 'stop' needs the user, 'wait' is TorBox or the network, 'next' is this link.
function verdict(error){
 const code=String(error.code||'')
 if(/MONTHLY|AUTH|TOKEN|PLAN|KEY/i.test(code)||[401,403].includes(error.status)&&!code)return 'stop'
 if(!error.status&&!code)return 'wait'
 if(/LIMIT|COOLDOWN/i.test(code)||error.status===429)return 'wait'
 return error.status>=500?'retry':'next'
}
// Hosts answer dead links with a small web page.
const deadFile=files=>!files.length||files.every(f=>/\.html?$/i.test(f.name)||f.size>0&&f.size<STUB)
function grabber({submit,rows,ready,save=()=>{},changed=()=>{},now=Date.now}){
 const grabs=[],dead=new Set()
 let busy=false
 const route=g=>g.routes[g.at]
 function next(g,reason){
 g.tried.push({host:route(g).host,reason})
 for(const item of g.items)if(item.id)dead.add(String(item.id))
 g.at++;g.items=[];g.wait=0;g.errors=0
 if(g.at<g.routes.length)begin(g)
 else{g.status='failed';g.error='No working link right now';changed(g)}
 }
 function begin(g){g.items=route(g).urls.map(url=>({url}));g.status='sending';g.error=''}
 async function step(g,list){
 if(!['sending','fetching','moving'].includes(g.status)||now()<(g.wait||0))return
 if(g.status!=='moving'){
 for(const item of g.items)if(!item.id){
 const known=list.find(r=>r.original_url===item.url&&!failed(r))
 try{
 item.id=String(known?.id??(await submit(item.url))?.webdownload_id??'')
 if(!item.id)throw Object.assign(Error('TorBox did not take the link'),{status:400})
 item.since=now();item.progress=-1;g.error='';g.errors=0
 }catch(e){
 if(!grabs.includes(g))return
 const what=verdict(e)
 if(what==='next'||what==='retry'&&++g.errors>=3)return next(g,e.message)
 if(what==='stop'){g.status='failed';g.error=e.message;return changed(g)}
 g.error=e.status?e.message:'No connection to TorBox. Trying again';g.wait=now()+(e.status===429||/LIMIT|COOLDOWN/i.test(e.code||'')?MINUTE:15000)
 return
 }
 if(!grabs.includes(g))return
 }
 g.status='fetching'
 let done=0
 for(const item of g.items){
 const row=list.find(r=>String(r.id)===item.id)
 if(!row){
 if(now()-item.since>MISSING)return next(g,'TorBox dropped it')
 continue
 }
 if(present(row)){
 item.files=(row.files||[]).map(f=>({id:String(f.id),name:f.short_name||String(f.name||'').split('/').pop(),size:f.size||0}))
 if(deadFile(item.files))return next(g,'The link leads to an empty file')
 // The listing promised a smaller version, but this is the full-size one.
 if(['fpkg','compressed'].includes(route(g).format)&&item.files.some(f=>realFormat(f.name)==='full'))return next(g,'It was the full-size version')
 item.progress=1;item.size=row.size;item.speed=0;done++;continue
 }
 if(failed(row))return next(g,row.error||'The link is dead')
 item.queued=queued(row);item.size=row.size||0;item.speed=row.download_speed||0;item.eta=row.eta||0
 if((row.progress||0)>item.progress||item.queued||item.speed>0){item.progress=Math.max(item.progress,row.progress||0);item.since=now()}
 else if(now()-item.since>STALL)return next(g,'The link stalled')
 }
 if(done<g.items.length)return
 g.status='moving'
 }
 try{
 const result=await ready(g)
 if(!grabs.includes(g))return
 g.error=''
 if(result)Object.assign(g,{status:'ready',install:result})
 else grabs.splice(grabs.indexOf(g),1)
 changed(g)
 }catch(e){g.error=e.message;g.wait=now()+30000}
 }
 async function tick(){
 if(busy||!grabs.some(g=>['sending','fetching','moving'].includes(g.status)))return
 busy=true
 try{
 let list
 try{list=await rows()}catch(e){
 for(const g of grabs)if(['sending','fetching'].includes(g.status))g.error=verdict(e)==='stop'?e.message:'No connection to TorBox. Trying again'
 return
 }
 for(const g of [...grabs])for(let at=-1;grabs.includes(g)&&g.at!==at;){
 // After a dead link, try the next one right away.
 at=g.at;await step(g,list)
 if(g.status!=='sending')break
 }
 }finally{busy=false;save()}
 }
 const find=id=>{const g=grabs.find(g=>g.id===id);if(!g)throw Error('That game is no longer in the list');return g}
 return {
 grabs,dead,tick,
 start({game,routes,full,auto}){
 if(!routes?.length)throw Error('No links to try')
 const active=grabs.find(g=>g.game.k===game.k&&g.status!=='failed')
 if(active){if(auto)active.auto=true;return active}
 const old=grabs.find(g=>g.game.k===game.k);if(old)grabs.splice(grabs.indexOf(old),1)
 const g={id:randomUUID(),game,routes,full:full||null,auto:!!auto,at:0,tried:[],errors:0,started:now()}
 begin(g);grabs.unshift(g);save();return g
 },
 retry(id){const g=find(id);if(g.status!=='failed')return g;g.at=g.at<g.routes.length?g.at:0;g.tried=[];g.wait=0;g.errors=0;begin(g);save();return g},
 drop(id){grabs.splice(grabs.indexOf(find(id)),1);save()},
 load(saved){for(const g of saved?.grabs||[]){g.wait=0;g.auto=false;for(const i of g.items)i.since=now();grabs.push(g)}for(const id of saved?.dead||[])dead.add(id)},
 dump:()=>({grabs,dead:[...dead].slice(-200)})
 }
}
module.exports={grabber,verdict,deadFile}
