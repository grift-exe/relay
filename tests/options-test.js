const {app,BrowserWindow,net}=require('electron')
const fs=require('fs'),assert=require('assert/strict')
app.setPath('userData',fs.mkdtempSync('/tmp/relay-options-test-'))
net.fetch=async()=>Response.json({catalogs:[],consoles:[]})
require('../desktop/index')
app.whenReady().then(async()=>{
 try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 const js=s=>w.webContents.executeJavaScript(s).catch(e=>{console.error('Renderer expression failed',s);throw e})
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 // The startup inventory refresh replaces consoleTitles asynchronously.
 for(let n=0;n<100&&!await js("bootSplash.classList.contains('leaving')&&!scanning");n++)await new Promise(r=>setTimeout(r,50))
 await js(`(()=>{
 bootSplash.remove()
 const links=['USA 5.xx Base - Alpha Part 3','USA 5.xx Base - Beta','USA 5.xx Base - Alpha Part 1','USA 5.xx Base - Alpha Part 2','Update - Gamma Part 1','Update - Gamma Part 3'].map((name,i)=>({name,url:'https://example.org/'+i}))
 selected={k:'A',title:'Test',variants:[{source:'Sample',links},{source:'Other',links:[links[1]]}]}
 consoleTitles.set('A',{})
 main.innerHTML='<details open id="options"></details>'+readyGrid(['A','B'].map(id=>({g:{id,k:id,title:'Example'},choice:{size:1e9}})))
 downloadOptions(selected.variants)
 })()`)
 assert.match(await js("$('.onConsole').textContent"),/Title detected · Launch unverified/)
 assert.match(await js("consoleTitles.get('A').recognition='failed';readyCard({g:{id:'A',title:'Example'},choice:{size:1e9}})"),/Last install failed/)
 for(const width of [900,1340]){
 w.setSize(width,920)
 await new Promise(r=>setTimeout(r,450))
 assert(await js("document.documentElement.scrollWidth<=innerWidth && $('.onConsole').offsetHeight===$('[data-a=installNow]').offsetHeight && Math.abs($('.onConsole').offsetWidth-$('[data-a=installNow]').offsetWidth)<=1"))
 if(process.env.OPTIONS_SCREEN)fs.writeFileSync('/tmp/relay-options-'+width+'.png',(await w.webContents.capturePage()).toPNG())
 }
 assert.equal(await js("document.querySelectorAll('[data-a=cloudBatch]').length"),1)
 assert.equal(await js("$('.optionTools select').value='1';$('.optionTools select').onchange();$('[data-a=Direct]').dataset.i"),'1,0')
 assert.equal(await js("$('.optionTools select').value='';$('.optionTools input').value='alpha usa';$('.optionTools input').oninput();$('.partToggle').click();$('.partList:not([hidden]) [data-a=Direct]').dataset.i"),'0,2')
 assert.deepEqual(await js("window.batchNames=[];toCloud=async items=>window.batchNames=items.map(o=>o.name);$('[data-a=cloudBatch]').click();window.batchNames"),[1,2,3].map(n=>'USA 5.xx Base - Alpha · Part '+n))
 console.log('Download options and installed card passed')
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
