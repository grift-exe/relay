const $=s=>document.querySelector(s),main=$('main'),modal=$('dialog'),q=$('#search'),bootSplash=$('#bootSplash')
const esc=x=>String(x??'').replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;')
const img=(url,cls='')=>url?'<img loading="lazy" class="'+cls+'" src="'+esc(url)+'">':''
const btn=(name,action,i='')=>'<button data-a="'+action+'" data-i="'+esc(i)+'">'+esc(name)+'</button>'
const row=(title,buttons)=>'<div class="row"><span>'+esc(title)+'</span>'+buttons+'</div>'
// The same words as in README.md, on Relay PS5's page and, in short, in the PS5 app; tests.js checks that.
const NOTICE='The Relay project doesn\'t host, store or distribute any game files. Relay is a download manager: it shows game lists published by others, and its links lead to outside sites that are responsible for what they offer. Game names, covers and trademarks belong to their owners. Relay isn\'t connected to Sony or any game publisher. Only download what you have the right to use.'
const tabs=['Discover','Library','Homebrew','Deck','Sources','Downloads','TorBox']
let sources=JSON.parse(localStorage.sources||'[]'),saved=new Set(JSON.parse(localStorage.saved||'[]')),games=[],igdbRows=JSON.parse(localStorage.igdbRows||'[]'),igdbConnected=false,igdbProgress='',view='Discover',limit=36,selected,cloud=[],timer,feature=0
const cache=new Map(),errors=new Map()
function toast(t){const o=$("output");(modal.open?modal:document.body).append(o);o.hidden=false;o.textContent=t;clearTimeout(timer);timer=setTimeout(()=>o.hidden=true,6000)}
window.onunhandledrejection=e=>toast(e.reason.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,''))
function rebuild(){
 localStorage.sources=JSON.stringify(sources)
 const map=new Map()
 for(const s of sources)if(!s.off)for(const g of cache.get(s.id)||[]){
 const k=g.id||g.title.toLowerCase()
 if(!map.has(k))map.set(k,{...g,k,variants:[]})
 map.get(k).variants.push({...g,source:s.name})
 }
 for(const g of igdbRows){
 const k='igdb:'+String(g.titleId||g.title).toLowerCase()
 if(!map.has(k))map.set(k,{...g,k,metadataOnly:true,variants:[{...g,source:'IGDB'}]})
 }
 games=[...map.values()];games.forEach((g,i)=>g.i=i)
 byKey=new Map(games.map(g=>[g.k,g]));byLink=new Map()
 for(const g of games)for(const v of g.variants)for(const l of v.links||[])if(!byLink.has(l.url))byLink.set(l.url,g)
 if(view==='TorBox')drawCloud()
 if(!['Downloads','TorBox','Deck','Homebrew'].includes(view))render()
}
async function sync(s){
 errors.delete(s.id)
 try{const rows=await api('read',s.url);if(rows)cache.set(s.id,rows)}
 catch(e){errors.set(s.id,e.message)}
 rebuild()
}
async function init(){
 try{
 for(const c of await api('catalogs'))if(!sources.some(s=>s.id===c.slug))sources.push({name:c.name,id:c.slug,url:c.sourceUrl,builtin:true})
 }catch(e){toast(e.message)}
 rebuild()
 await Promise.all(sources.filter(s=>s.url&&!s.off).map(sync))
 // Show the last saved TorBox results before a fresh network check begins.
 buildReady();drawReady()
 refreshLibrary().then(()=>{if(readyGames.length&&!readyBusy){buildReady();drawReady()}})
 scanReady()
 await new Promise(resolve=>setTimeout(resolve,650))
 bootSplash.classList.add('leaving')
 setTimeout(()=>bootSplash.remove(),520)
}
let genre='',year='',downloaded=new Set(),byKey=new Map(),byLink=new Map()
// Games picked for TorBox items, kept so art survives a restart.
let cloudGames=JSON.parse(localStorage.cloudGames||'{}')
const brief=g=>g&&{k:g.k,title:g.title,cover:g.cover||g.art}
function gameFor({key,url,name}){
 const id=String(name||'').toUpperCase().match(/(?:PPSA|CUSA)\d{5}/)?.[0]
 const project=String(key||'').startsWith('gh:')&&homebrewRows.find(p=>'gh:'+p.repo===key)
 if(project)return {k:key,title:project.title,cover:project.art}
 return brief(byKey.get(key)||byLink.get(url)||byKey.get(id))
}
// Covers that fail to load fall back to the Relay tile.
document.addEventListener('error',e=>{if(e.target.matches?.('.thumb img'))e.target.replaceWith(document.createElement('i'))},true)
const showRecomps=false
let homebrewRows=[],homebrewLive=true,homebrewGroup='',homebrewBusy=false
async function loadHomebrew(force=false){
 if(homebrewBusy)return
 homebrewBusy=true
 try{
  if(showRecomps){
   const catalog=await api('recompCatalog')
   recompPorts=catalog.ports
   recompDiscovery=catalog.discovery
   if(view==='Homebrew')render()
  }
  const data=await api('homebrew',force)
  homebrewRows=data.rows.filter(port=>showRecomps||port.group!=='Recomps')
  homebrewLive=data.live
 }
 finally{homebrewBusy=false}
 if(view==='Homebrew')render()
}
let recompPorts=[],recompDiscovery=[],recompDetailOpen=false
const recompSelections=new Map()
function recompCover(port){
 const original=port.title.replace(/:? Recompiled$/i,'').toLowerCase()
 return igdbRows.find(game=>game.title?.trim().toLowerCase()===original)?.cover
}
function recompDetail(){
 const port=recompPorts.find(p=>p.repo===recompDetailOpen)
 const cover=recompCover(port)
 const rom=recompSelections.get(port.repo)
 return btn('← Recomps','brewGroup','Recomps')+
 '<article class="recompHero">'+(cover?'<img class="recompCover" alt="" src="'+esc(cover)+'">':'')+
 '<div><small>NINTENDO 64 · NATIVE PS5</small><h1>'+esc(port.title)+'</h1><p>PS5 port by '+esc(port.repo.split('/')[0])+'</p></div></article>'+
 '<div class="brews recompDetails"><section class="brew"><h2>Install port</h2><p>Download the prebuilt PS5 release. Once Relay extracts it, send the port from Downloads.</p>'+
 '<div class="brewEnd">'+btn('Get port','brewGet',port.repo)+btn('GitHub ↗','brewPage',port.repo)+'</div></section>'+
 '<section class="brew"><h2>Easy Setup</h2><small>BRING YOUR OWN ROM</small><p>'+esc(port.revision)+'. Choose a .z64, .n64 or .v64 file.</p>'+
 (rom?'<p role="status">'+esc(rom.name)+' · ROM verified</p>':'')+
 '<div class="brewEnd">'+btn(rom?'Choose another ROM':'Choose ROM','recompChoose',port.repo)+
 (rom?btn('Send ROM to PS5','recompSend',rom.id)+btn('Clear','recompClear',port.repo):'')+
 '</div><p>Send the ROM after the port, then open the game from the PS5 home screen to finish setup.</p></section></div>'
}
function homebrewPage(){
 const groups=[...new Set(homebrewRows.map(p=>p.group))]
 if(showRecomps&&!groups.includes('Recomps'))groups.push('Recomps')
 groups.sort()
 const fits=search(q.value)
 const catalog=homebrewGroup==='Recomps'?recompPorts:homebrewRows
 const list=catalog.filter(p=>(!homebrewGroup||p.group===homebrewGroup)&&fits(p.title,p.repo+' '+(p.about||''))>=0)
 const intro=homebrewGroup==='Recomps'?'<p>Native PS5 ports. Each game lists the original files you need.</p>':'<p>Popular PS5 homebrew from GitHub, picked by hand and sorted by stars.'+(homebrewLive?'':' Star counts are unavailable right now.')+'</p>'
 return intro+
 '<div class="libraryTabs">'+['',...groups].map(g=>'<button data-a="brewGroup" data-i="'+esc(g)+'" aria-pressed="'+(g===homebrewGroup)+'">'+esc(g||'All')+'</button>').join('')+'</div>'+
 '<div class="brews">'+list.map(p=>'<div class="brew"><div class="brewTop"><div class="thumb">'+((p.group==='Recomps'?recompCover(p):p.art)?'<img alt="" src="'+esc(p.group==='Recomps'?recompCover(p):p.art)+'">':'<i aria-hidden="true"></i>')+'</div><div><b class="gameName">'+esc(p.title)+'</b><small>'+(p.stars==null?'':'★ '+p.stars.toLocaleString()+' · ')+esc(p.group)+(p.archived?' · ARCHIVED':'')+'</small></div></div><p>'+esc(p.about||("Nintendo 64 · Bring your own "+p.revision+" ROM"))+'</p><div class="brewEnd">'+(p.group==='Recomps'?btn('View game','recompDetail',p.repo):btn('Get it','brewGet',p.repo))+btn('GitHub ↗','brewPage',p.repo)+'</div></div>').join('')+'</div>'+
 (homebrewGroup==='Recomps'?'<section><h2>Discovery catalog</h2><p>Ports and homebrew from the RecompStore research snapshot. Setup support varies by title.</p><ul class="recompDiscovery">'+recompDiscovery.filter(title=>title.toLowerCase().includes(words)).map(title=>'<li>'+esc(title)+'</li>').join('')+'</ul>'+btn('Browse RecompStore ↗','recompDirectory')+'</section>':list.length?'':homebrewRows.length?'<p>No matching projects.</p>':sweep)
}
// Square art, the game's name in display type, then the file and its state.
const gameHead=(game,name,cls='')=>'<div class="row gameRow"><div class="thumb">'+(game?.cover?'<img decoding="sync" alt="" src="'+esc(game.cover)+'">':'<i aria-hidden="true"></i>')+'</div><span><b class="gameName'+(game?'':' plain')+'">'+esc(game?.title||name)+'</b>'+(game&&name&&name!==game.title?'<small class="fileName">'+esc(name)+'</small>':'')
function updateBadges(){
 api('downloaded').then(keys=>{
 downloaded=new Set(keys)
 document.querySelectorAll('.card').forEach(card=>{
 const game=games[card.dataset.i]
 if(game)card.classList.toggle('local',downloaded.has(game.k))
 })
 })
}
function filters(count){
 const genres=[...new Set(games.flatMap(g=>g.genre?.split(' / ')||[]))].sort()
 const years=[...new Set(games.map(g=>String(g.release||'').slice(0,4)).filter(v=>/^\d{4}$/.test(v)))].sort().reverse()
 const select=(id,label,items,value)=>'<select aria-label="'+label+'" id="'+id+'"><option value="">'+label+'</option>'+items.map(t=>'<option '+(t===value?'selected':'')+'>'+esc(t)+'</option>').join('')+'</select>'
 return '<div class="filters">'+select('genre','All genres',genres,genre)+select('year','All years',years,year)+'<select id="sortMode" aria-label="Sort games">'+['Recommended','Newest releases','Most rated','Recently added','Title A–Z'].map(m=>'<option '+(sortMode===m?'selected':'')+'>'+m+'</option>').join('')+'</select>'+((genre||year||sortMode!=='Recommended')?btn('Clear filters','clearFilters'):'')+'<small>'+count.toLocaleString()+' TITLES</small></div>'
}
main.onchange=e=>{
 if(!['year','genre'].includes(e.target.id))return
 if(e.target.id==='year')year=e.target.value
 else genre=e.target.value
 limit=36;render();window.scrollTo(0,0)
}
let libraryMode='All',inventoryRun=0,scanning=false
let consoleTitles=new Map(),drives=[],consoleStatus='Checking PS5Upload'
async function refreshLibrary(){
 const run=++inventoryRun
 scanning=true
 const [data,keys]=await Promise.all([
 api('inventory',localStorage.addr||'').catch(()=>({titles:[],drives:[],reason:'Start PS5Upload to sync your console'})),
 api('downloaded')
 ])
 if(run!==inventoryRun)return
 scanning=false
 consoleTitles=new Map(data.titles.map(t=>[t.id.toUpperCase(),t]))
 drives=data.drives;consoleStatus=data.reason;downloaded=new Set(keys)
 if(view==='Library')render()
 else if(readyGames.length)drawReady()
}
function consoleEntry(g){return consoleTitles.get(String(g.id||'').toUpperCase())}
function inLibrary(g){
 const savedHere=saved.has(g.k),onPC=downloaded.has(g.k),ps=consoleEntry(g)
 return libraryMode==='Saved'?savedHere:libraryMode==='PS5'?ps:libraryMode==='On PC'?onPC:savedHere||onPC||ps
}
let pcReview=null,reviewRun=0,storageFilter='all',doctorReport=null
async function reviewStorage(){
 const run=++reviewRun
 pcReview=null
 if(view==='Library'&&libraryMode==='PC storage')render()
 const data=await api('storageReview').catch(()=>({error:true}))
 if(run!==reviewRun)return
 pcReview=data
 if(view==='Library'&&libraryMode==='PC storage')render()
}
function storagePage(){
 if(!pcReview)return '<p>Measuring Relay downloads…</p>'
 const refresh=btn('Rescan','rescanPC')
 if(pcReview.error)return '<p>Could not read downloads.</p>'+refresh
 const {rows,skipped}=pcReview
 const total=rows.reduce((sum,r)=>sum+r.bytes,0)
 const counts=new Map()
 for(const r of rows)if(r.gameKey)counts.set(r.gameKey,(counts.get(r.gameKey)||0)+1)
 const entry=r=>consoleTitles.get(String(r.gameKey||'').toUpperCase())
 const filters=[
 ['all','All files',()=>true],
 ['live','Live PS5 match',r=>!scanning&&r.idle&&r.complete&&entry(r)?.cached===false],
 ['extracted','Extracted',r=>r.extracted>0],
 ['incomplete','Incomplete',r=>!r.complete],
 ['busy','In use',r=>!r.idle],
 ['unmatched','No live PS5 match',r=>r.complete&&r.idle&&!scanning&&entry(r)?.cached!==false],
 ['multiple','Multiple downloads',r=>counts.get(r.gameKey)>1]
 ]
 const fits=search(q.value)
 const matches=rows.filter(r=>fits(byKey.get(r.gameKey)?.title||entry(r)?.title||r.name,[r.name,r.gameKey,entry(r)?.title].join(' '))>=0)
 const shown=matches.filter(filters.find(([id])=>id===storageFilter)[2])
 const subtotal=shown.reduce((sum,r)=>sum+r.bytes,0)
 const tabs=filters.map(([id,label,test])=>'<button data-a="storageFilter" data-i="'+id+'" aria-pressed="'+(storageFilter===id)+'">'+label+' · '+matches.filter(test).length+'</button>').join('')
 return '<div class="sync"><div><small>TRACKED ON PC · LARGEST FIRST</small><h2>'+size(total)+'</h2></div>'+refresh+'</div>'+
 '<div class="diskFilters" role="group" aria-label="Filter downloads">'+tabs+'</div>'+
 '<p class="diskSummary" aria-live="polite">'+shown.length+' download '+(shown.length===1?'set':'sets')+' · '+size(subtotal)+'</p>'+
 (storageFilter==='live'?'<p>'+(scanning?'Checking the console…':!Array.from(consoleTitles.values()).some(t=>!t.cached)?'No live PS5 titles. Refresh the console to check again.':'Completed, idle downloads with a matching PS5 title ID. Check versions, updates and DLC before deleting files.')+'</p>':'')+
 (skipped?'<p>Could not measure '+skipped+' download sets.</p>':'')+
 (shown.map(r=>{
 const game=byKey.get(r.gameKey),ps=entry(r)
 const notes=[game?.id||ps?.id,ps&&titleLabel(ps),counts.get(r.gameKey)>1?'Multiple downloads · check contents':'',r.parts>1?r.parts+' parts':'',r.extracted?size(r.extracted)+' extracted':''].filter(Boolean)
 return gameHead(brief(game),r.name)+'<small>'+esc(notes.join(' · '))+'</small></span><b class="diskSize">'+size(r.bytes)+'</b>'+btn('Reveal','show',r.id)+(r.idle?btn('Delete from PC','erase',r.id):'<small>In use</small>')+'</div>'
 }).join('')||'<p>'+(rows.length?'No matching downloads.':'No tracked downloads on this PC.')+'</p>')
}
function releasePage(){
 const groups=new Map(),known=new Set()
 function add(title,id,game,ps){
 const key=title.trim().toLowerCase().replace(/[™®]/g,'').replace(/\s+/g,' ')
 if(!key||!id||known.has(id))return
 known.add(id)
 if(!groups.has(key))groups.set(key,[])
 groups.get(key).push({title,id,game,ps})
 }
 for(const g of games)if(!g.metadataOnly&&g.id&&inLibrary(g))add(g.title,g.id.toUpperCase(),g,consoleEntry(g))
 for(const t of consoleTitles.values())add(t.title||t.id,t.id.toUpperCase(),null,t)
 const fits=search(q.value)
 const matches=[...groups.values()].filter(list=>list.length>1&&list.some(r=>fits(r.title,r.id)>=0))
 return '<p>Same title, different release IDs. Saves and DLC may differ between releases.</p>'+
 (matches.map(list=>'<h2>'+esc(list[0].title)+'</h2>'+list.map(({id,game,ps})=>{
 const tags=[ps&&titleLabel(ps),game&&downloaded.has(game.k)&&'On PC',game&&saved.has(game.k)&&'Saved'].filter(Boolean)
 return row(id,'<small>'+esc(tags.join(' · '))+'</small>'+(game?btn('Details','detail',game.i):''))
 }).join('')).join('')||'<p>No matching titles with multiple releases.</p>')
}
function runnerPanel(content){
 return '<div class="runnerPanel"><div>'+content+'</div></div>'
}
function emptyQueue(message){
 return '<div class="emptyQueue"><p>'+esc(message)+'</p></div>'
}
function libraryHeader(){
 const storage=drives.map(d=>'<div><b>'+esc(d.name)+'</b><progress max="'+Number(d.total)+'" value="'+Number(d.total-d.free)+'"></progress><small>'+size(d.free)+' free of '+size(d.total)+'</small></div>').join('')
 return runnerPanel('<h1>Library</h1><div class="sync"><div><small>PS5UPLOAD · '+consoleTitles.size+' TITLES</small><p>'+esc(consoleStatus)+'</p></div>'+btn(scanning?'Checking…':'Refresh console','syncConsole')+'</div>')+
 (storage?'<div class="storage">'+storage+'</div>':'<p class="noStorage">Live storage unavailable</p>')+
 '<div class="libraryTabs">'+['All','Saved','PS5','On PC','Multiple releases','PC storage'].map(t=>'<button data-a="scope" data-i="'+t+'" aria-pressed="'+(libraryMode===t)+'">'+t+'</button>').join('')+'</div>'
}
function unmatched(){
 if(!['All','PS5'].includes(libraryMode)||genre||year)return []
 const known=new Set(games.map(g=>String(g.id||'').toUpperCase())),fits=search(q.value)
 return [...consoleTitles.values()].filter(t=>!known.has(t.id.toUpperCase())&&fits(t.title,t.id)>=0)
}
async function versionNote(g){
 const area=$('#versionNote')
 if(!area||!consoleEntry(g)||consoleEntry(g).cached)return
 const current=await api('installedVersion',localStorage.addr||'',g.id).catch(()=>null)
 if(!current||!area.isConnected)return
 const newer=newerUpdate(current,g.variants)
 area.textContent=titleLabel(consoleEntry(g))+' · Registered version '+current+(newer?' · Catalog update '+newer:'')
}
function go(v){if(v==='Deck')loadDeck();if(v==='Library'){refreshLibrary();if(libraryMode==='PC storage')reviewStorage()}genre='';year='';view=v;q.value='';limit=36;window.scrollTo(0,0);render();if(v==='TorBox')loadCloud();if(v==='Homebrew')loadHomebrew();dockTick()}
function openOnboarding(){
 const first=!localStorage.relaySetupComplete
 // Shown once, however it is closed. Connections can open it again.
 localStorage.relaySetupComplete='1'
 popup('<div class="onboard" id="onboard"><div class="onboardHero"><div class="onboardBrand"><img src="relay.png" alt=""><small>RELAY / FIRST RUN</small></div><small class="onboardIndex">SETUP · 01—03</small><h2>MAKE IT<br>YOURS.</h2><p>Connect your console. Choose how you download. You can change everything later.</p><div class="onboardTrack"><i></i></div></div><div class="onboardBody"><div class="onboardStep"><span>01</span><div><b>PS5 CONNECTION</b><p>Jailbreak your PS5, then add its IP address in Connections. It’s under Settings, Network, Connection Status on the PS5.</p></div><button data-onboard="connections">Set up</button></div><div class="onboardStep"><span>02</span><div><b>DOWNLOADS</b><p>TorBox is optional here: it adds cloud downloads and cached links. Relay PS5 needs it to download by itself.</p><small>Relay may earn TorBox subscription time if you use this referral link.</small></div>'+btn('Get TorBox ↗','torReferral')+'</div><details class="onboardOptional"><summary><span>03</span><b>OPTIONAL EXTRAS</b><small>IGDB · RELAY PS5</small></summary><p>IGDB adds artwork and descriptions. Relay PS5 lets your jailbroken console download games by itself.</p><button data-onboard="prospero">Set up Relay PS5</button></details><div class="onboardReady"><small>RELAY STATUS</small><p id="onboardCheck">Checking your setup…</p></div><footer><button data-onboard="done">'+(first?'Skip for now':'Close')+'</button><button class="onboardFinish" data-onboard="finish">Finish setup <span>→</span></button></footer></div></div>')
 const label=$('#onboardCheck')
 modal.querySelectorAll('[data-onboard]').forEach(button=>button.onclick=()=>{const action=button.dataset.onboard;if(action==='connections'){modal.close();$('#settings').click()}else if(action==='prospero'){modal.close();installProspero()}else modal.close()})
 Promise.all([api('engine').then(x=>'PS5 engine online · '+x.version).catch(()=>'PS5 engine unavailable'),api('connection').then(x=>x.connected?'TorBox connected':'TorBox optional')]).then(rows=>{if(label?.isConnected)label.textContent=rows.join(' · ')})
}
// Someone with a console or TorBox already connected is not on their first run.
if(!localStorage.relaySetupComplete)setTimeout(async()=>{
 if(localStorage.addr||(await api('connection').catch(()=>null))?.connected)localStorage.relaySetupComplete='1'
 else if(!localStorage.relaySetupComplete&&!modal.open)openOnboarding()
},900)
// Links on their way to TorBox. Each shows at once and leaves when TorBox lists it.
let grabs=[],grabDead=new Set(),grabShape=''
const grabbed=c=>grabs.some(g=>g.ids.includes(String(c.id)))
// Relay checks the package before the install window can open. The button says so meanwhile.
const checkingGrabs=new Set(),checkLabel='Checking package'
async function loadGrabs(){
 const data=await api('grabs')
 grabs=data.grabs;grabDead=new Set(data.dead)
 for(const g of grabs)for(const id of g.ids)if(!cloudGames[id]&&g.game.k)cloudGames[id]=g.game
 const shape=JSON.stringify(data)
 if(shape===grabShape)return
 const settled=grabs.map(g=>g.id+g.status).join()!==loadGrabs.last
 loadGrabs.last=grabs.map(g=>g.id+g.status).join()
 grabShape=shape
 if(settled&&view==='TorBox')loadCloud()
 drawCloud()
}
function grabText(g){
 const link=g.count>1?'Link '+(g.at+1)+' of '+g.count:'',pct=Math.floor(100*g.progress)
 if(g.status==='failed')return g.error+(g.tried.length?' · Tried '+g.tried.length+(g.tried.length===1?' link':' links'):'')
 if(g.status==='ready')return '✓ Ready to install'
 if(g.error)return g.error
 if(g.status==='moving')return 'Moving to this PC'
 if(g.status==='sending')return ['Finding a working link',link].filter(Boolean).join(' · ')
 return [g.queued?'Waiting for a free TorBox slot':pct?'TorBox is fetching it · '+pct+'%':'TorBox is starting',g.speed>0?size(g.speed)+'/s':'',g.tried.length?link:''].filter(Boolean).join(' · ')
}
const readyBtn=id=>checkingGrabs.has(id)?'<button data-a="grabInstall" data-i="'+esc(id)+'" class="checking" disabled>'+checkLabel+'</button>':btn('Install on PS5','grabInstall',id)
function grabRow(g){
 const failed=g.status==='failed',pct=Math.floor(100*g.progress)
 return gameHead(g.game,g.host||'')+'<small'+(failed?' class="problem"':'')+' role="status">'+esc(grabText(g))+'</small>'+(failed||g.status==='ready'?'':g.status==='fetching'&&pct?bar(pct):sweep)+'</span>'+
 (g.status==='ready'?readyBtn(g.id):'')+
 (failed?btn('Try again','grabAgain',g.id)+(g.hasFull?btn('Full-size version','grabFull',g.id):''):'')+
 '<button data-a="grabDrop" data-i="'+esc(g.id)+'" title="Clear from this list" aria-label="Clear '+esc(g.game.title)+' from list">×</button></div>'
}
let cloudWaiting=new Set(),outgoing=[],cloudState='',cloudBusy=false,cloudNext=0,torConnected=false
const cloudReady=c=>!!c.download_present
const cloudFailed=c=>!cloudReady(c)&&/fail|missing|expired|error/i.test(c.download_state||'')
async function loadCloud(){
 if(cloudBusy)return
 cloudBusy=true
 try{
 const connection=await api('connection')
 torConnected=!!connection.connected
 if(!torConnected){cloud=[];cloudState='';drawCloud();return}
 const rows=await api('cloud')
 cloud=(Array.isArray(rows)?rows:[]).sort((a,b)=>(Date.parse(b.created_at)||0)-(Date.parse(a.created_at)||0))
 for(const c of cloud)if(cloudReady(c)&&cloudWaiting.has(c.id)&&!grabbed(c))toast((cloudGame(c)?.title||c.name)+' is ready on TorBox')
 cloudWaiting=new Set(cloud.filter(c=>!cloudReady(c)&&!cloudFailed(c)).map(c=>c.id))
 cloudState='loaded'
 const known=Object.entries(cloudGames).filter(([id])=>cloud.some(c=>String(c.id)===id)||outgoing.some(o=>String(o.id)===id))
 cloudGames=Object.fromEntries(known);localStorage.cloudGames=JSON.stringify(cloudGames)
 outgoing=outgoing.filter(o=>!cloud.some(c=>String(c.id)===String(o.id)))
 }catch(e){cloudState=e.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')}
 finally{cloudBusy=false;cloudNext=Date.now()+5000;drawCloud()}
}
async function deliver(o){
 o.status='sending';o.error='';drawCloud()
 try{o.id=(await o.run())?.webdownload_id;o.status='accepted'
 if(o.id&&o.game){cloudGames[o.id]=o.game;localStorage.cloudGames=JSON.stringify(cloudGames)}}
 catch(e){o.status='failed';o.error=e.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')}
 drawCloud()
}
async function toCloud(items){
 const batch=items.map(item=>({key:crypto.randomUUID(),status:'waiting',...item}))
 outgoing=[...batch,...outgoing]
 go('TorBox')
 for(const o of batch)if(outgoing.includes(o)){await deliver(o);if(o.status==='accepted')loadCloud()}
}
const linkName=url=>{try{const u=new URL(url);return decodeURIComponent(u.pathname.split('/').filter(Boolean).pop()||u.hostname)}catch{return url}}
const sweep='<div class="sweep" role="progressbar" aria-label="Working"><i></i></div>'
const cloudGame=c=>cloudGames[c.id]||gameFor({url:c.original_url,name:c.name})
function cloudRow(c){
 const ready=cloudReady(c),failed=cloudFailed(c),files=c.files||[]
 const pct=Math.max(0,Math.min(100,Math.floor(100*(c.progress||0))))
 const state=c.download_state||'Starting',parts=[ready?'✓ Ready to download':state[0].toUpperCase()+state.slice(1)]
 if(c.size>0)parts.push(size(c.size))
 if(!ready&&!failed){
 if(pct)parts.push(pct+'%')
 if(c.download_speed>0)parts.push(size(c.download_speed)+'/s')
 if(c.eta>0)parts.push(duration(c.eta)+' left')
 }
 if(c.error&&!ready)parts.push(c.error)
 // Numbered pieces of one package have to be downloaded and installed together.
 const whole=f=>/\.pkg$/i.test(f.short_name||f.name)&&!(files.length>1&&/_\d+\.pkg$/i.test(f.short_name||f.name))
 const pull=f=>whole(f)?btn('Install on PS5','stream',c.id+','+f.id):
 /\.(?:zip|7z|rar)$/i.test(f.short_name||f.name)&&!/[.]part\d+\.rar$/i.test(f.short_name||f.name)?btn('Install on PS5','archiveInstall',c.id+','+f.id):btn('Download to PC','pull',c.id+','+f.id)
 return gameHead(cloudGame(c),c.name||'Web download')+'<small'+(failed?' class="problem"':'')+'>'+esc(parts.join(' · '))+'</small>'+
 (ready||failed?'':pct?bar(pct):sweep)+'</span>'+(ready&&files.length===1?pull(files[0]):'')+'</div>'+
 (ready&&files.length>1?files.map(f=>'<div class="row cloudFile"><span>'+esc(f.short_name||f.name)+'<small>'+size(f.size||0)+'</small></span>'+pull(f)+'</div>').join(''):'')
}
function outgoingRow(o){
 const text={waiting:'Waiting to send',sending:'Sending to TorBox…',accepted:'Accepted · Waiting for TorBox to start',failed:'Could not send · '+o.error}[o.status]
 return gameHead(o.game,o.name)+'<small'+(o.status==='failed'?' class="problem"':'')+' role="status">'+esc(text)+'</small>'+(o.status==='failed'?'':sweep)+'</span>'+
 (o.status==='failed'?btn('Try again','resubmit',o.key):'')+
 (['failed','accepted'].includes(o.status)?'<button data-a="dropCloud" data-i="'+esc(o.key)+'" title="Clear from this list" aria-label="Clear '+esc(o.game?.title||o.name)+' from list">×</button>':'')+'</div>'
}
function drawCloud(){
 const area=$('#cloudList')
 if(!area)return
 const problem=cloudState&&cloudState!=='loaded'
 const html=(problem?'<p class="problem">'+esc(cloudState)+'</p>':'')+grabs.map(grabRow).join('')+outgoing.map(outgoingRow).join('')+cloud.filter(c=>!grabbed(c)&&!grabDead.has(String(c.id))).map(cloudRow).join('')+
 (cloudState?(grabs.length||outgoing.length||cloud.length||problem?'':emptyQueue('Nothing on TorBox yet.')):'<p>Checking TorBox…</p>'+sweep)
 // Leave unchanged rows alone so the loading bars keep moving.
 if(area.dataset.last!==html){area.innerHTML=html;area.dataset.last=html}
}
const spotlights=[
 ['Returnal','Returnal','Every crash brings Selene back to the same forest. The paths change. The things hunting her remember.'],
 ['Horizon Forbidden West','Horizon Forbidden West','Follow Aloy beyond the mountains, from the ruins of Las Vegas to the submerged streets of San Francisco.'],
 ['Astro Bot','Astro Bot','Turn a controller into a spaceship and track down a scattered crew across dozens of tiny worlds.'],
 ['Alan Wake 2','Alan Wake 2','A detective in Bright Falls. A writer trapped in the Dark Place. Switch between their stories to find the way out.'],
 ['Gran Turismo 7','Gran Turismo 7','Start with a used car and a handful of credits. Build a garage worth taking to the Nürburgring.']
]
const collections=[
 ['Lost worlds','Forgotten ruins, distant valleys and the stories buried there.',['Uncharted Legacy','Horizon Forbidden West','Kena Bridge of Spirits','Tomb Raider I-III Remastered','Indiana Jones and the Great Circle','Prince of Persia The Lost Crown','Shadow of the Colossus','The Last Guardian']],
 ['Two controllers','Good company, shared snacks and one more round.',['It Takes Two','Split Fiction','Overcooked All You Can Eat','Sackboy A Big Adventure','LEGO Star Wars The Skywalker Saga','LEGO Horizon Adventures','Cuphead','Unravel Two','Moving Out 2']],
 ['Neon nights','Rain on concrete and trouble under fluorescent lights.',['Cyberpunk 2077','Ghostrunner','Stray','The Ascent','Observer System Redux','Neon White','Cloudpunk','Ruiner']],
 ['Slow Sundays','Quiet journeys, small rituals and room to breathe.',['Unpacking','PowerWash Simulator','Lake','Dordogne','Season A Letter to the Future','Venba','A Short Hike','Spiritfarer']],
 ['Boss rush','Learn the patterns. Make the last hit count.',['Elden Ring','Demon Souls','Lies of P','Wo Long Fallen Dynasty','Black Myth Wukong','Nioh 2 Remastered','Sekiro Shadows Die Twice','Lords of the Fallen']],
 ['The case files','Missing people, strange evidence and unreliable witnesses.',['Disco Elysium The Final Cut','Sherlock Holmes Chapter One','Judgment','Lost Judgment','The Forgotten City','Master Detective Archives RAIN CODE Plus','Return of the Obra Dinn','AI The Somnium Files']],
 ['Off planet','From one small spaceship to an entire solar system.',['Outer Wilds','No Mans Sky','Starfield','The Callisto Protocol','The Outer Worlds','Mass Effect Legendary Edition','Observation','Deliver Us The Moon']],
 ['Drawn by hand','Adventures that feel like moving through an illustration.',['Hollow Knight Voidheart Edition','Cuphead','GRIS','Neva','Cris Tales','The Artful Escape','Spiritfarer','Trek to Yomi']],
 ['Think twice','Puzzles that change how you see the room.',['VIEWFINDER','The Talos Principle 2','Cocoon','Blue Prince','Superliminal','The Pedestrian','The Witness','Portal Companion Collection']],
 ['Fight night','Settle a rivalry in three rounds.',['Tekken 8','Street Fighter 6','Mortal Kombat 1','Guilty Gear Strive','Dragon Ball Fighter Z','The King of Fighters XV','Granblue Fantasy Versus Rising','Under Night In Birth II']],
 ['Samurai cinema','Sword fights, standoffs and sweeping landscapes.',['Ghost of Tsushima Directors Cut','Rise of the Ronin','Trek to Yomi','Like a Dragon Ishin','Sekiro Shadows Die Twice','Nioh Remastered The Complete Edition','Onimusha Warlords','Assassins Creed Shadows']],
 ['Big stories','Long journeys with a cast worth remembering.',['Final Fantasy VII Rebirth','Persona 5 Royal','Baldurs Gate 3','Metaphor ReFantazio','The Witcher 3','Yakuza Like a Dragon','Tales of Arise','Octopath Traveler 2','Dragon Quest XI S','Like a Dragon Infinite Wealth']],
 ['After dark','Small towns, deep space and the things between.',['Silent Hill 2','Alan Wake 2','Dead Space','Resident Evil 4','Control Ultimate Edition','Silent Hill f','Signalis','The Evil Within 2']],
 ['One more run','Every defeat is a fresh start.',['Hades','Balatro','Returnal','Dead Cells','Sifu','Hades 2','Rogue Legacy 2','Enter the Gungeon']],
 ['Open roads','From loose gravel to neon city streets.',['Need for Speed Unbound','Gran Turismo 7','Wreckfest','DIRT 5','WRC 10','Pacific Drive','The Crew Motorfest','Art of Rally']]
]
let sortMode='Recommended',collectionPage=0,shuffle=0,collectionPages=1
let collection=-1,paused=matchMedia('(prefers-reduced-motion: reduce)').matches
function findTitle(list,name){
 const wanted=discovery.titleKey(name)
 const match=g=>discovery.titleKey(g.title)===wanted||g.aliases?.some(a=>discovery.titleKey(a)===wanted)
 return list.find(g=>match(g)&&g.art&&g.cover)||list.find(g=>match(g)&&(g.art||g.cover))
}
function featured(picks){
 const index=feature%picks.length
 const [game,title,copy,label]=picks[index]
 return '<article class="spotlight'+(title.length>42?' longTitle':title.length>22?' mediumTitle':'')+'">'+img(game.art||game.cover)+
 '<div><small>▰ &nbsp; '+esc(label)+' &nbsp; / &nbsp; '+String(index+1).padStart(2,'0')+(game.rating?' &nbsp; · &nbsp; ★ '+esc(game.rating.score)+' / 5 &nbsp; · &nbsp; '+Number(game.rating.votes).toLocaleString()+' RATINGS':'')+'</small>'+
 '<h1>'+esc(title)+'</h1><p>'+esc(copy)+'</p>'+btn('View game ↗','detail',game.i)+btn(saved.has(game.k)?'✓ Saved':'+ Library','save',game.i)+'</div></article>'+
 (picks.length>1?'<div class="reel">'+picks.map(([g,t],i)=>'<button data-a="feature" data-i="'+i+'" aria-pressed="'+(i===index)+'">'+img(g.cover||g.art)+'<span>'+esc(t)+'</span></button>').join('')+btn('↻ Mix','mix')+btn(paused?'Play':'Pause','play')+'</div>':'')
}
let picks=[],feedDay=0
setInterval(()=>{
 if(view==='Discover'&&$('#featured')&&!modal.open&&!document.hidden&&window.scrollY<80&&feedDay!==Math.floor(Date.now()/86400000)){
 shuffle=0;feature=0;render()
 }
},60000)
let allSets=[]
function collectionPanel(){
 const active=allSets.find(c=>c.id===collection)
 if(!active)return ''
 return '<div id="curated"><div class="collectionRule"><span>'+active.title+'</span><span>'+active.items.filter(g=>g.available).length+' / '+active.items.length+' IN CATALOG</span>'+btn('Close ×','collection',active.id)+'</div>'+curatedCards(active.items)+'</div>'
}
function collectionShelf(){
 collectionPages=Math.max(1,Math.ceil(allSets.length/3))
 collectionPage%=collectionPages
 const sets=allSets.slice(collectionPage*3,collectionPage*3+3)
 if(!sets.some(c=>c.id===collection))collection=-1
 const arrow=(name,label,step)=>btn(name,'setpage',step).replace('<button','<button aria-label="'+label+'"')
 const jump=collectionPages>1?'<select id="collectionJump" aria-label="Jump to collection"><option value="">Jump to…</option>'+allSets.map((c,i)=>'<option value="'+i+'">'+esc(c.title)+'</option>').join('')+'</select>':''
 let html='<div class="shelf"><h2>'+(sets.length?'Collections':'Browse')+'</h2><div>'+jump+(collectionPages>1?arrow('←','Previous collections',-1)+'<small>'+(collectionPage+1)+' / '+collectionPages+'</small>'+arrow('→','Next collections',1):'')+btn('Browse all ↓','browse')+'</div></div>'
 if(sets.length)html+='<div class="collections">'+sets.map(c=>{const game=c.items.find(g=>g.available&&(g.art||g.cover||g.shots?.[0]));return '<button data-a="collection" data-i="'+c.id+'" aria-expanded="'+(collection===c.id)+'">'+img(game?.art||game?.cover||game?.shots?.[0])+'<small>'+String(c.items.length).padStart(2,'0')+' GAMES</small><b>'+c.title+'</b><span>'+c.description+'</span></button>'}).join('')+'</div>'+collectionPanel()
 return html
}
const headerBottom=()=>$('header').getBoundingClientRect().bottom
// Opens or closes a collection without redrawing the page. Scrolls only when the first
// row of games is off screen, and never far enough to push the arrows under the header.
function toggleCollection(id){
 collection=collection===id?-1:id
 $('#curated')?.remove()
 const shelf=$('#collectionShelf')
 shelf.insertAdjacentHTML('beforeend',collectionPanel())
 for(const tile of shelf.querySelectorAll('.collections button'))tile.setAttribute('aria-expanded',+tile.dataset.i===collection)
 updateBadges()
 const first=$('#curated .curatedGrid>*')
 if(!first){
  $('.collections [data-i="'+id+'"]').focus({preventScroll:true})
  return keepShelf()
 }
 const hidden=first.getBoundingClientRect().bottom+20-innerHeight
 const room=shelf.getBoundingClientRect().top-headerBottom()
 const distance=Math.min(hidden,room)
 if(distance>0)window.scrollBy({top:distance,behavior:matchMedia('(prefers-reduced-motion: reduce)').matches?'instant':'smooth'})
}
// The arrow row sticks while a long collection scrolls, so return to its tiles when it changes.
function keepShelf(){
 const above=$('#collectionShelf').getBoundingClientRect().top-headerBottom()
 if(above<0)window.scrollBy({top:above,behavior:'instant'})
}
document.addEventListener('change',e=>{
 if(e.target.id!=='collectionJump'||e.target.value==='')return
 const n=Number(e.target.value)
 collectionPage=Math.floor(n/3);collection=-1
 $('#collectionShelf').innerHTML=collectionShelf()
 toggleCollection(allSets[n].id)
 $('#collectionJump').focus({preventScroll:true})
})
function turnCollections(step){
 collection=-1
 collectionPage=(collectionPage+step+collectionPages)%collectionPages
 $('#collectionShelf').innerHTML=collectionShelf()
 $('#collectionShelf [data-a=setpage][data-i="'+step+'"]')?.focus({preventScroll:true})
 keepShelf()
}
let viewed=JSON.parse(localStorage.relayViewed||'[]')
function discover(list,metadata=[]){
 feedDay=Math.floor(Date.now()/86400000)
 const editor=new Map(spotlights.flatMap(([name,title,copy])=>{const game=findTitle(list,name);return game?[[discovery.key(game),[title,copy]]]:[]}))
 const feed=discovery.build(list,editor,Date.now(),shuffle)
 picks=feed.picks
 allSets=discovery.collectionMatches([...list,...metadata],collections,findTitle).filter(c=>c.items.some(g=>g.available))
 const {top,fresh,gems}=feed
 const recent=discovery.unique(list.filter(g=>g.date).sort((a,b)=>String(b.date).localeCompare(String(a.date))))
 let html=picks.length?'<div id="featured">'+featured(picks)+'</div>':''
 html+='<div id="readyShelf">'+readyShelf()+'</div><div id="collectionShelf">'+collectionShelf()+'</div>'
 const shown=new Set(picks.map(([g])=>discovery.key(g)))
 function shelf(title,hint,pool,mode){
 const row=pool.filter(g=>!shown.has(discovery.key(g))).slice(0,6)
 if(!row.length)return
 row.forEach(g=>shown.add(discovery.key(g)))
 html+='<h2>'+title+' <small>'+hint+'</small></h2>'+cards(row,mode)
 }
 const history=viewed.map(k=>byKey.get(k)).filter(Boolean)
 if(history.length){
 const latest=discovery.unique(history).slice(0,6)
 html+='<div class="shelf recentShelf"><h2>Recently viewed</h2>'+btn('Clear history','clearViewed')+'</div>'+cards(latest)
 latest.forEach(g=>shown.add(discovery.key(g)))
 }
 const library=list.filter(g=>saved.has(g.k)||downloaded.has(g.k)||consoleEntry(g))
 shelf('For you','BASED ON YOUR GENRES',discovery.forYou(list,library,history),'personal')
 shelf('New &amp; acclaimed','LAST 120 DAYS · 4.2+ / 5',fresh,'score')
 shelf('Hidden gems','4.5+ · UNDER 2,000 RATINGS',gems,'score')
 shelf('Top rated','PSN · 500+ VOTES',top,'score')
 shelf('Recently added','CATALOG',recent,'recent')
 return html+'<h2 id="browse">All games</h2>'
}
function changeFeature(index){
 const area=$('#featured')
 if(!area||!picks.length)return
 feature=index%picks.length
 area.innerHTML=featured(picks)
}
function syncReel(){
 document.body.classList.toggle('reelPaused',paused||document.hidden||window.scrollY>=80)
}
window.addEventListener('scroll',syncReel,{passive:true})
document.addEventListener('visibilitychange',syncReel)
syncReel()
main.addEventListener('animationend',event=>{
 if(event.animationName==='reelFill'&&event.target.matches('.reel [aria-pressed=true]')){
  changeFeature(feature+1)
 }
})
function caption(g,mode){
 if(view==='Library'&&g.id)return [g.id,consoleEntry(g)?titleLabel(consoleEntry(g)):'',downloaded.has(g.k)?'PC':''].filter(Boolean).join(' · ')
 if(consoleEntry(g))return consoleEntry(g).cached?'PS5 · CACHED':consoleEntry(g).recognition==='failed'?'PS5 · LAST INSTALL FAILED':'PS5 · TITLE DETECTED'
 const year=String(g.release||'').slice(0,4)
 return [mode==='score'?'★ '+g.rating.score:g.genre?.split(' / ')[0],year].filter(Boolean).join(' · ')||g.id||g.variants[0].source
}
function curatedCards(items){
 return '<section class="curatedGrid">'+items.map(g=>g.available?
 '<button class="card" data-a="detail" data-i="'+g.i+'"><div>'+img(g.cover||g.art)+'</div><b>'+esc(g.curatedName)+'</b><small>'+esc(g.genre?.split(' / ')[0]||g.variants?.[0]?.source||'IN CATALOG')+'</small></button>':
 '<article class="curatedMissing"><div class="missingMark">＋</div><b>'+esc(g.curatedName)+'</b><small>WAITING FOR SOURCE</small></article>'
 ).join('')+'</section>'
}
function cards(list,mode){return '<section>'+list.map(g=>'<button class="card" data-a="detail" data-i="'+g.i+'"><div>'+img(g.cover||g.art)+'</div><b>'+esc(g.title)+'</b><small>'+esc(caption(g,mode))+'</small></button>').join('')+'</section>'}
function render(){
 $('nav').innerHTML=tabs.map(t=>btn(t==='Downloads'?'Transfers':t,'go',t)).join('')
 $('nav [data-i="'+view+'"]')?.classList.add('on')
 if(view==='Game')return gamePage()
 q.placeholder=view==='Tools'?'Search tools':'Search games'
 if(view==='Tools'){$('nav [data-i="Deck"]').classList.add('on');return renderTools()}
 if(view==='Deck')return renderDeck()
 if(view==='Ready'){main.innerHTML=readyPage();return}
 let html='<h1>'+view+'</h1>'
 if(view==='Library'&&['Multiple releases','PC storage'].includes(libraryMode)){
 main.innerHTML=libraryHeader()+(libraryMode==='PC storage'?storagePage():releasePage())
 return
 }
 if(view==='Homebrew'&&recompPorts.some(p=>p.repo===recompDetailOpen)){main.innerHTML=recompDetail();return}
 if(view==='Homebrew')html+=homebrewPage()
 else if(view==='Sources'){
 html+='<p>Import a JSON file for this session or subscribe to a catalog URL.</p><p class="sourceNotice">Relay doesn\'t host any games. Its links lead to outside sites, and game names and covers belong to their owners.</p><input id=url placeholder="https://…/catalog.json">'+btn('Subscribe','subscribe')+btn('Open JSON','local')
 sources.forEach((s,i)=>html+=row(s.name+'   /   '+(errors.get(s.id)||(cache.get(s.id)?.length??(s.off?'Off':'Loading…'))),btn(s.off?'Enable':'Disable','toggle',i)+(s.url?btn('Refresh','refresh',i):'')+(s.builtin?'':btn('Remove','remove',i))))
 html+=row('Optional IGDB enrichment · '+igdbRows.length+' titles · summaries, artwork and platforms',btn(igdbProgress||'Sync collections','igdbSync').replace('<button',igdbProgress?'<button disabled':'<button')+btn(igdbConnected?'Connected':'Set up','igdbConfig'))
 }else if(view==='Downloads'){
 html='<div class="tcHeader"><h1>Transfer Center</h1>'+btn('Run in background','background')+'<button data-a="addLinks" data-i="" aria-controls="tcLinks" aria-expanded="false">+ Add links</button></div><div class="tcLinks" id="tcLinks" hidden><textarea id=url aria-label="Download links" rows="3" placeholder="Paste direct links, one per line. Include all archive parts together."></textarea>'+btn('Download','direct')+'</div><div id=jobs></div>'
 }else if(view==="TorBox"){
 html+=torConnected?'<input id=url placeholder="Paste a web download URL">'+btn('Add to TorBox','submit')+btn('Refresh','cloud')+'<div id="cloudList"></div>':'<section class="connection"><p>TorBox is optional. Connect an API key to send links there. Direct downloads, your library and PS5 connections work without TorBox.</p>'+btn('Open Connections','torboxConfig')+'</section>'
 }else{
 const extra=view==='Library'?unmatched():[]
 if(view==='Library')html=libraryHeader()
 const metadata=games.filter(g=>g.metadataOnly)
 const fits=search(q.value),fit=new Map()
 const list=games.filter(g=>!g.metadataOnly&&(!genre||g.genre?.split(' / ').includes(genre))&&(!year||String(g.release).startsWith(year))&&(view!=='Library'||inLibrary(g))&&fit.set(g,fits(g.title,g.id)).get(g)>=0)
 if(view==='Discover'&&!q.value&&!genre&&!year&&list.length){
 html=discover(list,metadata)
 }
 const order={'Recommended':(a,b)=>fit.get(a)-fit.get(b)||discovery.rank(a,b),'Newest releases':(a,b)=>(Date.parse(b.release)||0)-(Date.parse(a.release)||0),'Most rated':(a,b)=>(b.rating?.votes||0)-(a.rating?.votes||0),'Recently added':(a,b)=>(Date.parse(b.date)||0)-(Date.parse(a.date)||0),'Title A–Z':(a,b)=>a.title.localeCompare(b.title)}
 list.sort(order[sortMode])
 const uniqueList=view==='Library'?list:discovery.unique(list)
 html+=filters(uniqueList.length+extra.length)+cards(uniqueList.slice(0,limit))+(uniqueList.length>limit?btn('Show more','more'):'')
 if(extra.length)html+='<h2>Outside the catalog</h2>'+extra.map(t=>row(t.title||t.id,'<small>'+esc(t.id)+' · '+(t.cached?'CACHED':'TITLE DETECTED')+'</small>')).join('')
 if(!uniqueList.length&&!extra.length)html+='<p>'+(q.value||genre||year?'No matching games.':view==='Library'?'No titles in this view.':'Waiting for catalogs. Check Sources for status.')+'</p>'
 }
 main.innerHTML=html
 const sorter=$('#sortMode')
 if(sorter)sorter.onchange=()=>{sortMode=sorter.value;limit=36;render();$('.filters')?.scrollIntoView({block:'start'})}
 if(['Library','Discover'].includes(view))updateBadges()
 if(view==='Downloads')jobs()
 if(view==='TorBox')drawCloud()
}
function popup(html){document.body.append($("output"));modal.innerHTML=btn('×','close')+html;modal.showModal()}
// A separate dialog lets a finished transfer ask for confirmation while
// another Relay panel is open.
const promptDialog=document.createElement('dialog'),promptQueue=[]
promptDialog.id='installPrompt'
promptDialog.setAttribute('aria-labelledby','promptTitle')
document.body.append(promptDialog)
let currentPrompt=null
// The PS5's own paths mean nothing to most people.
const driveName=p=>/^\/(data|user)\b/.test(p)?'PS5':/usb/i.test(p)?'USB drive':/^\/mnt\/ext/.test(p)?'Added drive':p||'PS5'
const roundGb=n=>(n/1e9).toFixed(n<1e10?1:0)+' GB'
function installOptions({installOptions:o}){
 const ways=[
  !o.localOnly&&{id:o.prosperoReady?5:2,name:'Straight to PS5',off:o.psLow,
   text:o.waits?'Waits its turn, then your PS5 downloads it. Keep Relay open until it starts.':o.prosperoReady?'Fastest. Your PS5 downloads it, and nothing is saved on this PC.':'Nothing is saved on this PC. If it is interrupted, it starts over. Start Relay PS5 for a more reliable install.'},
  {id:4,name:'Through this PC',off:o.pcLow||o.psLow,
   text:o.archive?'Downloads and unpacks here, then installs. It picks up where it left off if interrupted.':'Downloads here, then installs. It picks up where it left off if interrupted.'},
  {id:3,name:'Save to this PC',off:o.pcLow,text:'Just the download. Install it whenever you like.'}
 ].filter(Boolean)
 const why=w=>w.id!==3&&o.psLow?'Not enough space on your PS5.':'Not enough space on this PC.'
 const game=brief(games.find(g=>g.k===o.gameKey)),title=game?.title||o.name
 return '<div class="installHead">'+'<div class="thumb">'+(game?.cover?'<img decoding="sync" alt="" src="'+esc(game.cover)+'">':'<i aria-hidden="true"></i>')+'</div>'+'<div><h2 id="promptTitle">'+esc(title)+'</h2><p>'+esc([o.size,o.gameKey&&/^(PPSA|CUSA)/.test(o.gameKey)?o.gameKey:''].filter(Boolean).join(' / '))+'</p></div></div>'+
 o.notes.map(n=>'<p class="installNote">'+esc(n)+'</p>').join('')+
 '<fieldset class="ways"><legend>How to install</legend>'+ways.map(w=>'<label class="way"><input type="radio" name="way" value="'+w.id+'"'+(w.id===o.pick?' checked':'')+(w.off?' disabled':'')+'><span><b>'+w.name+'</b><small>'+(w.off?why(w):w.text)+'</small></span></label>').join('')+'</fieldset>'+
 '<label id="keepRow"><input type="checkbox" id="keepLocal" checked> Keep the download on this PC afterwards</label>'+
 '<dl class="installSpace">'+[...o.drives.map(d=>[driveName(d.name),d.free]),['This PC',o.pcFree]].map(([n,f])=>'<div><dt>'+esc(n)+'</dt><dd>'+roundGb(f)+' free</dd></div>').join('')+'</dl>'+
 '<div class="promptActions"><button data-choice="0">Cancel</button><button id="installConfirm" class="primary" data-choice="0">Install on PS5</button></div>'
}
function updateInstallChoice(){
 const id=Number(promptDialog.querySelector('[name=way]:checked')?.value||0)
 const confirm=promptDialog.querySelector('#installConfirm')
 confirm.disabled=!id
 confirm.dataset.choice=String(id)
 confirm.textContent=id?currentPrompt.options.buttons[id]:'Not enough space'
 promptDialog.querySelector('#keepRow').hidden=id!==4
}
function showNextPrompt(){
 if(currentPrompt||!promptQueue.length)return
 currentPrompt=promptQueue.shift()
 const {options:o}=currentPrompt
 promptDialog.className=[o.type==='warning'?'promptWarning':'',o.installOptions?'installing':''].join(' ').trim()
 promptDialog.innerHTML=o.installOptions?installOptions(o):'<div class="promptLabel"><i aria-hidden="true"></i> PS5 TRANSFER</div><h2 id="promptTitle">'+esc(o.message)+'</h2>'+
 '<div class="promptDetails">'+String(o.detail||'').split('\n\n').filter(Boolean).map(p=>'<p>'+esc(p)+'</p>').join('')+'</div>'+
 '<div class="promptActions">'+o.buttons.map((label,i)=>'<button type="button" data-choice="'+i+'" class="'+(i===o.buttons.length-1?'primary':'')+'">'+esc(label)+'</button>').join('')+'</div>'
 if(o.installOptions){
  promptDialog.querySelectorAll('[name=way]').forEach(x=>x.onchange=updateInstallChoice)
  updateInstallChoice()
 }
 promptDialog.showModal()
 promptDialog.querySelector('[data-choice="'+(o.defaultId??0)+'"]')?.focus()
}
function replyPrompt(choice){
 if(!currentPrompt)return
 const {id}=currentPrompt
 currentPrompt=null;promptDialog.close()
 api('promptReply',id,choice,promptDialog.querySelector('#keepLocal')?.checked===false).catch(()=>toast('Could not respond to the install confirmation.'))
 showNextPrompt()
}
promptDialog.addEventListener('click',e=>{
 const b=e.target.closest('[data-choice]')
 if(b)replyPrompt(Number(b.dataset.choice))
})
promptDialog.addEventListener('cancel',e=>{e.preventDefault();replyPrompt(0)})
window.promptEvents?.(p=>{promptQueue.push(p);showNextPrompt()})
window.browserDownloads?.(async extractId=>{
 go('Downloads')
 if(!extractId)return
 const job=(await api('list')).find(j=>j.id===extractId&&j.step==='extract')
 if(job?.needsPassword&&!modal.open)askPassword(extractId)
 else if(job)await unpackFromQueue(extractId)
})
function downloadOptions(variants){
 const entries=variants.flatMap((v,i)=>bundles(v.links).map(({title,items,valid,host},n)=>{
 const single=items.length===1
 const label=single?v.links[items[0].index].name||title:title
 const cut=label.lastIndexOf(' - ')
 const release=cut>0?label.slice(0,cut):label
 const name=cut>0?label.slice(cut+3):host
 return {i,n,items,valid,single,release,name,source:v.source,search:[v.source,label,host].join(' ').toLowerCase()}
 }))
 const sources=[...new Set(entries.map(e=>e.source))]
 const panel=$('#options')
 panel.innerHTML='<summary>All download options <small id="resultCount" aria-live="polite"></small></summary>'+
 '<div class="optionTools"><input type="search" aria-label="Filter download options" placeholder="Search release, host or source">'+
 '<select aria-label="Download source"><option value="">All sources</option>'+sources.map((s,i)=>'<option value="'+i+'">'+esc(s)+'</option>').join('')+'</select></div><div id="releaseList"></div>'
 const query=panel.querySelector('input'),source=panel.querySelector('select')
 function draw(){
 const words=query.value.trim().toLowerCase().split(/\s+/)
 const groups=new Map()
 let count=0
 for(const e of entries){
 if(source.value!==''&&sources[source.value]!==e.source||!words.every(w=>e.search.includes(w)))continue
 if(!groups.has(e.release))groups.set(e.release,[])
 groups.get(e.release).push(e);count++
 }
 $('#resultCount').textContent=count+' OF '+entries.length+' OPTIONS'
 $('#releaseList').innerHTML=[...groups].map(([title,list])=>'<div class="release"><h3>'+esc(title)+'</h3>'+list.map(downloadRow).join('')+'</div>').join('')||'<p>No matching downloads. Try another host or source.</p>'
 }
 query.oninput=source.onchange=draw
 draw()
}
function downloadRow({i,n,items,valid,single,name,source}){
 const id=i+','+n
 const controls=item=>['Open','Direct','TorBox'].map(a=>btn(a==='Open'?'Open ↗':a,a,i+','+item.index)).join('')
 const parts=single?'':'<button class="partToggle" data-a="parts" data-i="'+id+'" aria-expanded="false" aria-controls="parts-'+i+'-'+n+'">'+items.length+' parts</button>'
 const actions=single?controls(items[0]):valid?btn('Direct all','batch',id)+btn('TorBox all','cloudBatch',id):'<small>CHECK MISSING OR DUPLICATE PARTS</small>'
 return '<div class="downloadRow"><div><b>'+esc(name)+'</b><small>'+esc(source)+'</small></div>'+parts+'<div class="linkActions">'+actions+'</div></div>'+
 (single?'':'<div class="partList" id="parts-'+i+'-'+n+'" hidden>'+items.map(item=>'<div class="downloadRow">Part '+item.num+'<div class="linkActions">'+controls(item)+'</div></div>').join('')+'</div>')
}
let suggestion,profileRequest=0
// Games whose own package TorBox already holds. They stream to the console with one click.
let readyGames=[],readyBusy=false,readyDone=0,readyNote='',readyLimit=36,readyProfile=null
try{readyDone=JSON.parse(localStorage.ready||'{}').time||0}catch{}
function drawReady(){
 const area=$('#readyShelf');if(area)area.innerHTML=readyShelf()
 if(view==='Ready')render()
}
function buildReady(){
 let rows=[];try{rows=JSON.parse(localStorage.ready||'{}').rows||[]}catch{}
 const files=new Map(rows.map(([url,name,size])=>[url,[{name,size}]])),fw=localStorage.fw
 const profile={...(readyProfile||{}),fw:readyProfile?.fw||fw}
 const found=profile.fw&&rows.length?games.filter(g=>!g.metadataOnly).map(g=>{const choice=ready(g,files,profile);return choice&&{g,choice}}).filter(Boolean):[]
 // One entry for each title, best rated first.
 const byGame=new Map(found.map(r=>[r.g,r]))
 readyGames=discovery.unique(found.map(r=>r.g).sort((a,b)=>Number(!!consoleEntry(b))-Number(!!consoleEntry(a))||discovery.rank(a,b))).sort(discovery.rank).map(g=>byGame.get(g))
}
async function scanReady(force){
 if(readyBusy||!games.length)return
 buildReady()
 readyBusy=true;readyNote='Checking TorBox…';drawReady()
 try{
 const info=await api('profile',localStorage.addr||'')
 readyProfile=info
 if(info.fw)localStorage.fw=info.fw
 buildReady();drawReady()
 if(!info.connected){readyGames=[];readyNote='Connect TorBox in Connections to see packages already held there';return}
 if(!force&&Date.now()-readyDone<6*3600000){buildReady();return}
 if(!localStorage.fw){readyNote='Turn on your PS5 once so Relay can read its firmware';return}
 const links=[...new Set(games.flatMap(packageLinks).map(l=>l.url))]
 let rows=[]
 try{rows=JSON.parse(localStorage.ready||'{}').rows||[]}catch{}
 for(let n=0;n<links.length;n+=300){
 readyNote='Checking TorBox · '+Math.floor(100*n/links.length)+'%';drawReady()
 const batch=links.slice(n,n+300),checked=new Set(batch),held=await api('held',batch)
 rows=rows.filter(([url])=>!checked.has(url))
 for(const h of held)if(h.files.length===1&&/\.pkg$/i.test(h.files[0].name))rows.push([h.url,h.files[0].name,h.files[0].size])
 localStorage.ready=JSON.stringify({time:readyDone,rows})
 buildReady();drawReady()
 }
 readyDone=Date.now();localStorage.ready=JSON.stringify({time:readyDone,rows});readyNote=''
 buildReady()
 }catch(e){readyNote=e.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')}
 finally{readyBusy=false;drawReady()}
}
const readyCard=({g,choice})=>'<div class="instant"><button class="card" data-a="detail" data-i="'+g.i+'"><div>'+img(g.cover||g.art)+'</div><b>'+esc(g.title)+'</b><small>'+esc([g.rating?.score?'★ '+g.rating.score:'',size(choice.size)].filter(Boolean).join(' · '))+'</small></button>'+
 (consoleEntry(g)?'<small class="onConsole">'+esc(titleLabel(consoleEntry(g)))+'</small>':btn('Install','installNow',esc(g.k)))+'</div>'
const readyGrid=list=>'<section class="instantGrid">'+list.map(readyCard).join('')+'</section>'
function readyShelf(){
 const fresh=readyGames.filter(r=>!consoleEntry(r.g)).slice(0,6)
 if(!fresh.length&&!readyNote)return ''
 const status=readyBusy?readyNote:readyGames.length?'TORBOX · PS5':readyNote
 return '<div class="shelf readyHead"><h2>Ready to install <small>'+esc(status)+'</small></h2>'+(readyGames.length?btn('See all '+readyGames.length+' →','go','Ready'):'')+'</div>'+readyGrid(fresh)
}
function readyPage(){
 const fits=search(q.value),wanted=readyGames.filter(r=>fits(r.g.title,r.g.id)>=0),used=new Set()
 const group=(title,hint,list)=>{const rows=list.filter(r=>!used.has(r)).slice(0,6);rows.forEach(r=>used.add(r));return rows.length>2?'<h2>'+title+' <small>'+hint+'</small></h2>'+readyGrid(rows):''}
 const recent=wanted.filter(r=>Date.now()-Date.parse(r.g.release)<240*86400000&&Date.parse(r.g.release)<Date.now()).sort((a,b)=>Date.parse(b.g.release)-Date.parse(a.g.release))
 return runnerPanel('<h1>Ready to install</h1><p>Send a finished game to your PS5. Relay picks the best way to install, and you can change it.</p>'+
 btn(readyBusy?esc(readyNote):'Check again','scanReady').replace('<button',readyBusy?'<button disabled':'<button')+(readyNote&&!readyBusy?'<p class="problem">'+esc(readyNote)+'</p>':''))+
 (q.value?'':group('Top picks','HIGHEST RATED ON PSN',wanted.filter(r=>r.g.rating))+group('New releases','LAST 8 MONTHS',recent)+group('Quick installs','UNDER 10 GB',wanted.filter(r=>r.choice.size<10*2**30)))+
 '<h2>'+(q.value?'Matches':'All of them')+' <small>'+wanted.length+' GAMES</small></h2>'+readyGrid(wanted.slice(0,readyLimit))+(wanted.length>readyLimit?btn('Show more','moreReady'):'')
}
const packRoutes=list=>list?.map(c=>({host:c.host,title:c.title,format:c.format,size:c.size,held:c.held,urls:c.items.map(i=>i.url)}))
// Checks the links once more, then fetches and asks to install without another click.
async function installNow(k){
 const g=byKey.get(k);if(!g)return
 const [info,held]=await Promise.all([api('profile',localStorage.addr||''),api('held',packageLinks(g).map(l=>l.url))])
 const choice=ready(g,new Map(held.map(h=>[h.url,h.files])),{...info,fw:info.fw||localStorage.fw})
 if(!choice){detail(g);return toast('That package is no longer ready. Here are the other options.')}
 await api('grab',{game:brief(g),routes:packRoutes(choice.routes.filter(r=>r.direct)),auto:true});await loadGrabs();dockTick()
 toast('Getting '+g.title+' ready')
}
async function installGrab(g){
 const {web,file,name}=g.install
 const sent=await (g.install.archive?api('grabArchive',g.id,localStorage.addr||'',false):api('stream',web,file,name,g.game.k,localStorage.addr||''))
 if(!sent)return false
 if(sent==='queued')toast('Added to the install queue')
 await api('grabDrop',g.id);await loadGrabs();return true
}
let suggestedTwin=null
async function suggest(){
 const request=++profileRequest
 const panel=$('#suggestion')
 suggestion=null
 const info=await api('profile',localStorage.addr||'')
 if(request!==profileRequest||!panel.isConnected)return
 // Ask TorBox which of these links it already holds, since those can't break.
 if(info.connected)info.held=await api('held',selected.variants.flatMap(v=>v.links||[]).map(l=>l.url)).catch(()=>[])
 if(request!==profileRequest||!panel.isConnected)return
 suggestion=recommend(selected.variants,{...info,gameId:selected.id})
 suggestedTwin=null
 const others=info.connected&&info.fw&&!suggestion?.direct?twins(selected,games):[]
 if(others.length){
 info.held=[].concat(...await Promise.all(others.map(g=>api('held',g.variants.flatMap(v=>v.links||[]).map(l=>l.url)).catch(()=>[]))))
 if(request!==profileRequest||!panel.isConnected)return
 // Each release is judged by its own files.
 suggestedTwin=streaming(selected,others,info)
 }
 const twin=suggestedTwin,region=twin&&(twin.choice.region||twin.game.variants.flatMap(v=>v.links||[]).map(l=>String(l.name).match(/^(USA|EUR|JPN|ASIA|KOR)\b/)?.[1]).find(Boolean))
 const choice=suggestion,kind={fpkg:'FPKG · installs directly',compressed:'Compressed'}
 const payloadNames=info.payloads?.names||[],payloadLabel=name=>({ 'shadowmountplus.elf':'ShadowMount+','kstuff.elf':'kstuff','pldmgr.elf':'Payload Manager','elfldr.elf':'ELF Loader' }[String(name).toLowerCase()]||String(name).replace(/\.elf$/i,'').replaceAll('_',' '))
 const profile='<section class="compatProfile"><div class="compatProfileTop"><small>PS5 PROFILE</small><b>'+(info.fw?'FW '+esc(info.fw):esc(info.reason||'Firmware unavailable'))+'</b></div><small class="compatPayloadLabel">ACTIVE PAYLOADS'+(info.payloads?.state==='live'?' · '+payloadNames.length:info.payloads?.state==='partial'?' · INCOMPLETE':' · STATUS UNAVAILABLE')+'</small>'+
 (info.payloads?.state==='unavailable'?'<p class="compatQuiet">PS5Upload can’t read the live payload list.</p>':payloadNames.length?'<div class="payloadChips">'+payloadNames.map(name=>'<span>'+esc(payloadLabel(name))+'</span>').join('')+'</div>':'<p class="compatQuiet">No active payloads detected.</p>')+'</section>'
 const formatName=choice?({fpkg:'FPKG',compressed:'Compressed',image:'Disk image',full:'Full-size release'}[choice.format]||'Package'):''
 const fitText=choice?.fit?.reasons?.join(' · ')||''
 const fitLabel=choice?.fit.status==='supported'?'CHECKS PASSED':choice?.fit.status==='blocked'?'BLOCKED':'NEEDS CHECK'
 const fitClass=choice?.fit.status==='supported'?'fitGood':choice?.fit.status==='blocked'?'fitBlocked':'fitUnknown'
 const autoSafe=choice&&choice.fit.status!=='blocked'&&!(choice.direct&&choice.held&&choice.fit.status!=='supported')
 panel.innerHTML=profile+(twin?'<div class="compatAlternate"><small>ALTERNATE RELEASE · '+esc([twin.game.id,region].filter(Boolean).join(' · '))+'</small><p>'+esc(twin.game.title)+' can stream directly. Saves and DLC stay separate for each release.</p>'+btn('Stream to PS5 · '+size(twin.choice.size),'streamTwin')+'</div>':'')+
 (choice?'<section class="compatPick"><div class="compatPickHead"><div class="compatPickTitle"><small>RECOMMENDED PACKAGE</small><h3>'+esc(formatName)+'</h3></div><span class="compatFit '+fitClass+'">'+fitLabel+'</span></div><div class="compatFacts">'+(choice.direct?'<span>Direct install</span>':'')+(choice.held?'<span>Ready on TorBox</span>':'')+(choice.size?'<span>'+size(choice.size)+'</span>':'')+(choice.requirement?'<span>FW '+esc(choice.requirement)+'+</span>':'<span>FW requirement unknown</span>')+(choice.items.length>1?'<span>'+choice.items.length+' parts</span>':'')+'</div><p class="compatWhy">'+esc(fitText||'Package format requirements are unknown')+'</p>'+(choice.fit.status==='blocked'?'<p class="compatBlocked">Relay won’t start this install until the compatibility issue is resolved.</p>':'')+'</section>':'<section class="compatPick"><small>NO VERIFIED PICK</small><p class="compatQuiet">'+esc(info.fw?(info.connected?'Review the available sources.':'Connect TorBox or review sources.'):'Connect to PS5Upload and check the console profile.')+'</p></section>')+
 (autoSafe?btn(choice.direct&&choice.held?'Install on PS5 · '+size(choice.size):'Get game'+(choice.full?' · Smaller version':''),'recommended'):'')+
 (choice?.full&&choice.fit.status!=='blocked'?btn('Full-size version','fullSize'):'')+
 btn(choice?'Other options':'Choose manually','options')+btn('Recheck','recheck')
}
let originPage,slide=0
function detail(g){
 if(g.k){
 viewed=[g.k,...viewed.filter(k=>k!==g.k)].slice(0,24)
 try{localStorage.relayViewed=JSON.stringify(viewed)}catch{}
 }
 originPage={view,scroll:window.scrollY,query:q.value,limit}
 selected=g;slide=0;view='Game'
 render();window.scrollTo(0,0)
}
function back(){
 if(view!=='Game')return
 view=originPage.view;q.value=originPage.query;limit=originPage.limit
 render();window.scrollTo(0,originPage.scroll)
}
// Keep summaries separate from the catalog's release-specific text.
const summaries=new Map(JSON.parse(localStorage.relaySummaries||'[]'))
const aboutRequests=new Map()
// Parse in inert template content. Only escaped text reaches the visible page.
function listingText(input){
 let text=String(input||'').replace(/\r\n?/g,'\n').trim()
 const markup=/<\/?(?:p|br|div|span|strong|b|a|em|i|u|ul|ol|li|h[1-6]|table|hr|img|script|style|blockquote|pre|font|section|article|code)\b/i
 if(!markup.test(text)&&!/&(?:#\d+|#x[\da-f]+|[a-z]+);/i.test(text))return text
 const template=document.createElement('template')
 if(!markup.test(text)){
 template.innerHTML=text.replaceAll('<','&lt;')
 text=template.content.textContent
 if(!markup.test(text))return text.replaceAll('\u00a0',' ').trim()
 }
 template.innerHTML=text
 const root=template.content
 root.querySelectorAll('script,style,noscript,iframe,object,svg,template').forEach(el=>el.remove())
 root.querySelectorAll('br,hr').forEach(el=>el.replaceWith('\n'))
 root.querySelectorAll('li').forEach(el=>el.prepend('• '))
 root.querySelectorAll('td,th').forEach(el=>el.append(' '))
 root.querySelectorAll('p,div,li,h1,h2,h3,h4,h5,h6,tr,section,article,blockquote,pre').forEach(el=>{
 el.before('\n')
 el.after(el.localName==='p'?'\n\n':'\n')
 })
 return root.textContent.replaceAll('\u00a0',' ').replace(/[ \t]*\n[ \t]*/g,'\n').replace(/\n{3,}/g,'\n\n').replace(/\n\n• /g,'\n• ').trim()
}
function dumpBody(text){
 return '<p>'+text.split('\n').map(line=>{
 const match=line.match(/^(\s*pass(?:word|code)?\s*[:=]\s*)(\S(?:.*?\S)?)\s*$/i)
 if(!match)return esc(line)
 return esc(match[1])+'<code>'+esc(match[2])+'</code> '+btn('Copy password','copyPassword')
 }).join('\n')+'</p>'
}
function dumpNotes(g){
 if(g.metadataOnly)return ''
 const entries=new Map(),intro=new Map()
 for(const v of g.variants){
 const text=listingText(v.description)
 if(!text||text===listingText(v.summary))continue
 const blocks=text.split(/(?=^[ \t]*Variant[ \t]*:)/im).map(t=>t.trim()).filter(Boolean)
 for(const block of blocks){
 const target=blocks.length>1&&!/^Variant[ \t]*:/i.test(block)?intro:entries
 if(!target.has(block))target.set(block,new Set())
 target.get(block).add(v.source||'Catalog')
 }
 }
 if(!entries.size)return ''
 const label=sources=>esc([...sources].join(' · '))
 const heading=entries.size+(entries.size===1?' variant':' variants')
 const general=[...intro].map(([text,sources])=>'<div class="dumpBody"><small>'+label(sources)+'</small>'+dumpBody(text)+'</div>').join('')
 const variants=[...entries].map(([text,sources])=>{
 const title=text.match(/^Variant[ \t]*:[ \t]*(.+)/i)?.[1]?.trim()
 const credit=text.match(/^Contributor[ \t]*:[ \t]*(.+)/im)?.[1]?.trim()
 return '<details class="dumpVariant"><summary>'+ (title?esc(title):label(sources))+
 (credit?'<small>'+esc(credit)+'</small>':'')+'</summary><div class="dumpBody">'+
 (title?'<small>'+label(sources)+'</small>':'')+dumpBody(title?text.split('\n').slice(1).join('\n'):text)+'</div></details>'
 }).join('')
 return '<details class="dump"><summary>Dump details <small>'+heading+'</small></summary>'+general+variants+'</details>'
}
async function showAbout(g){
 const area=$('#gameAbout')
 if(!area)return
 const name=g.title.replace(/^\[exfat\]\s*/i,'').trim()
 const key=name.toLowerCase()
 const native=g.metadataOnly?g.description:g.variants.find(v=>v.summary)?.summary
 const cached=igdbRows.find(r=>r.title.trim().toLowerCase()===key&&r.description)
 const draw=(text,credit)=>{area.innerHTML='<h2>About'+(credit?'<small>'+esc(credit)+'</small>':'')+'</h2><p>'+esc(listingText(text))+'</p>'}
 if(native)return draw(native,g.metadataOnly?'IGDB':'')
 const savedSummary=cached?.description||summaries.get(key)
 if(savedSummary)return draw(savedSummary,'IGDB')
 draw('Looking up the game summary…')
 let message='No matching game summary found.',action=''
 try{
 if(!igdbConnected)igdbConnected=(await api('igdbStatus')).connected
 if(!igdbConnected){
 message='No description is included in this catalog.'
 }else{
 if(!aboutRequests.has(key)){
 const request=api('gameSummary',name).then(text=>{
 if(text){
 summaries.set(key,text)
 if(summaries.size>250)summaries.delete(summaries.keys().next().value)
 try{localStorage.relaySummaries=JSON.stringify([...summaries])}catch{}
 }
 return text
 }).finally(()=>aboutRequests.delete(key))
 aboutRequests.set(key,request)
 }
 const text=await aboutRequests.get(key)
 if(text)return draw(text,'IGDB')
 }
 }catch{
 message='Couldn’t load the game summary.'
 action=btn('Try again','retryAbout')
 }
 draw(message)
 area.insertAdjacentHTML('beforeend',action+(g.metadataOnly?'':btn('PlayStation Store ↗','store')))
}
function gamePage(){
 selected=games.find(g=>g.k===selected.k)||selected
 const g=selected
 const pick=field=>g.variants.find(v=>v[field])?.[field]
 const rating=pick('rating')
 const gallery=[...new Set([pick('art')||pick('cover'),...g.variants.flatMap(v=>v.shots||[])].filter(Boolean))].slice(0,11)
 slide=slide%Math.max(1,gallery.length)
 const facts=g.metadataOnly?[['Platforms',(g.platforms||[]).join(' · ')],['Release',pick('release')],['Genre',pick('genre')]]:[['Release',pick('release')],['Genre',pick('genre')],['PSN rating',rating?.score!=null?rating.score+' / 5 · '+Number(rating.votes||0).toLocaleString()+' votes':''],['Age',pick('age')?pick('age')+'+':''],['Title ID',g.id]]
 const factRows=facts.filter(([,value])=>value).map(([label,value])=>'<div><dt>'+esc(label)+'</dt><dd>'+esc(value)+'</dd></div>').join('')
 const info=g.metadataOnly?'<p class="metadataNote">Game data and artwork from IGDB. This metadata listing has no downloads.</p>'+btn('View on PlayStation Store ↗','store'):'<section id="suggestion">Checking PS5Upload…</section>'
 main.innerHTML='<div class="gamepage">'+btn('←  '+(originPage.query?'Search results':originPage.view),'back')+
 '<h1>'+esc(g.title)+'</h1><div class="spread"><div class="gallery">'+
 (gallery.length?'<div class="stage">'+img(gallery[slide])+'</div>':'')+
 (gallery.length>1?'<div class="strip">'+gallery.map((url,i)=>'<button aria-label="Image '+(i+1)+'" aria-pressed="'+(i===slide)+'" data-a="slide" data-i="'+i+'">'+img(url)+'</button>').join('')+'</div>':'')+
 '<div id="gameAbout" aria-live="polite"></div>'+dumpNotes(g)+'</div>'+
 '<aside aria-label="'+(g.metadataOnly?'Game details':'PS5 install options')+'"><small>'+(g.metadataOnly?'GAME METADATA · IGDB':'▰ &nbsp; PLAYSTATION 5')+'</small><dl class="gameFacts">'+factRows+'</dl>'+
 (g.metadataOnly?info:(consoleEntry(g)?'<small id="versionNote">'+titleLabel(consoleEntry(g))+' · Version unavailable'+'</small>':'')+info)+btn(saved.has(g.k)?'✓ In library':'+ Add to library','save',g.i)+'</aside></div>'+
 (g.metadataOnly?'':'<details id="options"></details>')+'</div>'
 showAbout(g)
 if(!g.metadataOnly){downloadOptions(g.variants);versionNote(g);suggest()}
}
document.addEventListener('keydown',e=>{
 if(view!=='Game'||modal.open||e.target.matches('input,textarea'))return
 if(e.key==='Escape'||(e.altKey&&e.key==='ArrowLeft')){e.preventDefault();back();return}
 const buttons=[...document.querySelectorAll('.strip button')]
 if(buttons.length&&['ArrowLeft','ArrowRight'].includes(e.key)){
 e.preventDefault();buttons[(slide+(e.key==='ArrowLeft'?-1:1)+buttons.length)%buttons.length].click()
 }
})
let brewFiles={assets:[]}
async function unpackFromQueue(id){
 const work=api('unpack',id,'');jobs();dockTick()
 const result=await work
 jobs();dockTick()
 if(result?.needsPassword&&!modal.open)askPassword(id)
}
const askPassword=(id,again)=>{
 popup('<h2>Password needed</h2><p>'+(again?'That password didn’t work. ':'The usual passwords didn’t open this archive. ')+'Check the page it came from. Relay doesn’t save what you type.</p><input type=password autocomplete=off id=password placeholder="Archive password">'+btn('Extract','extract',id))
 $('#password').onkeydown=e=>{if(e.key==='Enter')modal.querySelector('[data-a=extract]').click()}
}
const size=n=>{
 if(typeof n!=='number'||!Number.isFinite(n)||n<0)return 'Unknown size'
 const units=['B','KB','MB','GB','TB']
 let i=0
 while(n>=1024&&i<4){i++;n/=1024}
 return n.toFixed(i?1:0)+' '+units[i]
}
function duration(seconds){
 const n=Math.ceil(seconds)
 return n>=3600?Math.floor(n/3600)+'h '+Math.floor(n%3600/60)+'m':n>=60?Math.floor(n/60)+'m '+n%60+'s':n+'s'
}
const bar=pct=>'<progress max="100" '+(pct==null?'':'value="'+pct+'"')+'></progress>'
function transferIssue(j){
 const ps=j.ps,kind=ps.kind==='install'?'Install':'Send'
 if(onConsole(j)){
 const why={console_lost:'Relay PS5 no longer lists this install. Check the PS5 library before retrying.',not_accepted:'Relay PS5 did not start this install. Try again.',console_offline:'The PS5 stopped responding. Check whether the install finished before retrying.'}[ps.reason]
 if(why)return why
 }
 if(ps.status==='gone')return 'Missing from PS5Upload. Check the console before retrying.'
 if(ps.status==='cancelled')return kind+' cancelled'
 if(ps.reason==='stream_unreachable')return 'The PS5 could not reach the stream on this PC. Check the LAN address and firewall for the engine port.'
 if(ps.reason==='destructive_guard')return 'PS5Upload stopped a reinstall that could erase the existing game. Check PS5 Downloads and whether the title launches.'
 if(ps.kind==='install'&&ps.reason==='stalled'){
 const progress=ps.total?size(ps.bytes||0)+' / '+size(ps.total)+' · '+Math.floor(100*(ps.bytes||0)/ps.total)+'% served':''
 return ['PS5Upload reported a stalled stream',progress,'Check whether the game launches on the PS5 before retrying. An installed listing alone does not confirm this stream finished.'].filter(Boolean).join(' · ')
 }
 const reason=ps.error||''
 const hint=/ENOSPC|no space|disk full|insufficient storage/i.test(reason)?'Check free space on the PS5.':
 /ECONNREFUSED|timed? ?out|unreachable|disconnect/i.test(reason)?'Check the console address and wake the PS5.':
 onConsole(j)?(j.cloud?.browser?'Retry opens the download page again.':'Retry starts it from the beginning.'):j.cloud?.browser?'Retry opens the download page again.':j.cloud?'Retry requests a fresh TorBox link.':''
 return [kind+(ps.status==='interrupted'?' interrupted':' failed'),reason,hint].filter(Boolean).join(' · ')
}
const retryAction=j=>j.ps?(j.installs?'Retry install':'Retry send'):(j.installs?'Install on PS5':'Send to PS5')
const onConsole=j=>j.ps?.backend==='relay-ps5'
const queueNotice=j=>onConsole(j)?(j.ps.offlineSince?'Relay PS5 not responding · Reconnecting':''):j.engineOffline?'PS5Upload offline · Reconnecting':j.checkingQueue?'Checking PS5Upload queue':''
const consoleEnded=c=>['done','completed','failed','cancelled','canceled'].includes(c?.state)
const consolePct=c=>c?.total>0&&Number.isFinite(c.bytes)&&c.bytes>=0?Math.min(100,Math.floor(100*c.bytes/c.total)):null
function directActive(j){
 if(j.step!=='sent'||!j.ps?.direct||!j.monitoring)return false
 const c=j.ps.consoleProgress
 if(c?.state==='title_seen'||consoleEnded(c))return false
 if(c?.state==='no_progress')return true
 if(c?.lastActive&&Date.now()-c.lastActive<120000)return true
 return Date.now()-j.sent<120000
}
function directSummary(ps,monitoring=true){
 const taskState=ps.consoleProgress?.state
 if(['failed','cancelled','canceled'].includes(taskState))return 'PS5 task '+taskState+' · Check Downloads'
 if(ps.verdict==='installed'&&!['running','queued','installing','downloading','paused'].includes(taskState))return 'Install reported complete · Launch unverified'
 if(ps.verdict==='failed')return 'Install failed · Check PS5 Downloads'
 if(ps.verdict==='may_not_launch')return 'Install reported · May not launch'
 const c=ps.consoleProgress
 if(!monitoring&&!consoleEnded(c)&&c?.state!=='title_seen')return 'Status unconfirmed · Check PS5 Downloads'
 if(!c)return 'Link sent · Checking PS5'
 if(['done','completed'].includes(c.state))return 'PS5 task complete · Install unverified'
 if(c.state==='missing')return 'Task no longer listed · Checking PS5'
 if(c.stale)return 'Console status unavailable · Check PS5 Downloads'
 if(['failed','cancelled','canceled'].includes(c.state))return 'PS5 task '+c.state+' · Check Downloads'
 if(c.state==='no_progress')return 'No progress · Check PS5 Downloads for Resume or Retry'
 if(c.state==='paused')return 'PS5 task paused'
 if(c.state==='queued')return 'PS5 task queued'
 if(consolePct(c)!=null&&c.state!=='title_seen')return 'PS5 task · '+consolePct(c)+'%'
 if(c.state==='title_seen')return 'Title detected · Check PS5 Downloads for progress'
 if(['running','installing','downloading'].includes(c.state))return 'PS5 task active · Progress unavailable'
 return c.state==='queued'?'PS5 task queued':'Waiting for PS5 download info'
}
function directLine(ps,monitoring=true){
 const c=ps.consoleProgress||{},pct=consolePct(c)
 const active=monitoring&&!c.stale&&!consoleEnded(c)&&!['paused','title_seen','missing'].includes(c.state)
 const lastKnown=c.stale||c.state==='missing'||!monitoring
 const stages=[['Link sent',true,false],['Console activity',!!c.lastActive||!!c.total||c.state==='queued'||c.state==='running',active],['Title detected',c.titleSeen||c.state==='title_seen',false]]
 const estimate=active&&c.speed>0&&c.left>0?' · About '+duration(c.left)+' left · '+size(c.speed)+'/s':''
 return '<div class="directStatus"><small>'+esc(directSummary(ps,monitoring))+'</small><div class="directStages">'+stages.map(([name,seen,pulse])=>'<span class="'+(seen?'seen ':'')+(pulse?'pulsing':'')+'">'+esc(name)+'</span>').join('')+'</div>'+
 (pct!=null?bar(pct)+'<small>'+(lastKnown&&!consoleEnded(c)?'Last known '+pct+'% · ':'')+size(c.bytes)+' / '+size(c.total)+' reported by PS5'+esc(estimate)+'</small>':active?'<div class="directWait" aria-label="Waiting for console progress"></div><small>Waiting for PS5 progress counters</small>':'')+'</div>'
}
function sendLine(j){
 const ps=j.ps,install=ps?.kind==='install'
 if(j.step==='ran')return '<small class="sent">✓ STARTED ON PS5</small>'
 if(j.step==='sent'&&install&&ps.direct)return directLine(ps,j.monitoring)
 if(j.step==='sent'&&install&&!ps.backend&&ps.verdict!=='installed')return '<small class="problem">'+(ps.verdict==='failed'?'INSTALL FAILED':ps.verdict==='may_not_launch'?'INSTALL REPORTED · MAY NOT LAUNCH':'LINK SENT · INSTALL UNVERIFIED · Check Downloads on PS5')+'</small>'
 if(j.step==='sent')return install?'<small class="sent">'+esc((ps.selectedPackage||ps.localInstall||ps.backend)?selectedInstallStatus(ps):'INSTALL REPORTED COMPLETE · LAUNCH UNVERIFIED')+'</small>':'<small class="sent">✓ ON PS5'+(ps?.target?' · '+esc(ps.target):'')+'</small>'
 if(j.step!=='sending')return ps&&ps.status!=='done'?'<small class="problem">'+esc('PS5 · '+transferIssue(j))+'</small>':''
 if(install&&ps.direct&&queueNotice(j))return '<small>'+esc(queueNotice(j))+'</small>'
 if(install&&ps.direct)return '<div class="directStatus"><div class="directStages"><span class="pulsing">'+(ps.status==='queued'?'Waiting to send link':'Sending link to PS5')+'</span></div><div class="directWait" aria-label="Waiting for link handoff"></div></div>'
 const pct=ps.total?Math.min(100,Math.floor(100*ps.bytes/ps.total)):0
 const parts=[{queued:'Waiting to send',paused:onConsole(j)?'Paused on PS5':'Send paused in PS5Upload'}[ps.status]||(!install?'Sending to PS5':['verify','done'].includes(ps.phase)?'Finishing install':'Installing on PS5'),ps.total?size(ps.bytes)+' / '+size(ps.total)+' · '+pct+'%':size(ps.bytes||0)+' served']
 if(j.canSwitch)parts[0]=j.headerOnly?'PC stream stalled early · Waiting for more data':'PC stream stalled · No progress for '+duration(j.quiet)
 else if(j.quiet>=15)parts.push('Waiting for data · '+duration(j.quiet))
 else if(ps.speed>0){parts.push(size(ps.speed)+'/s');if(ps.total>ps.bytes)parts.push(duration((ps.total-ps.bytes)/ps.speed)+' left')}
 if(queueNotice(j))parts.splice(0,parts.length,queueNotice(j)+' · Last known '+(ps.total?pct+'%':size(ps.bytes)))
 return '<small>'+esc(parts.join(' · '))+'</small>'+bar(ps.total?pct:null)
}
const unpackText=u=>u.queued?'Waiting for another archive':u.pct==null?'Checking archive':u.pct+'%'+(u.total?' of '+size(u.total):'')+(u.left?' · '+duration(u.left)+' left':'')
const selectedInstallStatus=ps=>({
 checking:'Checking PS5 title registration',
 registered:'Title registered on PS5 · Launch unverified',
 unverified:'Title registration unverified · Check PS5'
 }[ps.registration]||'Checking PS5 title registration')
// Keep one minute of measured rates, including while the dock is showing.
const transferTraces=new Map()
function transferMode(j){
 if(j.step==='sending'||directActive(j))return onConsole(j)?'console':j.ps.direct?'direct':j.cloud?'relay':'local'
 if(j.step==='extracting')return 'extract'
 if(j.status==='Downloading')return 'download'
}
function transferReading(j,mode){
 if(mode==='direct')return j.ps.consoleProgress||{}
 if(mode==='download')return j
 if(mode==='extract')return j.unpack||{}
 return j.ps
}
function recordTransfers(list){
 listed=list
 const now=Date.now(),active=new Set()
 for(const j of list){
 const mode=transferMode(j)
 if(!mode||mode==='extract')continue
 active.add(j.id)
 const reading=transferReading(j,mode),key=mode+'-'+(j.transfer||'')
 let trace=transferTraces.get(j.id)
 if(!trace||trace.key!==key||now-trace.at>10000||reading.bytes<trace.bytes){
 trace={key,points:[]}
 transferTraces.set(j.id,trace)
 }
 if(now-trace.at<800)continue
 trace.at=now;trace.bytes=reading.bytes
 const rate=reading.speed
 const unknown=(mode==='console'?j.ps.offlineSince:j.engineOffline&&mode!=='download')||reading.stale||!Number.isFinite(rate)||rate<0||['paused','queued','missing','waiting','title_seen'].includes(reading.state)
 trace.points=trace.points.filter(p=>now-p.at<=60000)
 trace.points.push({at:now,rate:unknown?null:rate})
 }
 for(const id of transferTraces.keys())if(!active.has(id)&&!String(id).startsWith('prospero-'))transferTraces.delete(id)
}
let prosperoSnapshot=null,prosperoChecked=0,prosperoBusy=false,prosperoError=false
async function refreshProsperoTransfers(force=false){
 const host=(localStorage.addr||'').trim(),now=Date.now()
 if(!host||prosperoBusy||!force&&now-prosperoChecked<2500)return prosperoSnapshot
 prosperoBusy=true;prosperoChecked=now
 try{prosperoSnapshot=await api('prosperoStatus',host);prosperoError=false}
 catch{prosperoError=true;if(prosperoSnapshot)prosperoSnapshot={...prosperoSnapshot,stale:true}}
 finally{prosperoBusy=false}
 return prosperoSnapshot
}
// An install Relay started is already in the list as its own transfer.
let listed=[]
function prosperoItems(state){
 if(!state)return []
 const own=state.stream&&listed.some(j=>onConsole(j)&&j.ps.console===state.host&&(j.ps.streamId??state.stream.id)===state.stream.id&&j.ps.file===state.stream.name)
 const rows=[...(state.downloads||[]),...(state.stream&&!own?[state.stream]:[])]
 return rows.map(item=>({...item,id:'prospero-'+item.kind+'-'+item.id,kind:item.kind,name:item.name||'PS5 package install',state:item.state,
  bytes:item.bytes||0,total:item.total||0,speed:state.stale||item.state==='paused'?null:item.speed,left:state.stale||item.state==='paused'?null:item.left,
  host:state.host,stale:!!state.stale,attention:item.attention})).filter(item=>item.state!=='unknown')
}
// A file's game: the listed one with its ID, or what is left of its name without tags, IDs and versions.
function prosperoGame(item){
 const game=gameFor({name:item.name})
 if(game)return game
 const file=item.name.split('/').pop().replace(/\.(pkg|fpkg|rar|zip|7z)$/i,'').replace(/\.part\d+$/i,''),words=t=>t.replace(/(\d)\.(?=\d)/g,'$1\0').replace(/[_.]+/g,' ').replaceAll('\0','.').trim()
 const short=words(file.replace(/^\[[^\]]*\][-_ ]*/,'').replace(/[-_. [(]*(?:PPSA|CUSA)\d{5}.*$/i,'')).replace(/[- ]+PS5$/i,'').replace(/[- ]+v?\d+(\.\d+)+$/i,'').trim()
 return {title:short.length>2&&!/^[A-Z]{2}\d{4}$/.test(short)?short:words(file)}
}
const dismissedProspero=new Set(JSON.parse(localStorage.dismissedProspero||'[]'))
const prosperoDismissKey=item=>item.host+'/'+item.id+'/'+item.state
function prosperoCard(item){
 const pct=item.total>0?Math.min(100,Math.floor(100*item.bytes/item.total)):null
 const speed=item.speed>0?size(item.speed)+'/s':'—'
 const stage=item.stale?'Relay PS5 status unavailable · last known progress':item.attention?'Install failed on PS5':item.state==='paused'?'Paused on PS5':item.kind==='stream'&&item.state==='probing'?'Preparing PS5 install':item.state==='done'?'PS5 transfer complete · launch unverified':item.kind==='stream'?'Installing on PS5':'Downloading on PS5'
 const amount=size(item.bytes)+(item.total?' / '+size(item.total):'')
 const eta=item.left>0?duration(item.left)+' left':''
 const game=prosperoGame(item)
 const clear=['done','failed','cancelled'].includes(item.state)?btn('Clear','dismissProspero',prosperoDismissKey(item)):''
 return '<div class="tcCard prosperoTransfer" data-prospero="'+esc(item.id)+'"><div class="tcBody"><div class="thumb">'+(game.cover?'<img alt="" src="'+esc(game.cover)+'">':'<i aria-hidden="true"></i>')+'</div><div class="tcInfo"><small>PS5 · RELAY PS5 · '+esc(item.kind==='stream'?'INSTALL STREAM':'DOWNLOAD')+'</small><h3 title="'+esc(item.name)+'">'+esc(game.title)+'</h3><div class="tcStage">'+esc(stage)+'</div></div>'+transferPlot(item)+'</div><div class="tcProgress"><span>'+(pct==null?'':pct+'%')+'</span> '+esc(amount)+'<b>'+esc(item.stale?'Last known speed '+speed:eta?speed+' · '+eta:speed)+'</b></div>'+bar(pct)+(clear?'<div class="tcActions">'+clear+'</div>':'')+'</div>'
}
function transferPlot(j){
 const trace=transferTraces.get(j.id),points=trace?.points||[]
 const rate=points.at(-1)?.rate,peak=Math.max(0,...points.map(p=>p.rate||0))
 let path='',connected=false
 for(const p of points){
 if(p.rate==null){connected=false;continue}
 const x=600-(trace.at-p.at)/100,y=74-68*p.rate/(peak||1)
 path+=(connected?'L':'M')+x.toFixed(1)+' '+y.toFixed(1)
 connected=true
 }
 const speed=rate==null?'—':size(rate)+'/s'
 return '<div class="tcPlot"><div><small>Speed</small><b>'+speed+'</b></div><svg aria-hidden="true" viewBox="0 0 600 80" preserveAspectRatio="none"><path d="'+path+'"/></svg><footer><span>Last 60 seconds</span><span>'+(peak?'Peak '+size(peak)+'/s':'Awaiting data')+'</span></footer></div>'
}
function transferCard(j,mode,buttons){
 const game=gameFor({key:j.gameKey,name:j.name}),r=transferReading(j,mode)
 const route=j.plan&&mode==='download'?'TorBox → PC → PS5 · Downloading':j.plan&&mode==='extract'?'PC → PS5 · Extracting':{console:'TorBox → PS5 · Relay PS5',direct:'TorBox → PS5 · Direct',relay:'TorBox → PC → PS5',local:'PC → PS5',download:(j.fromCloud?'TorBox':j.browserDownloading?'Browser':'Web')+' → PC',extract:'PC · Archive'}[mode]
 const pct=mode==='extract'?r.pct:consolePct(r)
 const eta=mode==='extract'?r.left:mode==='direct'||mode==='console'?r.left:r.speed>0&&r.total>r.bytes?(r.total-r.bytes)/r.speed:null
 const stale=r.stale||r.state==='no_progress'||r.state==='missing'||j.quiet>=15||(mode==='console'?!!j.ps.offlineSince:mode!=='download'&&mode!=='extract'&&j.engineOffline)
 const stage=mode==='extract'?(r.queued?'Waiting to extract':'Extracting'):mode==='download'?'Downloading':
 mode==='direct'?(j.step==='sending'?queueNotice(j)||'Sending link to PS5':directSummary(j.ps).replace(/^PS5 task · \d+%$/,'Downloading on PS5')):
 queueNotice(j)||(mode==='console'?{queued:'Waiting for Relay PS5',paused:j.ps.bytes>0?'Paused on PS5 · Resume to continue':'Paused on PS5 · Resume starts it from the beginning'}[j.ps.status]||(j.ps.phase==='preparing'?'Preparing install':'Installing on PS5'):j.canSwitch?'Stream stalled':stale?'Waiting for data':j.ps.phase==='verify'?'Verifying install':j.ps.kind==='install'?'Installing on PS5':'Copying to PS5')
 const amount=mode==='extract'?(r.total?size(r.total):'Checking archive'):Number.isFinite(r.bytes)?size(r.bytes)+(r.total?' / '+size(r.total):''):j.total?size(j.total):''
 return '<div class="tcCard" data-job="'+esc(j.id)+'"><div class="tcBody"><div class="thumb">'+(game?.cover?'<img alt="" src="'+esc(game.cover)+'">':'<i aria-hidden="true"></i>')+'</div><div class="tcInfo"><small>'+esc(route)+'</small><h3>'+esc(game?.title||j.ps?.name||j.name)+'</h3><div class="tcStage">'+esc(stage)+'</div></div>'+
 (mode==='extract'?'':transferPlot(j))+'</div><div class="tcProgress"><span>'+(pct==null?'':Math.floor(pct)+'%')+'</span> '+esc(amount)+'<b>'+(stale?'Last known progress':eta>0?duration(eta)+' left':'')+'</b></div>'+bar(pct)+
 '<div class="tcActions">'+(j.plan?'<small>Next · Install on '+esc(j.plan.addr)+'</small>':j.ps?.fellBack?'<small>Direct unavailable · Keep Relay open</small>':'')+buttons+'</div></div>'
}
// A game waiting for the console, in the order it will install.
function lineText(j){
 const l=j.line
 if(l.problem)return l.problem
 const wait=l.nextAt-Date.now()
 if(wait>0)return 'Could not start · Next try in '+Math.max(1,Math.ceil(wait/60000))+' min'
 if(j.turn>0)return 'Number '+(j.turn+1)+' in the queue'
 return {offline:'Next · Waiting for Relay PS5. Start it on your PS5.',paused:'Next · The install before it is paused',checking:'Next · Checking package',key:'Next · Add your TorBox key in Connections'}[j.lineState]||'Next'
}
function lineRow(j){
 const id=j.id,l=j.line,game=gameFor({key:j.gameKey,name:j.name}),title=game?.title||l.name||j.name
 const step=(n,label,off)=>'<button data-a="lineMove" data-i="'+esc(id)+'" data-step="'+n+'"'+(off?' disabled':'')+' aria-label="Move '+esc(title)+' '+label.toLowerCase()+'">'+label+'</button>'
 return gameHead(game,l.name||j.name)+'<small'+(l.problem?' class="problem"':'')+'>'+esc(lineText(j)+(l.total?' · '+size(l.total):''))+'</small></span>'+
 (l.problem?btn('Try again','lineAgain',id):j.turns>1?step(-1,'Up',j.turn===0)+step(1,'Down',j.turn===j.turns-1):'')+
 '<button data-a="lineRemove" data-i="'+esc(id)+'" title="Remove from the queue. It stays in TorBox." aria-label="Remove '+esc(title)+' from the queue">×</button></div>'
}
function transferRow(j){
 const done=j.status==='Complete',id=j.id
 const pct=j.total?Math.min(100,Math.floor(100*j.bytes/j.total)):0
 const unpack=j.unpack||{},known=unpack.pct!=null
 const extracted=j.folder&&['send','sent','sending','run','ran'].includes(j.step)
 const status=j.step==='extracting'?'Extracting':j.cloud?(j.cloud.browser?'From the browser':'From TorBox'):extracted?'Extracted':done?'Downloaded':j.browserDownloading?'Downloading in Browser':j.status
 const parts=[status,j.step==='extracting'?unpackText(unpack):size(j.cloud||j.cleaned?j.total:j.bytes)+(j.total&&!done?' / '+size(j.total)+' · '+pct+'%':'')]
 if(extracted&&j.step==='send'&&!j.ps)parts.splice(1,0,'Ready for PS5')
 if(j.fallbackHost)parts.push("Mirror · "+j.fallbackHost)
 if(j.speed>0){
 parts.push(size(j.speed)+'/s')
 if(j.total>j.bytes)parts.push(duration((j.total-j.bytes)/j.speed)+' left')
 }
 if(j.cloud&&j.ps)parts.push(onConsole(j)?'Relay PS5':j.ps.direct?'Stream direct':j.ps.fellBack?'Direct unavailable · Streaming via PC':'Stream via PC')
 if(done&&j.completed&&j.step!=='sending'&&!directActive(j))parts.push(new Date(j.completed).toLocaleString())
 if(j.step==='waiting')parts.push('Waiting for the other parts')
 if(j.step==='part')parts.push('Archive part')
 if(j.installNotice)parts.push(j.installNotice)
 if(j.cleaned)parts.push('Local package removed')
 if(j.plan)parts.push('Install after download · '+j.plan.addr)
 if(j.error||j.extractError)parts.push(j.error||j.extractError)
 if(j.status==='Retrying'&&j.retryAt)parts.push('Next attempt in '+Math.max(0,Math.ceil((j.retryAt-Date.now())/1000))+'s')
 const stalledPC=j.ps?.kind==='install'&&j.ps.direct===false&&j.ps.status==='failed'&&j.ps.reason==='stalled'
 const main=j.cleaned||j.plan&&j.step!=='extract'||j.ps?.registration==='checking'?'':j.canChoosePackage?btn('Choose package to install','choosePackage',id)+btn('Copy folder','send',id):
 directActive(j)?'':(j.canSwitch?btn('Switch to direct','switchDirect',id):'')+(stalledPC?btn('Retry PC stream','retryPCStream',id):
  ({extract:btn('Extract','unpack',id),send:btn(retryAction(j),'send',id),sent:btn(j.installs?'Install again':'Send again','resend',id),run:btn('Run on PS5','run',id),ran:btn('Run again','rerun',id)}[j.step]||''))
 const controls=j.cleaned||j.step==='part'?'':done?main+(j.cloud?'':j.folder?btn('Open folder','folder',id):btn('Reveal','show',id)):
 (j.browserDownloading?btn('Show browser','browser',id):j.status==='Failed'&&!j.fromCloud?btn('Browser','browser',id)+btn('Use direct link','directRetry',id)+(torConnected?btn('TorBox','retryCloud',id):''):'')+btn(['Paused','Failed'].includes(j.status)?'Resume':'Pause','pause',id)
 const tidy=!j.idle||directActive(j)||j.step==='part'?'':(j.onDisk?btn('Delete from PC','erase',id):'')+
 (done||j.status==='Failed'?'<button data-a="clear" data-i="'+esc(id)+'" title="Clear from list. Files stay on this PC." aria-label="Clear '+esc(j.name)+' from list">×</button>':'')
 const mode0=transferMode(j)
 const cancel=j.ps?.kind==='install'&&j.ps.direct===false&&['queued','running'].includes(j.ps.status)?
  '<button class="cancelTransfer" data-a="cancelStream" data-i="'+esc(id)+'" title="Stop this PC stream" aria-label="Stop '+esc(j.ps.name||j.name)+' PC stream">Stop stream</button>':''
 const tools=cancel+(mode0==='console'&&j.ps.status==='paused'?btn('Resume','resumeConsole',id):'')+(mode0==='console'?btn('Relay PS5','prospero'):'')+(j.ps||j.status==='Failed'||j.extractError?btn('Transfer Doctor','doctor',id):'')+
 (j.canMoveUp?btn('Move up','moveUp',id):'')+(j.canMoveDown?btn('Move down','moveDown',id):'')
 const mode=transferMode(j)
 if(mode)return transferCard(j,mode,controls+tools+tidy)
 return gameHead(gameFor({key:j.gameKey,name:j.name}),j.name)+'<small>'+esc(parts.join(' · '))+'</small>'+
 (j.step==='extracting'?bar(known?unpack.pct:null):done?'':bar(j.total?pct:null))+sendLine(j)+'</span>'+controls+tools+tidy+'</div>'
}
// Whatever is moving, or waiting on one click, stays in view on every other page.
const dock=$('#dock'),dockHidden=new Set()
let dockBusy=false,dockHeight=0
function dockItems(list){
 const items=[],sets=new Map()
 for(const j of list){if(!sets.has(j.set))sets.set(j.set,[]);sets.get(j.set).push(j)}
 for(const [set,parts] of sets){
 const j=parts.find(p=>p.step&&p.step!=='part')||parts[0],game=gameFor({key:j.gameKey,name:j.name})
 const base={key:set,title:game?.title||j.name,cover:game?.cover,to:'Downloads',id:j.id}
 const sum=field=>parts.reduce((n,p)=>n+(p[field]||0),0)
 if(j.step==='sending'){
 const ps=j.ps,pct=ps.direct?null:consolePct(ps)
 const progress=pct==null?size(ps.bytes||0)+' served':pct+'%'
 if(j.canSwitch)items.push({...base,rank:-1,pct,text:j.headerOnly?'PC stream stalled early · '+progress:'PC stream stalled · '+progress+' · '+duration(j.quiet),act:['Switch to direct','switchDirect']})
 else{
 const state=ps.status==='queued'?'Waiting to send':ps.status==='paused'?'Send paused':ps.direct?'Sending link to PS5':
 ['verify','done'].includes(ps.phase)?'Finishing install':(ps.kind==='install'?'Installing · ':'To PS5 · ')+progress+
 (j.quiet>=15?' · Waiting '+duration(j.quiet):ps.speed>0?' · '+size(ps.speed)+'/s':'')
 items.push({...base,rank:0,pct,text:queueNotice(j)||state})
 }
 }else if(directActive(j)){
 const c=j.ps.consoleProgress
 items.push({...base,rank:0,pct:consolePct(c),text:directSummary(j.ps)+(c?.speed>0&&!c.stale?' · '+size(c.speed)+'/s':'')+(c?.left>0&&!c.stale?' · About '+duration(c.left)+' left':'')})
 }else if(j.step==='extracting'){
 const u=j.unpack||{};items.push({...base,rank:0,pct:u.pct??null,text:u.queued?'Waiting to extract':u.pct==null?'Checking archive':'Extracting · '+u.pct+'%'+(u.left?' · '+duration(u.left)+' left':'')})
 }else if(parts.some(p=>['Downloading','Retrying','Waiting'].includes(p.status))){
 const total=parts.every(p=>p.total)?sum('total'):0,pct=total?Math.min(100,Math.floor(100*sum('bytes')/total)):null,speed=sum('speed')
 items.push({...base,rank:0,pct,text:(parts.some(p=>p.status==='Retrying')?'Retrying':'Downloading')+(pct==null?'':' · '+pct+'%')+(speed>0?' · '+size(speed)+'/s':'')})
 }else if(parts.some(p=>p.status==='Failed'))items.push({...base,rank:1,done:'failed',text:'Download failed'})
 else if(parts.some(p=>p.status==='Paused'))items.push({...base,rank:2,done:'paused',text:'Paused'})
 else if(j.step==='extract')items.push({...base,rank:1,done:'extract',text:j.extractError||'Downloaded',act:['Extract','unpack']})
 else if(j.canSwitch)items.push({...base,rank:1,done:'stopped',text:transferIssue(j),act:['Switch to direct','switchDirect']})
 else if(j.step==='send'&&j.plan)items.push({...base,rank:0,text:'Checking PS5 storage'})
 else if(j.step==='send')items.push({...base,rank:1,done:'send',text:j.ps?transferIssue(j):j.folder?'Extracted · Ready for PS5':'Ready for PS5',...(!j.ps&&j.installs?{}:{act:j.canChoosePackage?['Choose package to install','choosePackage']:j.ps?.reason==='stalled'&&j.ps?.direct===false?['Retry PC stream','retryPCStream']:[j.ps?retryAction(j):'Send to PS5','send']})})
 else if(j.step==='lined'){if(j.line.problem)items.push({...base,rank:1,done:'line',text:j.line.problem,act:['Try again','lineAgain']})}
 else if(j.step==='run')items.push({...base,rank:1,done:'run',text:'Ready for PS5',act:['Run on PS5','run']})
 else if(['sent','ran'].includes(j.step)&&Date.now()-j.sent<120000)items.push({...base,rank:1,done:'sent',text:(j.ps?.selectedPackage||j.ps?.localInstall||j.ps?.backend)?selectedInstallStatus(j.ps):j.step==='ran'?'✓ Started on PS5':j.ps?.direct?directSummary(j.ps,j.monitoring):j.ps?.kind==='install'&&j.ps.verdict!=='installed'?'Install unverified · Check PS5':j.ps?.kind==='install'?'Install reported complete · Launch unverified':'✓ On your PS5'})
 }
 for(const o of outgoing)items.push({key:o.key,title:o.game?.title||o.name,cover:o.game?.cover,to:'TorBox',rank:o.status==='failed'?1:0,pct:null,...(o.status==='failed'?{done:'failed'}:{}),text:o.status==='failed'?'TorBox refused the link':'Sending to TorBox'})
 for(const g of grabs){
 const pct=Math.floor(100*g.progress),still=['failed','ready'].includes(g.status)
 items.push({key:g.id,title:g.game.title,cover:g.game.cover,to:'TorBox',id:g.id,rank:g.status==='ready'?-1:still?1:0,pct:g.status==='fetching'&&pct?pct:null,text:grabText(g),...(still?{done:g.status}:{}),...(g.status==='failed'?{act:['Try again','grabAgain']}:g.status==='ready'&&g.install?{act:[checkingGrabs.has(g.id)?checkLabel:'Install on PS5','grabInstall']}:{})})
 }
 for(const c of cloud)if(!cloudReady(c)&&!cloudFailed(c)&&!grabbed(c)){
 const game=cloudGame(c),pct=Math.floor(100*(c.progress||0))
 items.push({key:'cloud'+c.id,title:game?.title||c.name,cover:game?.cover,to:'TorBox',rank:0,pct:pct||null,text:'TorBox · '+(pct?pct+'%':'Starting')+(c.download_speed>0?' · '+size(c.download_speed)+'/s':'')})
 }
 return items.filter(i=>i.to!==view&&!dockHidden.has(i.key+i.done)).sort((a,b)=>a.rank-b.rank)
}
function drawDock(items){
 const room=innerWidth>1250?3:2,shown=items.slice(0,room),more=items.length-shown.length
 const shape=JSON.stringify([shown.map(i=>[i.key,i.title,i.cover,i.done,i.act,i.pct==null]),more])
 if(dock.dataset.shape!==shape){
 dock.dataset.shape=shape
 dock.innerHTML=shown.map(i=>'<div class="dockItem"><button class="dockOpen" data-a="go" data-i="'+i.to+'" aria-label="Open '+i.to+' · '+esc(i.title)+'"><span class="thumb">'+(i.cover?'<img alt="" src="'+esc(i.cover)+'">':'<i aria-hidden="true"></i>')+'</span><span class="dockWords"><b class="gameName">'+esc(i.title)+'</b><small></small></span></button>'+
 (i.act?i.act[1]==='grabInstall'?readyBtn(i.id):btn(i.act[0],i.act[1],i.id):'')+(i.done?'<button class="dockClose" data-a="dockHide" data-i="'+esc(i.key+i.done)+'" aria-label="Hide '+esc(i.title)+'">×</button>':'')+
 (i.done?'':i.pct==null?sweep:bar(0))+'</div>').join('')+(more>0?'<button class="dockMore" data-a="go" data-i="Downloads">+'+more+' more</button>':'')
 }
 // Only the moving parts change each tick, so art and buttons stay put.
 shown.forEach((item,n)=>{
 const el=dock.children[n],small=el.querySelector('small'),progress=el.querySelector('progress')
 if(small.textContent!==item.text)small.textContent=item.text
 if(progress)progress.value=item.pct
 })
 dock.hidden=!shown.length
 const height=dock.offsetHeight
 if(height!==dockHeight){dockHeight=height;document.documentElement.style.setProperty('--dock',height+'px');api('dock',height)}
}
async function dockTick(){
 if(dockBusy)return
 dockBusy=true
 try{await loadGrabs();const list=await api('list');listed=list;if(view!=='Downloads')recordTransfers(list);const ps=await refreshProsperoTransfers();drawDock([...dockItems(list),...prosperoItems(ps).filter(i=>['probing','streaming','running','queued','paused'].includes(i.state)).map(i=>({key:i.id,title:i.name,to:'Downloads',id:i.id,rank:0,pct:i.total?Math.min(100,Math.floor(100*i.bytes/i.total)):null,text:(i.state==='paused'?'Paused on PS5':i.kind==='stream'?'Installing on PS5':'Downloading on PS5')+(i.speed>0?' · '+size(i.speed)+'/s':'')}))])}finally{dockBusy=false}
}
async function jobs(){
 const area=$('#jobs')
 const [list,psState]=await Promise.all([api('list'),refreshProsperoTransfers()])
 if(!area?.isConnected)return
 recordTransfers(list)
 const remote=prosperoItems(psState),remoteActive=remote.filter(i=>['probing','streaming','running','queued','paused'].includes(i.state)),remoteHistory=remote.filter(i=>['done','failed','cancelled'].includes(i.state)&&!dismissedProspero.has(prosperoDismissKey(i)))
 for(const item of remote){const previous=transferTraces.get(item.id),reading={bytes:item.bytes,speed:item.stale||item.state==='paused'?null:item.speed,state:item.state};let trace=previous
  if(!trace||trace.key!==item.kind||Date.now()-trace.at>10000||reading.bytes<trace.bytes)trace={key:item.kind,at:0,bytes:0,points:[]}
  if(Date.now()-trace.at>=800){trace.at=Date.now();trace.bytes=reading.bytes;trace.points=trace.points.filter(p=>Date.now()-p.at<=60000);trace.points.push({at:Date.now(),rate:reading.speed})}
  transferTraces.set(item.id,trace)
 }
 for(const id of [...transferTraces.keys()])if(String(id).startsWith('prospero-')&&!remote.some(i=>i.id===id))transferTraces.delete(id)
 const active=list.filter(transferMode)
 const queue=list.filter(j=>!transferMode(j)&&j.status!=='Complete')
 const line=list.filter(j=>j.step==='lined').sort((a,b)=>!!a.line.problem-!!b.line.problem||a.line.order-b.line.order)
 const history=list.filter(j=>!transferMode(j)&&j.step!=='lined'&&j.status==='Complete').sort((a,b)=>(b.completed||0)-(a.completed||0))
 const actions=(list.some(j=>['Waiting','Downloading','Retrying'].includes(j.status))?btn('Pause all','pauseAll'):'')+(queue.some(j=>j.status==='Paused')?btn('Resume all','resumeAll'):'')
 const header=(active.length||queue.length||remoteActive.length?'<div class="queue-head"><h2>Active <small>'+(active.length+remoteActive.length)+' IN PROGRESS</small></h2>'+actions+'</div>':emptyQueue('No active transfers.'))
 const rest=(line.length?'<h2>Install queue <small>'+line.length+' '+(line.length===1?'GAME':'GAMES')+'</small></h2><p class="lineHint">Each one starts when the one before it finishes. Keep Relay open.</p>'+line.map(lineRow).join(''):'')+
 (queue.length?'<h2>Queue <small>'+queue.length+' ITEMS</small></h2>'+queue.map(transferRow).join(''):'')+
 (remoteHistory.length?'<h2>Relay PS5 history <small>'+remoteHistory.length+' ITEMS</small></h2>'+remoteHistory.map(prosperoCard).join(''):'')+
 (history.length?'<h2>History <small>'+history.length+' ITEMS</small></h2>'+history.map(transferRow).join(''):'')
 // Keep focused buttons, covers and the history list mounted between rate samples.
 const shape=JSON.stringify([header,active.map(j=>j.id),remoteActive.map(j=>j.id),rest])
 if(area.dataset.last!==shape){
 area.innerHTML=header+active.map(transferRow).join('')+remoteActive.map(prosperoCard).join('')+rest
 area.dataset.last=shape
 return
 }
 const cards=area.querySelectorAll('.tcCard')
 active.forEach((j,i)=>{
 const card=cards[i],template=document.createElement('template')
 template.innerHTML=transferRow(j)
 const next=template.content.firstElementChild
 for(const selector of ['.thumb','.tcInfo','.tcPlot','.tcProgress','progress','.tcActions']){
 const old=card.querySelector(selector),fresh=next.querySelector(selector)
 if(!old&&!fresh)continue
 if(!old||!fresh){card.replaceWith(next);break}
 if(old.outerHTML!==fresh.outerHTML)old.replaceWith(fresh)
 }
 })
 remoteActive.forEach(item=>{const card=area.querySelector('[data-prospero="'+CSS.escape(item.id)+'"]'),template=document.createElement('template');template.innerHTML=prosperoCard(item);const next=template.content.firstElementChild;if(!card){area.insertAdjacentHTML('beforeend',prosperoCard(item));return}for(const selector of ['.tcInfo','.tcPlot','.tcProgress','progress']){const old=card.querySelector(selector),fresh=next.querySelector(selector);if(old&&fresh&&old.outerHTML!==fresh.outerHTML)old.replaceWith(fresh)}})
}
let lastRecognitionCheck=0
setInterval(()=>{
 const now=Date.now(),interval=['Library','Game'].includes(view)?12000:30000
 if(!document.hidden&&!scanning&&['Library','Game','Discover','Ready'].includes(view)&&localStorage.addr&&now-lastRecognitionCheck>=interval){
  lastRecognitionCheck=now
  refreshLibrary()
 }
},5000)
document.addEventListener('visibilitychange',()=>{
 if(!document.hidden&&!scanning&&localStorage.addr){lastRecognitionCheck=Date.now();refreshLibrary()}
})
setInterval(()=>{
 if(view==='Downloads')jobs()
 dockTick()
 if(!document.hidden&&Date.now()>cloudNext+(view==='TorBox'?0:10000)&&cloudState==='loaded'&&(outgoing.some(o=>o.status==='accepted')||cloud.some(c=>!cloudReady(c)&&!cloudFailed(c))))loadCloud()
},900)
document.onclick=async e=>{
 const b=e.target.closest('[data-a]');if(!b)return
 const {a,i}=b.dataset,s=sources[i],g=games[i],[x,y]=i.split(',')
 switch(a){
 case 'prospero':return openProspero()
 case 'installProspero':return installProspero()
 case 'onboard':if(i==='connections'){modal.close();return $('#settings').click()}if(i==='prospero'){modal.close();return openProspero()}localStorage.relaySetupComplete='1';modal.close();return
 case 'openOnboarding':return openOnboarding()
 case 'storageFilter':storageFilter=i;render();document.querySelector('.diskFilters [aria-pressed=true]').focus({preventScroll:true});return
 case 'rescanPC':return reviewStorage()
 case 'scope':storageFilter='all';libraryMode=i;genre='';year='';limit=36;if(i==='PC storage')return reviewStorage();break
 case 'syncConsole':if(!scanning){b.textContent='Checking…';const pending=refreshLibrary();if(view==='Library'&&libraryMode==='PC storage')render();await pending}return
 case 'background':return api('background')
 case 'go':return go(i)
 case 'clearViewed':viewed=[];localStorage.removeItem('relayViewed');break
 case 'mix':shuffle++;feature=0;render();return
 case 'setpage':return turnCollections(+i)
 case 'clearFilters':sortMode='Recommended';genre='';year='';limit=36;break
 case 'browse':return $('#browse').scrollIntoView()
 case 'feature':changeFeature(+i);if(!e.detail)$('#featured [aria-pressed=true]').focus({preventScroll:true});return
 case 'play':paused=!paused;syncReel();b.textContent=paused?'Play':'Pause';b.blur();return
 case 'collection':return toggleCollection(+i)
 case 'more':limit+=60;break
 case 'close':return modal.close()
 case 'back':return back()
 case 'recheck':return suggest()
 case 'torboxConfig':return $('#settings').onclick()
 case 'recommended':case 'fullSize':case 'streamTwin':{
 const twin=a==='streamTwin'?suggestedTwin:null,choice=twin?twin.choice:a==='fullSize'?suggestion?.full:suggestion
 if(!choice||b.disabled)return
 b.disabled=true
 try{
 if(choice.cloud){
 await api('grab',{game:brief(twin?.game||selected),routes:packRoutes(choice.routes),full:packRoutes(choice.full?.routes),auto:choice.direct&&choice.held});await loadGrabs()
 return go('TorBox')
 }
 await api('add',choice.items.map(item=>item.url).join('\n'),choice.mirrors||[],selected.k)
 if(b.isConnected)go('Downloads')
 }catch(e){b.disabled=false;b.textContent='Retry remaining';toast(e.message)}
 return
 }
 case 'options':$('#options').open=true;return $('#options').scrollIntoView({behavior:'smooth'})
 case 'slide':{
 slide=+i
 $('.stage img').src=b.querySelector('img').src
 $('.strip [aria-pressed=true]').setAttribute('aria-pressed','false')
 b.setAttribute('aria-pressed','true');b.scrollIntoView({block:'nearest',inline:'nearest'});return
 }
 case 'detail':return detail(g)
 case 'store':return api('open','https://store.playstation.com/en-us/search/'+encodeURIComponent(selected.title))
 case 'save':{const k=view==="Game"?selected.k:g.k;saved.has(k)?saved.delete(k):saved.add(k);localStorage.saved=JSON.stringify([...saved]);if(view==="Game"){b.textContent=saved.has(k)?"✓ In library":"+ Add to library";return}break}
 case 'subscribe':case 'local':{
 const url=a==='local'?'':$('#url').value.trim()
 if(!url&&a!=='local')return toast('Enter a catalog URL')
 const rows=await api('read',url);if(!rows)return
 const id=crypto.randomUUID();cache.set(id,rows);sources.push({id,url,name:url?new URL(url).hostname:'Local JSON'});return rebuild()}
 case 'refresh':return sync(s)
 case 'toggle':s.off=!s.off;if(!s.off&&!cache.has(s.id))return sync(s);return rebuild()
 case 'remove':sources.splice(i,1);cache.delete(s.id);return rebuild()
 case 'parts':{
 const list=document.getElementById(b.getAttribute('aria-controls'))
 list.hidden=!list.hidden;b.setAttribute('aria-expanded',String(!list.hidden));return}
 case 'batch':case 'cloudBatch':{
 const group=bundles(selected.variants[x].links)[y]
 if(!group?.valid||b.disabled)return
 b.disabled=true
 try{
 if(a==='cloudBatch')return await toCloud(group.items.map(item=>({game:brief(selected),name:group.title+' · Part '+item.num,run:()=>api('submit',item.url)})))
 await api('add',group.items.map(l=>l.url).join('\n'),[],selected.k)
 return go('Downloads')
 }finally{b.disabled=false}}
 case 'Open':case 'Direct':case 'TorBox':{
 const url=selected.variants[x].links[y].url
 if(a==='Open')return api('open',url)
 if(a==='Direct')await api('add',url,[],selected.k);modal.close()
 if(a==='Direct')return go('Downloads')
 return void toCloud([{game:brief(selected),name:selected.variants[x].links[y].name||linkName(url),run:()=>api('submit',url)}])}
 case 'addLinks':{
 const panel=$('#tcLinks')
 panel.hidden=!panel.hidden
 b.setAttribute('aria-expanded',String(!panel.hidden))
 b.textContent=panel.hidden?'+ Add links':'Close links'
 if(!panel.hidden)$('#url').focus()
 return
 }
 case 'direct':{
 const field=$('#url')
 await api('add',field.value)
 if(field.isConnected){field.value='';if(!$('#tcLinks').hidden)$('[data-a=addLinks]').click()}
 return jobs()
 }
 case 'submit':{
 const url=$('#url').value.trim()
 if(!/^https?:\/\/\S+$/i.test(url))return toast('Paste an HTTP or HTTPS link first')
 return void toCloud([{game:gameFor({url,name:linkName(url)}),name:linkName(url),run:()=>api('submit',url)}])
 }
 case 'installNow':b.disabled=true;b.textContent='Checking…';try{await installNow(i)}finally{b.disabled=false;b.textContent='Install'}return
 case 'scanReady':return scanReady(true)
 case 'moreReady':readyLimit+=60;return render()
 case 'grabInstall':case 'grabPull':{
 const g=grabs.find(g=>g.id===i);if(!g?.install)return
 const {web,file,name}=g.install;b.disabled=true
 try{
 if(a==='grabPull')await (g.install.archive?api('grabArchive',g.id,'',true):api('pull',web,file,name,g.game.k))
 else{
  checkingGrabs.add(i);b.classList.add('checking');b.textContent=checkLabel
  try{if(await installGrab(g)){go('Downloads');setTimeout(refreshLibrary,5000)}}
  finally{checkingGrabs.delete(i);b.classList.remove('checking');b.textContent='Install on PS5';drawCloud();dockTick()}
  return
 }
 await api('grabDrop',i);await loadGrabs()
 }finally{b.disabled=false}
 return go('Downloads')}
 case 'grabAgain':case 'grabFull':case 'grabDrop':b.disabled=true;try{await api(a,i);await loadGrabs()}finally{b.disabled=false}dockTick();return
 case 'resubmit':{const o=outgoing.find(o=>o.key===i);if(o?.status==='failed'){await deliver(o);if(o.status==='accepted')loadCloud()}return}
 case 'dropCloud':outgoing=outgoing.filter(o=>o.key!==i);return drawCloud()
 case 'pauseAll':case 'resumeAll':await api(a);return jobs()
 case 'folder':return api('folder',i)
 case 'cloud':b.disabled=true;b.textContent='Checking…';try{await loadCloud()}finally{b.disabled=false;b.textContent='Refresh'}return
 case 'archiveInstall':{
 const c=cloud.find(c=>String(c.id)===x)
 if(!c)return
 b.disabled=true
 try{if(await api('archiveInstall',x,y,cloudGame(c)?.k,localStorage.addr||''))go('Downloads')}finally{b.disabled=false}
 return
 }
 case 'stream':{const c=cloud.find(c=>String(c.id)===x),f=c?.files.find(f=>String(f.id)===y);if(!f)return;b.disabled=true;b.textContent='Checking…';let ok;try{ok=await api('stream',x,y,f.short_name||f.name,cloudGame(c)?.k,localStorage.addr||'')}finally{b.disabled=false;b.textContent='Install on PS5'}return ok?go('Downloads'):undefined}
 case 'pull':{const c=cloud.find(c=>String(c.id)===x),f=c?.files.find(f=>String(f.id)===y);if(!f)return;b.disabled=true;try{await api('pull',x,y,f.name,cloudGame(c)?.k)}finally{b.disabled=false}return go('Downloads')}
 case 'browser':
 try{await api('browser',i)}catch(error){toast(error.message)}
 return
 case 'directRetry':{
 const job=(await api('list')).find(job=>job.id===i)
 if(!job||modal.open)return
 popup('<h2>Use direct link</h2><p>Enter a download URL for '+esc(job.name)+'.</p>'+
 '<form id="directRetryForm"><label for="directRetryUrl">Download URL</label> '+
 '<input id="directRetryUrl" type="url" placeholder="https://…" required> '+
 '<button type="submit">Download</button><p id="directRetryError" role="status"></p></form>')
 const form=$('#directRetryForm'),field=$('#directRetryUrl'),message=$('#directRetryError')
 field.focus()
 form.onsubmit=async event=>{
 event.preventDefault()
 const submit=form.querySelector('button')
 submit.disabled=true
 try{await api('retryDirect',i,field.value);if(form.isConnected)modal.close();jobs()}
 catch(error){message.textContent=error.message;submit.disabled=false}
 }
 return
 }
 case 'retryCloud':{const j=(await api('list')).find(j=>j.id===i);if(!j)return;return void toCloud([{game:gameFor({key:j.gameKey,name:j.name}),name:j.name,run:()=>api('retryCloud',i)}])}
 case 'copyPassword':
 try{await navigator.clipboard.writeText(b.previousElementSibling.textContent);toast('Password copied')}
 catch{toast('Couldn’t copy. Select the password to copy it manually.')}
 return
 case 'retryAbout':return showAbout(selected)
 case 'igdbConfig':await $('#settings').onclick();$('#igdbClientId')?.focus();return
 case 'igdbSetup':return api('open','https://dev.twitch.tv/console/apps')
 case 'igdbSync':{
 if(!igdbConnected)return toast('Connect IGDB in Connections first')
 if(igdbProgress)return
 const known=[...games.filter(game=>!game.metadataOnly),...igdbRows]
 const names=[...new Set(collections.flatMap(collection=>collection[2]).filter(name=>!findTitle(known,name)))]
 if(!names.length)return toast('Every collection game already has artwork')
 const progress=text=>{igdbProgress=text;const button=$('[data-a=igdbSync]');if(button){button.disabled=!!text;button.textContent=text||'Sync collections'}}
 let found=0,done=0
 try{
  for(;done<names.length;done+=5){
   progress('Syncing '+done+' / '+names.length)
   const rows=await api('igdbSearch',names.slice(done,done+5)),merged=new Map(igdbRows.map(game=>[game.titleId,game]))
   for(const game of rows)merged.set(game.titleId,{...game,aliases:[...new Set([...(merged.get(game.titleId)?.aliases||[]),...game.aliases])]})
   igdbRows=[...merged.values()];localStorage.igdbRows=JSON.stringify(igdbRows);found+=rows.length
  }
  toast('Matched '+found+' of '+names.length+' titles on IGDB'+(found<names.length?' · '+(names.length-found)+' not found':''))
 }catch(error){toast(error.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')+(done?' · '+found+' titles saved so far':''))}
 finally{progress('');if(found)rebuild()}
 return
 }
 case 'igdbDisconnect':{
 await api('igdbDisconnect');igdbConnected=false
 $('#igdbState').textContent='Disconnected · cached metadata remains available'
 b.hidden=true
 return
 }
 case 'igdbConnect':{
 const id=$('#igdbClientId'),secret=$('#igdbClientSecret'),status=$('#igdbState')
 if(!id.value.trim()||!secret.value.trim()){status.textContent='Enter both IGDB credentials';return}
 b.disabled=true;b.textContent='Checking…';id.disabled=true;secret.disabled=true
 try{
  const result=await api('igdbConnect',id.value,secret.value)
  igdbConnected=true;secret.value='';if(view==='Game')showAbout(selected);status.textContent=result.saved?'Connected · credentials encrypted on this device':'Connected this session · secure storage unavailable'
  b.closest('section').querySelector('[data-a=igdbDisconnect]').hidden=false
  if(view==='Sources')render()
 }catch(error){status.textContent=error.message}
 finally{id.disabled=false;secret.disabled=false;b.disabled=false;b.textContent='Save IGDB credentials'}
 return
 }
 case 'unpack':{
 b.disabled=true
 return unpackFromQueue(i)
 }
 case 'dockHide':dockHidden.add(i);return dockTick()
 case 'dismissProspero':dismissedProspero.add(i);localStorage.dismissedProspero=JSON.stringify([...dismissedProspero]);return jobs()
 case 'run':case 'rerun':
 b.disabled=true
 try{
  const payload=(await api('list')).find(job=>job.id===i)?.name==='Relay-PS5.elf'
  if(await api('run',i,localStorage.addr)){
   if(payload)addRelayTile(localStorage.addr||'')
   toast('Started on your PS5')
  }
 }finally{b.disabled=false}
 dockTick();return jobs()
 case 'brewGroup':homebrewGroup=i;recompDetailOpen=false;break
 case 'recompDetail':homebrewGroup='Recomps';recompDetailOpen=i;window.scrollTo(0,0);break
 case 'recompDirectory':return api('open','https://recompstore.com/games')
 case 'recompChoose':{
 const port=recompPorts.find(p=>p.repo===i)
 if(!port)return
 let choice
 try{choice=await api('chooseRecompRom',port.titleId)}catch(e){toast(e.message);return}
 if(choice){recompSelections.set(i,choice);toast('Verified '+port.revision+' ROM')}
 break
 }
 case 'recompSend':
 b.disabled=true
 try{if(await api('send',i,localStorage.addr,localStorage.dest||'/data'))go('Downloads')}finally{b.disabled=false}
 return
 case 'recompClear':recompSelections.delete(i);break
 case 'brewPage':return api('open','https://github.com/'+i)
 case 'brewGet':{
 const project=homebrewRows.find(p=>p.repo===i)||toolCatalog.find(p=>p.repo===i)||recompPorts.find(p=>p.repo===i)
 if(!project)return
 const label=b.innerHTML
 b.disabled=true;b.textContent='Checking…'
 try{
 const release=await api('homebrewRelease',i)
 if(!b.isConnected)return
 if(!release)return popup('<h2>'+esc(project.title)+'</h2><p>This project has no ready-made download yet.</p>'+btn('Open on GitHub ↗','brewPage',i))
 brewFiles={project,assets:release.assets}
 const files=release.assets.map((f,n)=>row(f.name,'<small>'+esc(f.kind)+' · '+size(f.size)+'</small>'+btn('Download','brewFile',n))).join('')
 popup('<h2>'+esc(project.title)+'</h2><p>'+esc(release.tag)+' · '+new Date(release.date).toLocaleDateString()+(release.early?' · Early release':'')+'. Check the project page for supported firmware before you install.</p><div class="brewFiles">'+files+'</div>'+btn('Project page ↗','brewPage',i))
 }finally{b.disabled=false;b.innerHTML=label}
 return
 }
 case 'brewFile':{
 const file=brewFiles.assets[i]
 b.disabled=true
 await api('add',file.url,[],'gh:'+brewFiles.project.repo)
 modal.close();return go('Downloads')
 }
 case 'extract':{const password=$('#password').value;$('#password').value='';modal.close();const work=api('unpack',i,password);jobs();dockTick();const result=await work;jobs();if(result?.needsPassword&&!modal.open)askPassword(i,true);return}
 case 'copyDonation':{
 const addresses=await api('donations')
 if(!['BTC','ETH','SOL'].includes(i)||!addresses[i])return
 try{await navigator.clipboard.writeText(addresses[i]);toast(i+' address copied')}
 catch{toast('Copy failed. Select the address to copy it manually.')}
 return
 }
 case 'torReferral':{
 const url=await api('referral')
 if(url)return api('open',url)
 return
 }
 case 'disconnect':await api('disconnect');torConnected=false;cloud=[];cloudState='';if(view==='TorBox')render();return $('#settings').onclick()
 case 'saveKey':{
 const field=$('#key'),status=$('#torstate')
 if(!field.value.trim()){field.focus();status.textContent='Enter your API key first';return}
 b.disabled=true;b.textContent='Checking…';field.disabled=true
 try{
 const result=await api('connect',field.value)
 torConnected=true;field.value='';cloud=[];cloudState=''
 if(view==='TorBox'){render();loadCloud()}
 status.textContent=result.saved?'Verified · Key saved on this device':'Verified · Session only · Secure storage unavailable'
 field.closest('section').querySelector('[data-a=disconnect]').hidden=false
 }catch{status.textContent='Could not save. Check your key, network and secure storage.'}
 finally{field.disabled=false;b.disabled=false;b.textContent='Save key'}
 return
 }
 case 'doctor':{
 const report=await api('diagnose',i)
 popup('<h2>Transfer Doctor</h2><p>Read-only checks for this transfer.</p>'+report.checks.map(c=>'<section class="connection"><b>'+esc(c.title)+'</b><p>'+esc(c.detail)+'</p></section>').join('')+btn('Copy diagnostic report','copyDoctor'))
 doctorReport=report
 return
 }
 case 'copyDoctor':
 try{await navigator.clipboard.writeText(JSON.stringify(doctorReport,null,2));toast('Diagnostic report copied')}
 catch{toast('Could not copy report')}
 return
 case 'moveUp':case 'moveDown':
 await api('moveWaiting',i,a==='moveUp'?-1:1);return jobs()
 case 'notifications':{
 const p=await api('preferences')
 const next=await api('setNotifications',!p.notifications)
 b.textContent='Desktop notifications · '+(next.notifications?'On':'Off')
 return
 }
 case 'pause':await api('toggle',i);return jobs()
 case 'show':return api('show',i)
 case 'switchDirect':
 b.disabled=true
 try{await api('switchDirect',i)}finally{b.disabled=false}
 dockTick();return jobs()
 case 'lineMove':await api('lineMove',i,Number(b.dataset.step));return jobs()
 case 'lineAgain':case 'lineRemove':await api(a,i);if(a==='lineRemove')toast('Removed from the queue. It is still in TorBox.');dockTick();return jobs()
 case 'resumeConsole':
 b.disabled=true;b.textContent='Resuming'
 try{await api('resumeConsole',i)}finally{b.disabled=false;b.textContent='Resume'}
 dockTick();return jobs()
 case 'cancelStream':
 b.disabled=true
 try{await api('cancelStream',i)}finally{b.disabled=false}
 dockTick();return jobs()
 case 'retryPCStream':
 b.disabled=true
 try{await api('retryPCStream',i)}finally{b.disabled=false}
 dockTick();return jobs()
 case 'choosePackage':{
 try{
 const packages=await api('packageChoices',i)
 if(!packages.length)return toast('No installable package was found in this archive.')
 if(modal.open)return
 const original=choice=>choice.split('/').slice(0,-1).some(dir=>/^original files\b/i.test(dir))
 const rootPackages=packages.filter(p=>!p.choice.includes('/'))
 const likelyMain=rootPackages.length===1&&packages.length>1&&
 packages.every(p=>p===rootPackages[0]||original(p.choice))&&
 !/\b(?:patch|update|dlc)\b/i.test(rootPackages[0].choice)?rootPackages[0]:null
 const options=packages.map(p=>{
 const parts=p.choice.split('/'),name=parts.pop(),folder=parts.join('/')
 const label=p===likelyMain?'Likely main package':original(p.choice)?'Original package':'Package'
 return '<label class="archiveChoice"><input type="radio" name="archivePackage" value="'+esc(p.choice)+'" required>'+
 '<span><span class="archiveChoiceLabel">'+esc(label)+'</span><strong>'+esc(name)+'</strong>'+
 (folder?'<small>'+esc(folder)+'</small>':'')+'</span><small class="archiveChoiceSize">'+size(p.bytes)+'</small></label>'
 }).join('')
 popup('<h2 id="packagePickerTitle">Choose package to install</h2><form id="packagePicker">'+
 '<fieldset aria-labelledby="packagePickerTitle">'+options+'</fieldset>'+
 '<button type="submit" disabled>Continue</button></form>')
 const picker=$('#packagePicker'),submit=picker.querySelector('[type=submit]')
 picker.querySelector('input').focus()
 picker.onchange=()=>{submit.disabled=!picker.elements.archivePackage.value}
 picker.onsubmit=async event=>{
 event.preventDefault()
 const choice=new FormData(picker).get('archivePackage')
 if(!choice)return
 modal.close()
 try{await api('send',i,localStorage.addr,localStorage.dest||'/data',choice)}
 catch(error){toast(error.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,''))}
 dockTick();jobs()
 }
 }catch(error){toast(error.message)}
 return
 }
 case 'send':case 'resend':
 b.disabled=true
 try{if(await api('send',i,localStorage.addr,localStorage.dest||'/data')==='queued')toast('Added to the install queue')}finally{b.disabled=false}
 dockTick();return jobs()
 case 'clear':await api('clear',i);return jobs()
 case 'erase':if(await api('erase',i)){toast('Deleted from this PC');if(view==='Library'){refreshLibrary();return reviewStorage()}}return jobs()
 case 'profileSave':{
 try{
 const p=await api('validateProfile',{name:$('#profileName').value,addr:$('#addr').value,dest:$('#dest').value})
 const list=relayConsoleProfiles().filter(x=>x.name!==p.name);list.push(p)
 localStorage.consoleProfiles=JSON.stringify(list);renderProfiles(p.name)
 $('#profileStatus').textContent='Profile saved'
 }catch(e){$('#profileStatus').textContent=e.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')}
 return
 }
 case 'profileUse':{
 const p=relayConsoleProfiles().find(x=>x.name===$('#profileSelect').value)
 if(!p)return
 $('#addr').value=p.addr;$('#dest').value=p.dest
 modal.querySelector('[data-a=config]').click()
 $('#profileStatus').textContent='Profile selected'
 return
 }
 case 'profileRemove':{
 const name=$('#profileSelect').value
 localStorage.consoleProfiles=JSON.stringify(relayConsoleProfiles().filter(x=>x.name!==name))
 renderProfiles();$('#profileStatus').textContent='Profile removed'
 return
 }
 case 'pairConsole':return pairConsole()
 case 'config':localStorage.addr=$('#addr').value.trim();localStorage.dest=$('#dest').value.trim();consoleTitles.clear();drives=[];refreshLibrary();$('#consoleSaved').textContent='Console settings saved';return
 }
 render()
}
// Pairing codes are entered only in this transient dialog and are never saved.
const pairDialog=document.createElement('dialog')
pairDialog.id='pairPrompt'
pairDialog.setAttribute('aria-labelledby','pairTitle')
pairDialog.innerHTML='<div class="promptLabel"><i aria-hidden="true"></i> PS5 CONNECTION</div><h2 id="pairTitle">Pair console</h2><form><div class="promptDetails"><p id="pairHelp">Enter the six digits shown on your PS5.</p></div><input aria-label="Six digit pairing code" inputmode="numeric" autocomplete="off" maxlength="6" required pattern="[0-9]{6}"><p role="status" id="pairError"></p><div class="promptActions"><button type="button" id="pairCancel">Cancel</button><button class="primary" type="submit">Pair console</button></div></form>'
document.body.append(pairDialog)
let pairingAddr=null,pairAccepted=false
async function pairConsole(){
 const addr=$('#addr').value.trim(),notice=$('#consoleSaved')
 if(!addr){notice.textContent='Enter and save your console IP first';return}
 const button=modal.querySelector('[data-a=pairConsole]')
 button.disabled=true
 try{
 const result=await api('pairing','start',addr)
 if(result.state==='accepted'){notice.textContent='Console already paired';return}
 if(result.state!=='code'){
 notice.textContent='Pairing unavailable · '+result.state+'. Check the console pairing window and try again.';return
 }
 pairingAddr=addr;pairAccepted=false
 $('#pairHelp').textContent='Enter the six digits shown on '+(result.console_name||'your PS5')+'.'
 $('#pairError').textContent=''
 pairDialog.querySelector('input').value=''
 pairDialog.showModal()
 }catch(e){notice.textContent='Could not start pairing. Check the console connection.'}
 finally{button.disabled=false}
}
pairDialog.querySelector('form').onsubmit=async e=>{
 e.preventDefault()
 const button=pairDialog.querySelector('[type=submit]')
 button.disabled=true
 try{
 const result=await api('pairing','confirm',pairingAddr,pairDialog.querySelector('input').value)
 if(result.state==='accepted'){
 pairAccepted=true;pairDialog.close()
 if($('#consoleSaved'))$('#consoleSaved').textContent='Console paired'
 }else{
 $('#pairError').textContent=result.state==='wrong_code'?'Code did not match. Enter the new code shown on the PS5.':'Pairing '+result.state+'. Close and try again.'
 pairDialog.querySelector('input').value=''
 }
 }catch{$('#pairError').textContent='Could not confirm pairing. Try again.'}
 finally{button.disabled=false}
}
$('#pairCancel').onclick=()=>pairDialog.close()
pairDialog.onclose=()=>{
 const addr=pairingAddr;pairingAddr=null
 pairDialog.querySelector('input').value=''
 if(addr&&!pairAccepted)api('pairing','cancel',addr).catch(()=>{})
}
function relayConsoleProfiles(){
 try{return JSON.parse(localStorage.consoleProfiles||'[]').filter(p=>p&&typeof p.name==='string'&&typeof p.addr==='string'&&typeof p.dest==='string')}
 catch{return []}
}
function renderProfiles(selectedName){
 const el=$('#profileSelect')
 if(!el)return
 const list=relayConsoleProfiles()
 el.innerHTML=list.length?list.map(p=>'<option value="'+esc(p.name)+'">'+esc(p.name)+' · '+esc(p.addr)+'</option>').join(''):'<option value="">No saved profiles</option>'
 if(selectedName)el.value=selectedName
 for(const a of ['profileUse','profileRemove'])modal.querySelector('[data-a='+a+']').disabled=!list.length
}
$('#settings').onclick=async()=>{
 popup('<h2>Connections</h2><section class="connection" id="torboxConnection"><label for="key">TorBox API key</label><div><input id="key" type="password" autocomplete="off" placeholder="Paste API key">'+btn('Save key','saveKey')+'</div><small role="status" id="torstate"></small>'+btn('Disconnect TorBox','disconnect')+'<div id="torReferral" hidden><small>Relay may earn TorBox subscription time if you use this referral link.</small>'+btn('Open referral page ↗','torReferral')+'</div></section><section class="connection" id="supportConnection"><details id="donationPanel"><summary>Support Relay</summary><p>Optional donations help support development. Check the network before sending.</p><div id="donationAddresses"></div></details></section><section class="connection" id="igdbConnection"><label for="igdbClientId">Optional IGDB enrichment</label><p>Adds cover art, genres and summaries when a catalog is missing them. Relay works without it. Requires a Twitch Developer app.</p><div><input id="igdbClientId" autocomplete="off" placeholder="Twitch Developer Client ID"><input id="igdbClientSecret" type="password" autocomplete="off" placeholder="Client Secret">'+btn('Save IGDB credentials','igdbConnect')+'</div><small role="status" id="igdbState">Create a confidential app in the Twitch Developer Console. Credentials are encrypted on this device when secure storage is available.</small><small>Game data and artwork from IGDB.com.</small>'+btn('Open Developer Console','igdbSetup')+btn('Disconnect IGDB','igdbDisconnect')+'</section><section class="connection" id="consoleConnection"><label for="addr">PS5 engine</label><small id="engine">Checking engine…</small><div><input id="addr" placeholder="Console IP" value="'+esc(localStorage.addr)+'"><input aria-label="Destination" id="dest" value="'+esc(localStorage.dest||'/data')+'">'+btn('Save console','config')+'</div><div id="pairControls" hidden>'+btn('Pair console','pairConsole')+'</div><small role="status" id="consoleSaved"></small></section><section class="connection" id="prosperoConnection"><b>Relay PS5</b><p>Downloads and installs run on your PS5. Start it, keep it starting, or see what it is doing.</p>'+btn('Set up','installProspero')+btn('Open Relay PS5','prospero')+'</section><section class="connection"><b>Relay setup</b><p>Review the setup guide and connection checks.</p>'+btn('Open setup guide','openOnboarding')+'</section><section class="connection" id="profilesConnection"><b>Console profiles</b><p>Save the current console IP and destination under a name.</p><div><input id="profileName" placeholder="Profile name" maxlength="48">'+btn('Save profile','profileSave')+'</div><div><select id="profileSelect" aria-label="Saved console profiles"></select>'+btn('Use profile','profileUse')+btn('Remove profile','profileRemove')+'</div><small id="profileStatus" role="status"></small></section><section class="connection" id="notificationsConnection"><b>Notifications</b>'+btn('Desktop notifications','notifications')+'</section><section class="connection" id="noticeConnection"><b>Copyright and sources</b><p>'+NOTICE+'</p></section><small id="desktopInfo"></small>')
 const connectionPanel=$('#consoleConnection')
 renderProfiles()
 const pref=await api('preferences')
 if(!connectionPanel.isConnected)return
 const notificationButton=modal.querySelector('[data-a=notifications]')
 if(notificationButton)notificationButton.textContent='Desktop notifications · '+(pref.notifications?'On':'Off')
 const infoLine=$('#desktopInfo')
 api('desktop').then(d=>{infoLine.textContent='RELAY '+d.version+' · '+d.status+(d.tray?' · Tray active':'')})
 const status=$('#engine'),torstate=$('#torstate'),disconnect=modal.querySelector('[data-a=disconnect]')
 disconnect.hidden=true
 $('#key').onkeydown=e=>{if(e.key==='Enter')modal.querySelector('[data-a=saveKey]').click()}
 const donations=await api('donations')
 if(!connectionPanel.isConnected)return
 const networks={BTC:'Bitcoin mainnet',ETH:'Ethereum mainnet',SOL:'Solana mainnet'}
 const panel=$('#donationAddresses')
 if(panel)panel.innerHTML=Object.entries(networks).filter(([symbol])=>typeof donations[symbol]==='string'&&donations[symbol]).map(([symbol,network])=>'<div class="donationAddress"><small>'+esc(symbol+' · '+network)+'</small><code>'+esc(donations[symbol])+'</code>'+btn('Copy '+symbol,'copyDonation',symbol)+'</div>').join('')
 const referral=await api('referral')
 if(!connectionPanel.isConnected)return
 if(referral&&$('#torReferral'))$('#torReferral').hidden=false
 const info=await api('connection')
 if(!connectionPanel.isConnected)return
 disconnect.hidden=!info.connected
 torstate.textContent=info.saved?'Key saved on this device':info.connected?'Connected for this session':info.secure?'Encrypted on this device after verification':'Session only · Secure storage unavailable'
 const meta=await api('igdbStatus')
 if(!connectionPanel.isConnected)return
 igdbConnected=meta.connected
 $('#igdbClientId').value=meta.clientId||''
 $('#igdbState').textContent=meta.connected?(meta.saved?'Connected · credentials encrypted on this device':'Connected this session · secure storage unavailable'):'Create a confidential app in the Twitch Developer Console. Credentials are encrypted on this device when secure storage is available.'
 modal.querySelector('[data-a=igdbDisconnect]').hidden=!meta.connected
 try{
 const result=await api('engine')
 if(!connectionPanel.isConnected)return
 status.textContent='ONLINE · '+(result.mode==='managed'?'RELAY ENGINE':'EXTERNAL ENGINE')+' · '+result.version+' · '+result.count+' QUEUE ITEMS'
 if($('#pairControls'))$('#pairControls').hidden=result.mode!=='managed'
 if(typeof result.addr==='string'&&status.isConnected&&!$('#addr').value)$('#addr').value=result.addr
 }catch{const info=await api('engineStatus').catch(()=>null);status.textContent=info?.mode==='managed'?(info.problem||'RELAY ENGINE OFFLINE · RESTART RELAY'):'OFFLINE · START PS5UPLOAD'}
}
q.oninput=()=>{if(!['Library','Homebrew','Tools'].includes(view))view='Discover';limit=36;window.scrollTo(0,0);render()}
document.onkeydown=e=>{if(e.key==='/'&&!modal.open&&!['INPUT','TEXTAREA'].includes(e.target.tagName)){e.preventDefault();q.focus()}}
sources=sources.filter(s=>s.url)
api('igdbStatus').then(meta=>{igdbConnected=meta.connected;if(view==='Sources')render()}).catch(()=>{})
render();init();loadHomebrew();api('connection').then(c=>{torConnected=!!c.connected;if(c.connected)loadCloud();else if(view==='TorBox')render()})

modal.addEventListener('close',()=>{if(view==='Game')suggest()})

new ResizeObserver(()=>document.documentElement.style.setProperty('--header',$('header').offsetHeight+'px')).observe($('header'))
