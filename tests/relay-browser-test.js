process.env.RELAY_ENGINE_EXTERNAL='1'

const {app,BrowserWindow,net}=require('electron')
const {execFileSync}=require('node:child_process')
const assert=require('node:assert/strict')
const fs=require('node:fs')
const http=require('node:http')
const os=require('node:os')
const path=require('node:path')

const directory=fs.mkdtempSync(path.join(os.tmpdir(),'relay-browser-'))
app.setPath('userData',directory)
app.setPath('downloads',directory)

const realFetch=global.fetch
global.fetch=(url,options)=>String(url).startsWith('https://raw.githubusercontent.com/ghostery/adblocker/')
 ?Promise.resolve(new Response(String(url).endsWith('resources.json')?'{}':'/ad.js$script'))
 :realFetch(url,options)

let adRequests=0,popupRequests=0
const mirrorRequests=[]
const browserFile=Buffer.alloc(128*1024,65)
let zip
let finishBrowserDownload
let selectedInstall,registered=false
const nativeFetch=net.fetch.bind(net)
net.fetch=(url,options)=>{
 const request=new URL(url)
 if(request.hostname!=='127.0.0.1'||request.port!=='19113')return nativeFetch(url,options)
 if(request.pathname.endsWith('/queue')&&options?.method==='POST'){
 selectedInstall=JSON.parse(options.body)
 return Promise.resolve(Response.json({id:'selected-install'}))
 }
 if(request.pathname.endsWith('/queue'))return Promise.resolve(Response.json({items:selectedInstall?
 [{id:'selected-install',job_id:'install',kind:'install',status:'done'}]:[]}))
 if(request.pathname.endsWith('/pkg/install/status')){
 return Promise.resolve(Response.json({verdict:'installed',title_id:'PPSA12544',phase:'done'}))
 }
 if(request.pathname.endsWith('/ps5/apps/installed')){
 return Promise.resolve(Response.json({source:'console',titles:registered?[{title_id:'PPSA12544'}]:[]}))
 }
 return Promise.resolve(Response.json({}))
}
const server=http.createServer((request,response)=>{
 if(request.url.startsWith('/mirror/')){
 mirrorRequests.push([request.url,request.headers.range||null])
 if(request.url.includes('/browser/')){
 response.writeHead(200,{'content-type':'text/html'}).end('<p>Browser required</p>')
 }else if(request.url.includes('/resumable/')&&request.headers.range==='bytes=0-0'){
 response.writeHead(206,{'content-type':'application/octet-stream','content-range':'bytes 0-0/17'}).end('s')
 }else{
 response.writeHead(200,{'content-type':'application/octet-stream'}).end('synthetic package')
 }
 return
 }
 switch(request.url){
 case '/ad.js':adRequests++;response.end('window.adLoaded=true');break
 case '/popup':popupRequests++;response.end();break
 case '/wrong':
 response.writeHead(200,{'content-disposition':'attachment; filename="other.pkg"'}).end('unexpected')
 break
 case '/download':
 response.writeHead(200,{'content-type':'application/octet-stream','content-disposition':'attachment; filename="sample.pkg"'}).end('synthetic package')
 break
 case '/download?slow':
 response.writeHead(200,{'content-type':'application/octet-stream','content-disposition':'attachment; filename="sample.pkg"','content-length':browserFile.length})
 response.write(browserFile.subarray(0,browserFile.length/2))
 finishBrowserDownload=()=>response.end(browserFile.subarray(browserFile.length/2))
 break
 case '/archive-download':
 response.writeHead(200,{'content-type':'application/zip','content-disposition':'attachment; filename="archive.zip"'}).end(zip)
 break
 case '/damaged-download':
 response.writeHead(200,{'content-type':'application/zip','content-disposition':'attachment; filename="damaged.zip"'}).end('truncated')
 break
 case '/archive.zip':
 case '/damaged.zip':
 response.writeHead(200,{'content-type':'text/html'}).end('<a id="download" href="'+
  (request.url==='/archive.zip'?'/archive-download':'/damaged-download')+'">Download</a>')
 break
 default:
 response.writeHead(200,{'content-type':'text/html'}).end(
  '<script src="/ad.js"></script><a id="popup" href="/popup" target="_blank">Pop-up</a> '+
  '<a id="wrong" href="/wrong">Other file</a> <a id="download" href="/download?slow">Download</a>')
 }
})

async function until(check,message){
 for(let attempt=0;attempt<100;attempt++){
 const result=await check()
 if(result)return result
 await new Promise(resolve=>setTimeout(resolve,50))
 }
 throw Error(message)
}

async function run(){
 await new Promise((resolve,reject)=>server.once('error',reject).listen(0,'127.0.0.1',resolve))
 const base='http://127.0.0.1:'+server.address().port
 const mainCreated=new Promise(resolve=>app.once('browser-window-created',(_,window)=>resolve(window)))
 require('../desktop/index')
 const main=await mainCreated
 await new Promise(resolve=>main.webContents.once('did-finish-load',resolve))
 const js=code=>main.webContents.executeJavaScript(code)
 await js("localStorage.relaySetupComplete='1'")
 await new Promise(resolve=>setTimeout(resolve,1200))
 await js('modal.open&&modal.close()')
 const api=(action,...args)=>js('api('+[action,...args].map(value=>JSON.stringify(value)).join(',')+')')
 assert.equal((await api('connection')).connected,false)
 await api('add',base+'/sample.pkg')
 const failed=await until(async()=>(await api('list')).find(job=>job.status==='Failed'),'Mirror did not fail as HTML')
 const [overlay,view]=await until(()=>{
 const views=main.contentView.children.filter(view=>view.webContents!==main.webContents)
 return views.length===2&&views
 },'Relay browser did not open automatically inside the main window')
 const page=view.webContents
 const toolbar=code=>overlay.webContents.executeJavaScript(code)
 await until(()=>toolbar("document.querySelector('#protection')?.textContent.includes('Ad and tracker blocking on')"),'Filters did not enable')
 await until(()=>page.executeJavaScript("!!document.querySelector('#download')"),'Browser page did not load')
 assert.equal(adRequests,0)
 assert.equal(await page.executeJavaScript('typeof window.api'),'undefined')
 await page.executeJavaScript("document.querySelector('#popup').click()",true)
 await until(()=>toolbar("document.querySelector('#protection').textContent.includes('1 pop-ups blocked')"),'Pop-up was not counted')
 assert.equal(popupRequests,0)
 assert.equal(BrowserWindow.getAllWindows().length,1)
 const [width,height]=main.getContentSize()
 assert.equal(view.getBounds().width,Math.round(width*.75))
 assert.equal(view.getBounds().height+148,Math.round(height*.75))
 await page.executeJavaScript("document.querySelector('#wrong').click()",true)
 await until(()=>toolbar("document.querySelector('#notice').textContent.includes('Download blocked')"),'Wrong attachment was not blocked')
 await page.executeJavaScript("document.querySelector('#download').click()",true)
 await until(()=>toolbar("document.querySelector('#transferMeter').value===50 && document.querySelector('#transferBytes').textContent.includes('64.0 KB')"),'Browser did not show live download progress')
 await toolbar("document.querySelector('#minimize').click()")
 await until(()=>js("view==='Downloads' && !!document.querySelector('#jobs [data-a=browser]')"),'Minimize did not return to the active download')
 await api('browser',failed.id)
 assert.equal(await toolbar("document.querySelector('#transferMeter').value"),50)
 await toolbar("document.querySelector('#minimize').click()")
 finishBrowserDownload()
 const complete=await until(async()=>(await api('list')).find(job=>job.id===failed.id&&job.status==='Complete'),'Minimized browser download did not complete')
 assert.deepEqual(fs.readFileSync(complete.file),browserFile)
 await until(()=>!main.contentView.children.includes(overlay)&&!main.contentView.children.includes(view),'Minimized browser did not close after completing the transfer')
 await api('add',base+'/second/sample.pkg')
 const retry=await until(async()=>(await api('list')).find(job=>job.id!==failed.id&&job.status==='Failed'),'Second mirror did not fail')
 await assert.rejects(api('retryDirect',retry.id,'file:///tmp/sample.pkg'),/HTTP or HTTPS/)
 await api('retryDirect',retry.id,base+'/download')
 const direct=await until(async()=>(await api('list')).find(job=>job.id===retry.id&&job.status==='Complete'),'Direct URL download did not complete')
 assert.equal(fs.readFileSync(direct.file,'utf8'),'synthetic package')
 const mirror=kind=>base+'/mirror/'+kind+'/ranked.pkg'
 await api('add',mirror('browser'),[mirror('direct'),mirror('resumable')])
 const ranked=await until(async()=>(await api('list')).find(job=>job.name==='ranked.pkg'&&job.status==='Complete'),'Ranked mirror did not complete')
 assert.equal(fs.readFileSync(ranked.file,'utf8'),'synthetic package')
 assert.deepEqual(mirrorRequests.filter(([,range])=>range===null),[['/mirror/resumable/ranked.pkg',null]])
 assert.equal(mirrorRequests.filter(([,range])=>range==='bytes=0-0').length,3)
 const fixture=path.join(directory,'sample.txt')
 const archive=path.join(directory,'fixture.zip')
 fs.writeFileSync(fixture,'archive payload')
 fs.writeFileSync(path.join(directory,'main.pkg'),'main fixture')
 fs.mkdirSync(path.join(directory,'original files'))
 fs.writeFileSync(path.join(directory,'original files','original.pkg'),'alternate fixture')
 const archiver=path.join(__dirname,'..','vendor',process.platform+'-'+process.arch,process.platform==='win32'?'7z.exe':'7zz')
 execFileSync(archiver,['a','-tzip',archive,'sample.txt','main.pkg','original files'],{cwd:directory})
 zip=fs.readFileSync(archive)
 const closeOverlay=async browserToolbar=>{
 await browserToolbar.executeJavaScript("document.querySelector('#close').click()").catch(()=>{})
 await until(()=>browserToolbar.isDestroyed(),'Browser toolbar did not close')
 }
 // The second single-file download opened a browser before we retried it directly.
 await closeOverlay(main.contentView.children.find(view=>view.webContents.getURL().endsWith('/relay-browser.html')).webContents)
 for(const [name,label] of [['archive.zip','Archive extracted'],['damaged.zip','Archive needs extraction']]){
 const originalViews=new Set(main.contentView.children)
 await api('add',base+'/'+name)
 const [archiveToolbar,archivePage]=await until(()=>{
 const views=main.contentView.children.filter(view=>!originalViews.has(view))
 return views.length===2&&views.map(view=>view.webContents)
 },'Archive browser did not open')
 await until(()=>archivePage.executeJavaScript("!!document.querySelector('#download')"),'Archive link did not load')
 await archivePage.executeJavaScript("document.querySelector('#download').click()",true)
 await until(()=>archiveToolbar.executeJavaScript('document.querySelector("#transferStatus").textContent==='+JSON.stringify(label)),
 'Archive did not show the expected next step')
 const job=(await api('list')).find(job=>job.name===name)
 if(name==='archive.zip'){
 assert.equal(job.step,'send')
 assert.equal(fs.readFileSync(path.join(job.folder,'sample.txt'),'utf8'),'archive payload')
 await closeOverlay(archiveToolbar)
 const choose="[...document.querySelectorAll('#jobs [data-a=choosePackage]')].find(button=>button.dataset.i==="+JSON.stringify(job.id)+")"
 const row=await js("jobs().then(()=>("+choose+")?.closest('.row').innerText)")
 assert.match(row,/Extracted · Ready for PS5[\s\S]*Choose package to install/)
 await assert.rejects(api('send',job.id,'192.0.2.1','/data','../outside.pkg'),/no longer available/)
 await js("localStorage.addr='192.0.2.1'; ("+choose+").click()")
 await until(()=>js("!!document.querySelector('#packagePicker input')"),'Package picker did not open')
 assert.deepEqual(await js("[...document.querySelectorAll('#packagePicker input')].map(option=>option.value)"),
  ['main.pkg','original files/original.pkg'])
 assert.deepEqual(await js("[...document.querySelectorAll('.archiveChoiceLabel')].map(label=>label.textContent)"),
  ['Likely main package','Original package'])
 await js("document.querySelector('#packagePicker input').click(); document.querySelector('#packagePicker').requestSubmit()")
 await until(()=>js("document.querySelector('#installPrompt').open"),'Package confirmation did not open')
 await js("document.querySelector('#installPrompt [data-choice=\"1\"]').click()")
 await until(async()=>(await api('list')).find(candidate=>candidate.id===job.id&&candidate.ps?.registration==='checking'),
  'Relay reported completion before verifying registration')
 assert.equal(selectedInstall.kind,'install')
 assert.deepEqual(selectedInstall.request,{source:{host_file:path.join(job.folder,'main.pkg')}})
 registered=true
 await until(async()=>(await api('list')).find(candidate=>candidate.id===job.id&&candidate.ps?.registration==='registered'),
  'Relay did not verify the selected title against the console')
 }else{
 assert.equal(job.step,'extract')
 assert.equal(await archiveToolbar.executeJavaScript("document.querySelector('#downloads').textContent"),'Extract')
 await closeOverlay(archiveToolbar)
 }
 }
 console.log('Relay browser, minimized downloads, archive extraction, and mirror ranking passed')
}

run().then(()=>app.exit(0),error=>{console.error(error);app.exit(1)})
