// Monitor only: upstream stream controls operate on whichever job is current.
function openProspero(){
 const initial=$('#addr')?.value.trim()||localStorage.addr||''
 popup('<h2>Relay PS5</h2><p>Downloads run on your PS5. Use its dashboard to start or manage transfers.</p><section class="connection"><label for="prosperoHost">Console IP</label><div><input id="prosperoHost" placeholder="192.168.1.20" value="'+esc(initial)+'"><button id="prosperoCheck">Connect</button></div><small>Port 8135 · Use a trusted local network; Relay PS5 has no sign-in.</small></section><p id="prosperoStatus" role="status">Enter the PS5 address to connect.</p><div id="prosperoJobs"></div><button id="prosperoDashboard" hidden>Open dashboard</button>')
 const input=$('#prosperoHost'),check=$('#prosperoCheck'),status=$('#prosperoStatus'),list=$('#prosperoJobs'),dashboard=$('#prosperoDashboard')
 let generation=0,timer,result
 const alive=()=>modal.open&&input.isConnected
 const labels={queued:'Waiting',running:'Downloading',paused:'Paused',done:'Finished on PS5',failed:'Needs attention',cancelled:'Cancelled',probing:'Checking package',streaming:'Streaming install',unknown:'Unknown state'}
 function invalidate(){generation++;clearTimeout(timer);result=null;dashboard.hidden=true;list.replaceChildren();check.disabled=false}
 input.oninput=()=>{invalidate();status.textContent='Connect to check this console.'}
 async function refresh(){
  clearTimeout(timer)
  const host=input.value.trim(),run=++generation
  result=null;dashboard.hidden=true
  check.disabled=true
  status.textContent='Checking '+host+'…'
  try{
   const next=await api('prosperoStatus',host)
   if(!alive()||run!==generation)return
   result=next;dashboard.hidden=false
   status.textContent='Online · '+next.host+' · v'+next.version+' · Build '+next.build+(next.firmware?' · Firmware '+next.firmware:'')
   const rows=[...(next.stream?[next.stream]:[]),...next.downloads]
   list.innerHTML=rows.map(j=>{
    const progress=j.total>0&&j.bytes!==null?Math.min(100,Math.floor(j.bytes/j.total*100))+'% · ':''
    return '<div class="row"><span><b>'+esc(j.name||'Unnamed transfer')+'</b><small>'+esc((j.kind==='stream'?'Stream':'Download')+' · '+progress+labels[j.state])+'</small></span></div>'
   }).join('')||'<p>No downloads or stream reported.</p>'
   if(next.installing)list.insertAdjacentHTML('beforeend','<p>The console installer is active.</p>')
   list.insertAdjacentHTML('beforeend','<p><small>Console-reported status. Finished transfers have not been independently verified in your library.</small></p>')
  }catch(e){
   if(!alive()||run!==generation)return
   result=null;dashboard.hidden=true;list.replaceChildren()
   status.textContent=e.message+' · Status unavailable. No completion inferred.'
  }finally{
   if(alive()&&run===generation){check.disabled=false;timer=setTimeout(poll,5000)}
  }
 }
 function poll(){if(!alive())return;if(document.hidden){timer=setTimeout(poll,5000);return}refresh()}
 check.onclick=refresh
 input.onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();refresh()}}
 dashboard.onclick=async()=>{
  if(!result)return
  const target={name:'Relay PS5',url:result.url}
  invalidate();modal.close();toolbar(target)
  try{await api('deckOpen',target.url)}catch(e){closeBar();toast(e.message)}
 }
 modal.addEventListener('close',invalidate,{once:true})
 if(initial)refresh()
}
// One window: start Relay PS5 now, and keep it starting.
function installProspero(){
 const host=$('#addr')?.value.trim()||localStorage.addr||''
 if(!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(host)){$('#settings').click();return toast('Add your PS5’s IP address first.')}
 popup('<h2>Relay PS5</h2><p>Your PS5 downloads and installs games by itself. It needs a jailbroken console.</p>'+
 '<section class="connection" id="ps5Now"><b>Run it now</b><p role="status">Checking '+esc(host)+'…</p><button class="primary" hidden></button></section>'+
 '<section class="connection" id="ps5Always"><b>Always start with my PS5</b><p role="status">Checking your startup list…</p><button hidden></button><button hidden></button></section>')
 const part=id=>{const box=$(id);return {box,line:box.querySelector('p'),buttons:[...box.querySelectorAll('button')]}}
 const now=part('#ps5Now'),always=part('#ps5Always'),alive=()=>now.box.isConnected
 const clean=e=>e.message.replace(/^Error invoking remote method '[^']*': (Error: )?/,'')
 // Each button: its label, what it does, and what it says meanwhile.
 function show(p,text,...actions){
  if(!alive())return
  p.line.textContent=text
  p.buttons.forEach((b,i)=>{
   const [label,busy,run]=actions[i]||[]
   b.hidden=!label;b.textContent=label||'';b.disabled=false
   b.onclick=async()=>{
    p.buttons.forEach(x=>x.disabled=true);b.textContent=busy
    let problem
    try{await run()}catch(e){problem=clean(e)}
    if(!alive())return
    await p.check()
    if(problem&&alive())p.line.textContent=problem
   }
  })
 }
 now.check=async()=>{
  const running=await api('prosperoStatus',host).catch(()=>null)
  const start=label=>[label,'Starting…',()=>api('startRelayPs5',host)]
  now.buttons[0].classList.toggle('primary',!running)
  show(now,running?'Running on your PS5.':'Not running. Start it here after each jailbreak, or let it start by itself below.',start(running?'Restart':'Start on PS5'))
 }
 always.check=async()=>{
  let s
  try{s=await api('autostart',host)}catch(e){return show(always,clean(e),['Try again','Checking…',async()=>{}])}
  const on=label=>[label,'Saving to your PS5…',()=>api('autostartOn',host)],off=['Turn off','Turning off…',()=>api('autostartOff',host)]
  if(!s.manager)return show(always,'Payload Manager did not answer. Turn your PS5 on and jailbreak it, then check again. If you use another autoloader, save the file and put it last in that list.',['Save the file','Saving…',()=>api('saveRelayPs5')],['Check again','Checking…',async()=>{}])
  if(!s.on)return show(always,'Starts by itself after you jailbreak. The rest of your startup list stays as it is.',on('Turn on'))
  if(s.current===false)return show(always,'On, with a different version than this Relay has.',on('Update'),off)
  show(always,'On. It starts by itself after you jailbreak.',off)
 }
 now.check();always.check()
}
