const {app,WebContentsView,ipcMain,session,shell}=require('electron')
const {ElectronBlocker}=require('@ghostery/adblocker-electron')
const fs=require('node:fs/promises')
const path=require('node:path')
const {http}=require('./catalog')
const {archiveStart}=require('./queue')

const toolbarHeight=148
const fallbackFilters=[
 '||doubleclick.net^','||googlesyndication.com^','||googleadservices.com^',
 '||google-analytics.com^','||adnxs.com^','||popads.net^','||popcash.net^',
 '||propellerads.com^','||exoclick.com^','||adsterra.com^'
].join('\n')
let browser,protection

async function enableProtection(profile){
 const cache=path.join(app.getPath('userData'),'browser-filters.bin')
 let blocker
 let status='Ad and tracker blocking on'
 try{
 const age=Date.now()-(await fs.stat(cache).catch(()=>({mtimeMs:0}))).mtimeMs
 if(age<7*86400000)blocker=ElectronBlocker.deserialize(await fs.readFile(cache))
 }catch{}
 if(!blocker){
 try{
 const signal=AbortSignal.timeout(5000)
 blocker=await ElectronBlocker.fromPrebuiltFull(async url=>{
 const response=await fetch(url,{signal})
 if(!response.ok)throw Error('Could not refresh browser filters')
 return response
 })
 await fs.writeFile(cache+'.tmp',blocker.serialize()).then(()=>fs.rename(cache+'.tmp',cache)).catch(()=>{})
 }catch{
 try{blocker=ElectronBlocker.deserialize(await fs.readFile(cache))}
 catch{blocker=ElectronBlocker.parse(fallbackFilters);status='Basic ad blocking on'}
 }
 }
 blocker.enableBlockingInSession(profile)
 return status
}

function showBrowser(job){
 if(browser?.job!==job)return false
 browser.restore()
 return true
}
function openBrowser(parent,job,startDownload,nextStep){
 if(showBrowser(job))return
 if(browser)throw Error('Close the current Relay browser before opening another download.')
 const profile=session.fromPartition('relay-download-browser')
 profile.setPermissionRequestHandler((_,__,callback)=>callback(false))
 profile.setPermissionCheckHandler(()=>false)
 profile.setDevicePermissionHandler(()=>false)
 protection??=enableProtection(profile).catch(()=>{
 ElectronBlocker.parse(fallbackFilters,{loadCosmeticFilters:false}).enableBlockingInSession(profile)
 return 'Basic ad blocking on'
 })
 const overlay=new WebContentsView({
 webPreferences:{preload:path.join(__dirname,'relay-browser-preload.js'),sandbox:true,contextIsolation:true}
 })
 const view=new WebContentsView({
 webPreferences:{session:profile,sandbox:true,contextIsolation:true,nodeIntegration:false,
  webviewTag:false,navigateOnDragDrop:false,disableDialogs:true}
 })
 overlay.setBackgroundColor('#00000000')
 view.setBackgroundColor('#0b0b0b')
 const page=view.webContents,chrome=overlay.webContents
 parent.contentView.addChildView(overlay)
 parent.contentView.addChildView(view)
 const startUrl=job.url
 let filtering='Loading ad filters…',notice='',popups=0,ready=false,downloadItem
 let transfer={state:'waiting'},extractionTimer,minimized=false
 const restore=()=>{
 minimized=false
 overlay.setVisible(true)
 view.setVisible(true)
 chrome.focus()
 }
 const hide=()=>{
 minimized=true
 overlay.setVisible(false)
 view.setVisible(false)
 }
 const minimize=()=>{
 if(!downloadItem)return
 hide()
 parent.webContents.send('relay-browser-downloads',null)
 parent.webContents.focus()
 }
 browser={job,chrome,restore,hide}
 const update=()=>{
 if(chrome.isDestroyed())return
 const url=http(page.getURL())||startUrl
 const archive=transfer.state==='complete'&&archiveStart(job.name)
 const stage=archive?nextStep():null
 if(extractionTimer&&stage!=='extracting'&&stage!=='waiting'){
 clearInterval(extractionTimer);extractionTimer=null
 }
 chrome.send('relay-browser-state',{
 host:new URL(url).host,filtering,notice,popups,ready,transfer,back:page.navigationHistory.canGoBack(),
 archive:archive?{stage,queued:!!job.unpack?.queued,percent:job.unpack?.pct??null,needsPassword:!!job.needsPassword}:null
 })
 }
 const layout=()=>{
 const [width,height]=parent.getContentSize()
 const panelWidth=Math.round(width*.75),panelHeight=Math.round(height*.75)
 overlay.setBounds({x:0,y:0,width,height})
 view.setBounds({
 x:Math.round((width-panelWidth)/2),y:Math.round((height-panelHeight)/2)+toolbarHeight,
 width:panelWidth,height:Math.max(0,panelHeight-toolbarHeight)
 })
 }
 const controls=(event,action)=>{
 if(event.sender!==chrome||event.senderFrame!==chrome.mainFrame)return
 switch(action){
 case 'close':if(downloadItem)minimize();else close();break
 case 'minimize':minimize();break
 case 'downloads':case 'extract':
 if(transfer.state!=='complete')return
 parent.webContents.send('relay-browser-downloads',action==='extract'&&nextStep()==='extract'?job.id:null)
 close()
 break
 case 'back':if(page.navigationHistory.canGoBack())page.navigationHistory.goBack();break
 case 'reload':
 if(ready){
 if(page.getURL())page.reload()
 else page.loadURL(startUrl).catch(()=>{})
 }
 break
 case 'external':shell.openExternal(http(page.getURL())||startUrl).catch(()=>{notice='Couldn’t open your browser.';update()});break
 }
 }
 const progress=(state,item=downloadItem)=>{
 if(item)transfer={state:job.handing?'checking':state,name:job.name,received:item.getReceivedBytes(),total:item.getTotalBytes()}
 else transfer={...transfer,state}
 update()
 }
 const download=(event,item,source)=>{
 if(source!==page){event.preventDefault();return}
 const earlier=downloadItem
 try{
 if(job.url!==startUrl)throw Error('This queue item has a new download link. Reopen the browser from Relay.')
 downloadItem=item
 startDownload(item,{page,profile,changed:()=>progress('progressing')})
 notice=''
 progress('starting')
 item.on('updated',(_,state)=>progress(state))
 item.once('done',(_,state)=>{
 downloadItem=null
 if(minimized){close();return}
 if(state==='completed'&&job.status==='Complete'&&archiveStart(job.name))extractionTimer=setInterval(update,350)
 progress(state==='completed'&&job.status==='Complete'?'complete':'failed',item)
 })
 }catch(error){downloadItem=earlier;event.preventDefault();notice=error.message}
 update()
 }
 profile.on('will-download',download)
 ipcMain.on('relay-browser-control',controls)
 const close=()=>{
 if(browser?.chrome!==chrome)return
 browser=null
 clearInterval(extractionTimer)
 downloadItem?.cancel()
 parent.removeListener('resize',layout)
 parent.removeListener('closed',close)
 ipcMain.removeListener('relay-browser-control',controls)
 profile.removeListener('will-download',download)
 if(!parent.isDestroyed()){
 parent.contentView.removeChildView(view)
 parent.contentView.removeChildView(overlay)
 parent.webContents.focus()
 }
 if(!page.isDestroyed())page.close({waitForBeforeUnload:false})
 if(!chrome.isDestroyed())chrome.close({waitForBeforeUnload:false})
 }
 parent.on('resize',layout)
 parent.once('closed',close)
 for(const contents of [chrome,page])contents.on('before-input-event',(event,input)=>{
 if(input.type==='keyDown'&&input.key==='Escape'){
 event.preventDefault()
 if(downloadItem)minimize();else close()
 }
 })
 chrome.on('will-navigate',event=>event.preventDefault())
 chrome.setWindowOpenHandler(()=>({action:'deny'}))
 chrome.on('did-finish-load',()=>{update();chrome.focus()})
 page.setWindowOpenHandler(()=>{
 popups++;update()
 return {action:'deny'}
 })
 const checkNavigation=event=>{
 if(!event.isMainFrame&&['about:blank','about:srcdoc'].includes(event.url))return
 if(!http(event.url)){
 event.preventDefault()
 if(event.isMainFrame){notice='Blocked a link outside the web browser.';update()}
 }
 }
 page.on('will-frame-navigate',checkNavigation)
 page.on('will-redirect',checkNavigation)
 page.on('will-prevent-unload',event=>event.preventDefault())
 page.on('did-navigate',()=>{notice='';update()})
 page.on('did-navigate-in-page',update)
 page.on('did-fail-load',(_,code,__,___,main)=>{
 if(main&&code!==-3){notice='Page could not load. Reload or open it in your browser.';update()}
 })
 layout()
 chrome.loadFile(path.join(__dirname,'relay-browser.html')).catch(close)
 protection.then(status=>{
 if(page.isDestroyed())return
 filtering=status
 ready=true
 update()
 return page.loadURL(startUrl)
 }).catch(()=>{})
}

// Out of the way while Relay asks something, without ending the download.
function hideBrowser(job){if(browser?.job===job)browser.hide()}

module.exports={openBrowser,showBrowser,hideBrowser}
