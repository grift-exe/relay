// Diagnostics contain only known status fields. Never include URLs, paths or raw errors.
function diagnose(job,context={}){
 const ps=job?.ps||{},error=String(job?.error||'')+' '+String(ps.error||'')
 const checks=[]
 const add=(title,detail)=>checks.push({title,detail})
 if(ps.backend==='relay-ps5'&&['queued','running','paused'].includes(ps.status))add(ps.offlineSince?'Relay PS5 not responding':'Transfer active',
  ps.offlineSince?'Check that the PS5 is awake. After a restart, run your jailbreak and start Relay PS5 again. Relay keeps checking.':'The console is installing this by itself. This PC can be closed.')
 else if(ps.backend==='relay-ps5'&&ps.status==='interrupted')add('Install outcome unknown','Check whether the title launches on the PS5 before retrying.')
 else if(ps.status&&context.engineOffline)add('PS5Upload offline','Start PS5Upload and check its connection in Connections.')
 else if(ps.status==='gone')add('Transfer missing','Check PS5 Downloads and PS5Upload before retrying.')
 else if(ps.reason==='stream_unreachable')add('PC stream unreachable','The PS5 could not connect back to this PC. Check the LAN address, engine port and firewall.')
 else if(ps.reason==='destructive_guard')add('Reinstall blocked','PS5Upload protected the existing game. Check PS5 Downloads and whether the title launches.')
 else if(ps.reason==='stalled'||context.stalled){
  const stop=ps.stopped,percent=stop?.total>0?Math.min(100,Math.floor(100*stop.covered/stop.total)):null
  const at=percent==null?'':` at ${percent}%`
  const detail=stop?.same_as_before?'The PS5 stopped requesting'+at+' at the same package offset as an earlier attempt. That points to this package or the console refusing that part. Check PS5 Downloads before retrying.':
   stop?.rereading?'The PS5 kept requesting ranges'+at+' but only re-read bytes it already received. Remove the unfinished PS5 download, then retry with a checked link from another TorBox CDN.':
   stop?'The PS5 stopped requesting'+at+' for five minutes. No fixed repeat point has been confirmed. Remove the unfinished PS5 download, then choose Retry PC stream to check the same package on another TorBox CDN.':
   'Check PS5 Downloads and free space. If the stream stays idle, try another TorBox CDN or Switch to direct. A home screen entry does not confirm installation.'
  add('Stream stalled',detail)
 }
 else if(ps.direct&&['failed','cancelled','canceled'].includes(ps.consoleProgress?.state))add('PS5 task stopped','Check the failed or cancelled task in PS5 Downloads before retrying.')
 else if(ps.status==='paused')add('Transfer paused','Resume it in PS5Upload if you want it to continue.')
 else if(['failed','interrupted'].includes(ps.status))add('Transfer needs attention',
 /space|ENOSPC|disk full/i.test(error)?'Check free space on the PS5.':
 /connect|timeout|unreachable/i.test(error)?'Check that the PS5 is awake and reachable.':
 'Check PS5 Downloads before retrying. A streamed retry requests a fresh link.')
 else if(ps.direct&&ps.status==='done'&&ps.verdict!=='installed')add('Installation unverified','Check PS5 Downloads and whether the title launches. A home screen entry alone is inconclusive.')
 else if(['queued','running'].includes(ps.status))add('Transfer active','Relay is following the PS5Upload queue.')
 if(job?.status==='Failed')add('Download failed',
 /ENOSPC|space/i.test(error)?'Check free space on this PC.':
 /429|limit/i.test(error)?'The host is limiting requests. Wait before retrying.':
 'Check the connection or try another available source.')
 if(job?.status==='Paused')add('Download paused','Resume when you are ready.')
 if(job?.extractError||job?.needsPassword)add('Archive needs attention','Check the archive parts and password before extracting again.')
 if(!checks.length)add('No known issue','No current warning was detected for this item.')
 const status=ps.status||job?.status
 return {status:['queued','running','paused','done','failed','interrupted','gone','cancelled','Waiting','Downloading','Retrying','Paused','Complete','Failed'].includes(status)?status:'unknown',checks}
}
// Swap only waiting entries. Active transfers and PS5Upload queue items stay in place.
function moveWaiting(jobs,id,direction,isActive=()=>false){
 if(![-1,1].includes(direction))return false
 const waiting=jobs.filter(j=>j.status==='Waiting'&&!j.cloud&&!isActive(j))
 const at=waiting.findIndex(j=>j.id===id),a=waiting[at],b=waiting[at+direction]
 if(!a||!b)return false
 const x=jobs.indexOf(a),y=jobs.indexOf(b)
 ;[jobs[x],jobs[y]]=[jobs[y],jobs[x]]
 return true
}
module.exports={diagnose,moveWaiting}
