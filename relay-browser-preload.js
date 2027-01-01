const {ipcRenderer}=require('electron')

function size(bytes){
 const units=['B','KB','MB','GB','TB']
 let unit=0
 while(bytes>=1024&&unit<units.length-1){bytes/=1024;unit++}
 return bytes.toFixed(unit?1:0)+' '+units[unit]
}

window.addEventListener('DOMContentLoaded',()=>{
 const byId=id=>document.getElementById(id)
 for(const button of document.querySelectorAll('button[data-action]')){
 button.addEventListener('click',()=>ipcRenderer.send('relay-browser-control',button.dataset.action))
 }
 ipcRenderer.on('relay-browser-state',(_,state)=>{
 byId('host').textContent=state.host
 byId('protection').textContent=state.filtering+' · '+state.popups+' pop-ups blocked'
 byId('notice').textContent=state.notice
 byId('back').disabled=!state.back
 byId('reload').disabled=!state.ready
 const {state:phase,name,received,total}=state.transfer
 const archive=state.archive
 const extracting=archive?.stage==='extracting'
 const needsExtract=archive?.stage==='extract'
 const percent=extracting?archive.percent:total>0?Math.min(100,Math.floor(100*received/total)):null
 const active=['starting','checking','progressing','interrupted'].includes(phase)
 const label={
  waiting:'Waiting for the host to start the download',
  starting:'Download started',
  checking:'Checking if your PS5 can take this directly',
  progressing:'Downloading',
  interrupted:'Connection interrupted',
  complete:extracting?(archive.queued?'Extraction queued':'Extracting archive'):
   needsExtract?(archive.needsPassword?'Archive password needed':'Archive needs extraction'):
   archive?.stage==='waiting'?'Waiting for archive parts':archive?'Archive extracted':'Downloaded',
  failed:'Download ended. Check the queue for details.'
 }[phase]
 const status=byId('transferStatus'),meter=byId('transferMeter'),close=byId('close')
 if(status.textContent!==label)status.textContent=label
 byId('transfer').dataset.state=phase
 byId('transferName').textContent=name||''
 byId('transferName').title=name||''
 byId('transferBytes').textContent=extracting?(percent===null?'':percent+'%'):active||phase==='complete'
  ?size(received)+(percent===null?'':' / '+size(total)+' · '+percent+'%'):''
 meter.hidden=!active&&!extracting&&(phase!=='complete'||needsExtract||archive?.stage==='waiting')
 if(percent===null)meter.removeAttribute('value')
 else meter.value=percent
 byId('downloads').textContent=needsExtract?'Extract':'View Downloads'
 byId('downloads').dataset.action=needsExtract?'extract':'downloads'
 byId('downloads').hidden=phase!=='complete'
 byId('minimize').hidden=!active
 close.hidden=active
 })
})
