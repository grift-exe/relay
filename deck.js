let profiles=[],deckHost='',deckData=JSON.parse(localStorage.deck||'{}'),openTile,dragIndex,barTimer,deckRun=0
let toolCatalog=[],toolCategory='All'
const toolPins=JSON.parse(localStorage.deckToolPins||'{}')
function pinnedTools(){
 return toolPins['host:'+deckHost]??=[]
}
function toolDashboard(p){
 if(!deckHost||!p.port)return null
 const url=consoleURL(deckHost,p.port)
 return {name:p.title,url,icon:p.icon,accent:p.port===6160?'Mint':'Orange'}
}
function toolCards(){
 return pinnedTools().map(repo=>{
 const p=toolCatalog.find(item=>item.repo===repo)
 if(!p)return ''
 return '<div class="tile" data-accent="Mono"><button class="launch" data-a="brewGet" data-i="'+esc(repo)+'">'+glyph(p.icon)+'<small>Release files</small><b>'+esc(p.title)+'</b><span>'+esc(repo.split('/')[0])+'</span></button>'+deckBtn('Unpin','unpinTool',repo)+'</div>'
 }).join('')
}
function renderTools(){
 const categories=['All',...new Set(toolCatalog.map(p=>p.category))]
 const words=q.value.trim().toLowerCase().split(/\s+/)
 const shown=toolCatalog.filter(p=>(toolCategory==='All'||p.category===toolCategory)&&words.every(w=>[p.title,p.repo,p.about,p.category].join(' ').toLowerCase().includes(w)))
 main.innerHTML='<div class="toolPage">'+btn('← Deck','go','Deck')+'<h1>Tools &amp; payloads</h1><small>RELAY PICKS · '+esc(deckHost||'LOCAL SERVICES')+'</small>'+
 '<p>Hand-picked from Homebrew. Add a dashboard for a running service or pin a shortcut to release files. Check the project and firmware before installing.</p>'+
 '<div class="libraryTabs">'+categories.map(c=>'<button data-deck="toolCategory" aria-pressed="'+(c===toolCategory)+'" data-id="'+esc(c)+'">'+esc(c)+'</button>').join('')+'</div>'+
 '<div class="brews">'+shown.map(p=>{
 const dashboard=toolDashboard(p)
 const added=dashboard?tiles().some(t=>new URL(t.url).origin===new URL(dashboard.url).origin):pinnedTools().includes(p.repo)
 const action=p.port&&!dashboard?'<small>Select a console in Deck</small>':dashboard&&added?'<small>✓ In Deck</small>':deckBtn(dashboard?'Add dashboard':added?'Unpin':'Pin to Deck',added?'unpinTool':'addTool',p.repo)
 return '<div class="brew"><div class="toolHeading">'+glyph(p.icon)+'<div><b>'+esc(p.title)+'</b><small>'+esc(p.category)+(p.port?' · '+p.port:'')+'</small></div></div><p>'+esc(p.about)+'</p><div class="toolActions">'+action+btn('Releases','brewGet',p.repo)+'</div>'+btn(esc(p.repo)+' ↗','brewPage',p.repo)+'</div>'
 }).join('')+'</div>'+(shown.length?'':'<p>No matching tools. Try another category or search.</p>')+'</div>'
}
function defaultTiles(host){
 return [
 {name:'PS5Upload',icon:'Console',url:'http://127.0.0.1:19113/'},
 ...(host?[{name:'Web Server',icon:'Web',url:consoleURL(host,8080)}]:[])
 ]
}
function tiles(){return deckData['host:'+deckHost]??=defaultTiles(deckHost)}
function consoleURL(host,port,secure=false){
 return (secure?'https':'http')+'://'+(host.includes(':')?'['+host+']':host)+':'+port+'/'
}
function persistDeck(){localStorage.deck=JSON.stringify(deckData);renderDeck()}
async function loadDeck(){
 const run=++deckRun
 const [detected,tools]=await Promise.all([api('deckProfiles').catch(()=>[]),api('deckTools')])
 if(run!==deckRun)return
 profiles=detected;toolCatalog=tools
 const configured=/^[0-9a-f:.]+$/i.test(localStorage.addr||'')?localStorage.addr:''
 const manual=[configured,...JSON.parse(localStorage.extraHosts||'[]'),...Object.keys(deckData).map(k=>k.slice(5))]

 for(const host of manual)if(host&&!profiles.some(p=>p.host===host))profiles.push({host,name:'PS5'})
 deckHost=localStorage.deckHost===''?'':profiles.find(p=>p.host===localStorage.deckHost)?.host||configured||profiles.find(p=>p.primary)?.host||profiles[0]?.host||''
 if(view==='Deck'&&!modal.open&&!openTile)renderDeck()
 if(view==='Tools')renderTools()
}
function renderDeck(){
 if(view!=='Deck')return
 const selector=profiles.map(p=>'<option value="'+esc(p.host)+'" '+(p.host===deckHost?'selected':'')+'>'+esc(p.name+' · '+p.host)+'</option>').join('')
 main.innerHTML='<div class="deckHead"><h1>Deck</h1><select id="deckHost" aria-label="Console">'+(selector||'')+'<option value="" '+(!deckHost?'selected':'')+'>Local services</option>'+'</select>'+deckBtn('+ Console','host')+deckBtn('Refresh','refresh')+'</div>'+
 '<div class="deckIntro"><small>▰ &nbsp; DASHBOARDS</small><span>Drag to reorder · Esc to return</span></div>'+
 '<div class="tiles">'+tiles().map((t,i)=>'<div class="tile" data-accent="'+(accents.includes(t.accent)?t.accent:'Orange')+'" draggable="true" data-slot="'+i+'"><button class="launch" data-deck="open" data-id="'+i+'">'+glyph(t.icon)+'<small>Checking</small><b>'+esc(t.name)+'</b><span>'+esc(new URL(t.url).host)+'</span></button>'+deckBtn('•••','edit',i)+'</div>').join('')+
 toolCards()+'<button class="toolTile" data-deck="tools">'+glyph('Tools')+'<small>RELAY PICKS</small><b>Browse tools</b><span>Utilities &amp; payloads</span></button>'+
 '<button class="addTile" data-deck="edit" data-id="-1">'+glyph('Add')+'Add dashboard</button></div><div id="suggested"></div>'
 probeDeck()
 if(deckHost)discoverDeck()
}
let detectedTiles=[],discoveryRun=0
const hiddenAutoTiles=JSON.parse(localStorage.deckHiddenAutoTiles||'{}')
function addRelayTile(host){
 if(!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(host)||hiddenAutoTiles[host])return false
 const url=consoleURL(host,8135),origin=new URL(url).origin
 const target=deckData['host:'+host]??=defaultTiles(host)
 if(target.some(t=>new URL(t.url).origin===origin))return false
 target.push({name:'Relay PS5',url,icon:'Console',accent:'Orange',auto:'relay-ps5'})
 persistDeck()
 return true
}
async function discoverDeck(){
 const box=$('#suggested'),host=deckHost
 if(!host||!box||view!=='Deck'||openTile)return
 const run=++discoveryRun
 if(!box.hasChildNodes())box.innerHTML='<p>Looking for dashboards on this PS5…</p>'
 const records=await api('deckServices',host).catch(()=>[])
 if(!box.isConnected||host!==deckHost||run!==discoveryRun)return
 const relay=records.find(r=>r.name==='Relay PS5'&&r.port===8135&&r.verified)
 if(relay&&addRelayTile(host))return
 const seen=new Set(tiles().map(t=>new URL(t.url).origin))
 const found=[]
 for(const r of records){
 const url=consoleURL(host,r.port,r.secure),origin=new URL(url).origin
 if(seen.has(origin))continue
 seen.add(origin)
 found.push({name:r.name,url,icon:r.icon||'Web',accent:r.accent||'Mono',verified:r.verified})
 }
 const html=found.length?'<div class="deckIntro"><small>DETECTED ON PS5 · '+found.length+'</small><span>Open directly or pin to dashboards</span></div><div class="tiles">'+found.map((t,i)=>
 '<div class="tile" data-accent="'+t.accent+'"><button class="launch" data-deck="detected" data-id="'+i+'">'+glyph(t.icon)+
 (t.verified?'<small class="online">Online</small>':'<small>Advertised</small>')+'<b>'+esc(t.name)+'</b><span>'+esc(new URL(t.url).host)+'</span></button>'+deckBtn('Pin','pin',i)+'</div>').join('')+'</div>':'<p>No additional dashboards detected.</p>'
 detectedTiles=found
 if(box.dataset.last!==html){box.innerHTML=html;box.dataset.last=html}
}
function deckBtn(text,action,id=''){
 return '<button aria-label="'+(text==='•••'?'Edit dashboard':esc(text))+'" data-deck="'+action+'" data-id="'+id+'">'+esc(text)+'</button>'
}
function probeDeck(){
 if(openTile||view!=='Deck')return
 document.querySelectorAll('.tile[data-slot]').forEach(async (card,i)=>{
 const indicator=card.querySelector('small')
 const state=await api('deckCheck',tiles()[i].url)
 indicator.textContent=state
 indicator.className=state.toLowerCase()
 })
}
setInterval(()=>{if(!document.hidden&&view==='Deck'&&!openTile&&!modal.open){probeDeck();discoverDeck()}},30000)
function editTile(index,initial){
 const t=initial||tiles()[index]||{name:'',icon:'Web',url:''}
 let selectedIcon=iconNames.includes(t.icon)?t.icon:'Web'
 let accent=accents.includes(t.accent)?t.accent:index<0?'Mono':'Orange'
 let category='All'
 popup(`<h2>${index<0?'Add dashboard':'Edit dashboard'}</h2>
 <form id="tileForm">
 <div class="tileSettings">
 <div class="previewCard"><div class="launch"></div></div>
 <label>Name<input id="tileName" required maxlength="48" value="${esc(t.name)}" placeholder="File manager"></label>
 <label>Port, port/path or full URL<input id="tileURL" required value="${esc(t.url)}" placeholder="8080 or https://server.local/"></label>
 <p>${esc(deckHost?'Ports use '+deckHost:'Use a full URL or add a console first.')}</p>
 <div class="accentHeading">Accent <span id="accentName"></span></div>
 <div id="swatches">${accents.map(a=>'<button type="button" aria-label="'+a+'" title="'+a+'" data-accent="'+a+'"></button>').join('')}</div>
 </div>
 <div class="picker">
 <input type="search" id="iconQuery" aria-label="Search icons" placeholder="Search 39 icons">
 <div id="categories">${Object.keys(groups).map(c=>'<button type="button">'+c+'</button>').join('')}</div>
 <div class="glyphs"></div>
 </div>
 <footer>${index>=0?deckBtn('Open in browser','browser',index)+deckBtn('Remove','remove',index):''}<button class="primary">Save dashboard</button></footer></form>`)
 const form=$('#tileForm'),grid=form.querySelector('.glyphs'),preview=form.querySelector('.previewCard')
 for(const b of form.querySelectorAll('[data-deck]'))b.type='button'
 function update(){
 const address=$('#tileURL').value.trim()
 let host=address
 try{host=new URL(address).host}catch{if(deckHost&&/^\d/.test(address))host=deckHost+':'+address.split('/')[0]}
 preview.dataset.accent=accent
 preview.firstElementChild.innerHTML=glyph(selectedIcon)+'<small>Preview</small><b>'+esc($('#tileName').value.trim()||selectedIcon)+'</b><span>'+esc(host||deckHost||'Dashboard address')+'</span>'
 $('#accentName').textContent=accent
 for(const b of form.querySelectorAll('#swatches button'))b.setAttribute('aria-pressed',b.dataset.accent===accent)
 for(const b of grid.querySelectorAll('button'))b.setAttribute('aria-pressed',b.dataset.icon===selectedIcon)
 }
 function draw(){
 const query=$('#iconQuery').value.toLowerCase().trim()
 const names=groups[category].filter(n=>(n+' '+(aliases[n]||'')).toLowerCase().includes(query))
 for(const b of form.querySelectorAll('#categories button'))b.setAttribute('aria-pressed',b.textContent===category)
 grid.innerHTML=names.map(n=>'<button type="button" data-icon="'+n+'">'+glyph(n)+'<span>'+n+'</span></button>').join('')||'<p>No icons found</p>'
 grid.scrollTop=0
 update()
 }
 $('#tileName').oninput=$('#tileURL').oninput=update
 $('#iconQuery').oninput=()=>{category='All';draw()}
 $('#iconQuery').onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();grid.querySelector('button')?.click()}}
 $('#categories').onclick=e=>{if(e.target.tagName==='BUTTON'){category=e.target.textContent;$('#iconQuery').value='';draw()}}
 $('#swatches').onclick=e=>{if(e.target.dataset.accent){accent=e.target.dataset.accent;update()}}
 grid.onclick=e=>{const b=e.target.closest('button');if(b){selectedIcon=b.dataset.icon;update()}}
 draw()
 if(index>=0)grid.querySelector('[aria-pressed=true]')?.scrollIntoView({block:'nearest'})
 $('#tileForm').onsubmit=e=>{
 e.preventDefault()
 const name=$('#tileName').value.trim(),input=$('#tileURL').value.trim()
 try{
 const short=input.match(/^(\d{1,5})(\/.*)?$/)
 if(short&&(!deckHost||!Number(short[1])))throw Error()
 const url=new URL(short?consoleURL(deckHost,short[1])+input.slice(short[1].length+1):input)
 if(!name||!['http:','https:'].includes(url.protocol)||url.username||url.password)throw Error()
 tiles()[index<0?tiles().length:index]={name,url:url.href,icon:selectedIcon,accent}
 modal.close();persistDeck()
 }catch{toast('Enter a name and valid dashboard address without credentials.')}
 }
}
function selectHost(host){
 deckHost=localStorage.deckHost=host
 persistDeck()
}
document.addEventListener('change',e=>{if(e.target.id==='deckHost')selectHost(e.target.value)})
document.addEventListener('dragstart',e=>{
 const tile=e.target.closest('.tile[data-slot]')
 if(tile){dragIndex=Number(tile.dataset.slot);e.dataTransfer.setData('text/plain',String(dragIndex))}
})
document.addEventListener('dragend',()=>dragIndex=undefined)
document.addEventListener('dragover',e=>{if(dragIndex!=null&&e.target.closest('.tile[data-slot]'))e.preventDefault()})
document.addEventListener('drop',e=>{
 const slot=e.target.closest('.tile[data-slot]')
 if(!slot||dragIndex==null)return
 e.preventDefault()
 const list=tiles()
 list.splice(Number(slot.dataset.slot),0,list.splice(dragIndex,1)[0])
 dragIndex=undefined;persistDeck()
})
function closeBar(){
 clearTimeout(barTimer);openTile=null
 $('#deckBar')?.remove();document.body.classList.remove('watching')
}
function toolbar(t){
 openTile=t
 const bar=document.createElement('div')
 bar.id='deckBar'
 bar.innerHTML=deckBtn('← Deck','close')+'<b>'+esc(t.name)+'</b><span>'+esc(new URL(t.url).host)+'</span>'+deckBtn('Refresh','reload')+deckBtn('Fullscreen','fullscreen')+deckBtn('Browser ↗','external')
 document.body.append(bar);document.body.classList.add('watching')
 function hide(){
 if(!bar.isConnected)return
 bar.classList.add('hiddenBar');api('deckControl','bar',false)
 }
 bar.onmouseenter=()=>{clearTimeout(barTimer);bar.classList.remove('hiddenBar');api('deckControl','bar',true)}
 bar.onmouseleave=()=>{clearTimeout(barTimer);barTimer=setTimeout(hide,900)}
 barTimer=setTimeout(()=>{if(!bar.matches(':hover'))hide()},3200)
}
deckEvents((event,data)=>{
 if(event==='closed'){closeBar();discoverDeck()}
 if(event==='error')toast(data)
})
document.addEventListener('keydown',e=>{if(e.key==='Escape'&&openTile)api('deckControl','close')})
document.addEventListener('click',async e=>{
 const b=e.target.closest('[data-deck]')
 if(!b)return
 const action=b.dataset.deck,index=Number(b.dataset.id)
 if(action==='tools'){toolCategory='All';go('Tools');return}
 if(action==='toolCategory'){toolCategory=b.dataset.id;renderTools();return}
 if(action==='addTool'||action==='unpinTool'){
 const p=toolCatalog.find(item=>item.repo===b.dataset.id)
 if(!p)return
 const dashboard=toolDashboard(p),pins=pinnedTools()
 if(action==='unpinTool'){
 const at=pins.indexOf(p.repo)
 if(at>=0)pins.splice(at,1)
 }else if(dashboard){
 if(!tiles().some(t=>new URL(t.url).origin===new URL(dashboard.url).origin))tiles().push(dashboard)
 }else if(!p.port&&!pins.includes(p.repo))pins.push(p.repo)
 localStorage.deckToolPins=JSON.stringify(toolPins)
 persistDeck()
 if(view==='Tools')renderTools()
 return toast((action==='unpinTool'?'Unpinned ':'Added ')+p.title)
 }
 if(action==='host'){
 popup('<h2>Add console</h2><form id="hostForm"><input required id="consoleHost" placeholder="Console IPv4 address"><button>Save console</button></form>')
 $('#hostForm').onsubmit=event=>{
 event.preventDefault()
 const host=$('#consoleHost').value.trim()
 if(!/^\d{1,3}(\.\d{1,3}){3}$/.test(host)||host.split('.').some(n=>+n>255||String(+n)!==n))return toast('Enter a valid IPv4 address')
 if(!profiles.some(p=>p.host===host))profiles.push({name:'PS5',host})
 localStorage.extraHosts=JSON.stringify([...new Set([...JSON.parse(localStorage.extraHosts||'[]'),host])])
 modal.close();selectHost(host)
 }
 }
 if(action==='edit')editTile(index)
 if(action==='refresh')loadDeck()
 if(action==='remove'){
 const removed=tiles().splice(index,1)[0]
 if(removed.auto==='relay-ps5'){
  hiddenAutoTiles[deckHost]=true
  localStorage.deckHiddenAutoTiles=JSON.stringify(hiddenAutoTiles)
 }
 modal.close();persistDeck()
 toast('Removed '+removed.name)
 }
 if(action==='browser')await api('open',tiles()[index].url)
 if(action==='pin'){
 const t=detectedTiles[index]
 if(!t||!b.isConnected)return
 tiles().push({name:t.name,url:t.url,icon:t.icon,accent:t.accent})
 persistDeck();return toast('Pinned '+t.name)
 }
 if((action==='open'||action==='detected')&&!openTile){
 const t=action==='detected'?detectedTiles[index]:tiles()[index]
 if(!t||!b.isConnected)return
 toolbar(t)
 try{await api('deckOpen',t.url)}catch(e){closeBar();toast(e.message)}
 }
 if(action==='external')await api('open',openTile.url)
 if(['close','reload','fullscreen'].includes(action))await api('deckControl',action)
})
