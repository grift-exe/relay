const {app,dialog,Menu,nativeImage,shell,Tray}=require('electron')
const path=require('node:path')
const fs=require('node:fs')
const icon=path.join(__dirname,'relay.png')

function setup(win,jobs,actions){
 let tray,previous,exiting=false
 const ongoing=()=>jobs.some(j=>j.unpacking||['Waiting','Downloading','Retrying'].includes(j.status))
 const show=()=>{if(win.isDestroyed())return;win.show();if(win.isMinimized())win.restore();win.focus()}
 app.on('second-instance',show)
 app.on('activate',show)
 function quit(){
 if(ongoing()&&dialog.showMessageBoxSync({message:'Quit Relay and interrupt transfers?',detail:'Downloads and extraction pick up again when you reopen Relay.',buttons:['Keep running','Quit Relay'],cancelId:0})!==1)return
 exiting=true;app.quit()
 }
 function background(){
 if(tray)win.hide()
 else win.minimize()
 }
 function refresh(){
 if(win.isDestroyed())return
 const running=jobs.filter(j=>['Downloading','Waiting','Retrying'].includes(j.status)).length
 const paused=jobs.filter(j=>j.status==='Paused').length
 const extracting=jobs.filter(j=>j.unpacking).length
 const failed=jobs.filter(j=>j.status==='Failed').length
 const summary=[running&&running+' active',paused&&paused+' paused',extracting&&extracting+' extracting',failed&&failed+' failed'].filter(Boolean).join(' · ')||'Queue idle'
 if(summary===previous||!tray)return
 previous=summary
 tray.setToolTip('Relay · '+summary)
 tray.setContextMenu(Menu.buildFromTemplate([
 {label:'Open Relay',click:show},
 {label:summary,enabled:false},
 {type:'separator'},
 {label:'Pause all',enabled:running>0,click:()=>{actions.pauseAll();refresh()}},
 {label:'Resume all',enabled:paused>0,click:()=>{actions.resumeAll();refresh()}},
 {label:'Downloads folder',click:()=>shell.openPath(app.getPath('downloads'))},
 {type:'separator'},
 {label:'Quit Relay',click:quit}
 ]))
 }
 try{
 const width=process.platform==='darwin'?18:32
 tray=new Tray(nativeImage.createFromPath(icon).resize({width}))
 tray.on('click',show);refresh()
 }catch(e){console.warn('Tray unavailable',e.message);tray?.destroy();tray=null}
 const timer=setInterval(refresh,1000)
 win.on('close',event=>{
 if(exiting||!ongoing())return
 const answer=dialog.showMessageBoxSync(win,{message:'Transfers are still running',buttons:['Keep downloading in background','Quit Relay','Cancel'],cancelId:2,defaultId:0})
 if(answer===1){exiting=true;return}
 event.preventDefault()
 if(answer===0)background()
 })
 win.on('closed',()=>{clearInterval(timer);tray?.destroy()})
 actions.background=background
 let status='No automatic updates'
 actions.desktop=()=>({version:app.getVersion(),tray:!!tray,status})
 const config=path.join(process.resourcesPath,'app-update.yml')
 if(!app.isPackaged||!fs.existsSync(config)||!fs.readFileSync(config,'utf8').match(/^url: https:\/\//m))return
 const {autoUpdater}=require('electron-updater')
 autoUpdater.autoDownload=false
 autoUpdater.autoInstallOnAppQuit=false
 autoUpdater.on('error',()=>{status='Update check failed'})
 autoUpdater.on('update-not-available',()=>{status='Up to date'})
 autoUpdater.on('update-available',async info=>{
 status='Version '+info.version+' available'
 const result=await dialog.showMessageBox(win,{message:'Download Relay '+info.version+'?',buttons:['Later','Download'],cancelId:0})
 if(result.response===1){
 status='Downloading update'
 autoUpdater.downloadUpdate().catch(()=>{status='Update download failed'})
 }
 })
 autoUpdater.on('update-downloaded',()=>{
 status='Update ready · Install on next quit'
 autoUpdater.autoInstallOnAppQuit=true
 })
 status='Checking for updates'
 autoUpdater.checkForUpdates().catch(()=>{status='Update check failed'})
}
module.exports={setup,icon}
