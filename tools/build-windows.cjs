// Cross-package an unsigned x64 installer from the existing Windows app directory.
// NSIS embeds its uninstaller. Use electron-builder's own extractor on Linux.
const path=require('node:path')
const {WineVmManager}=require('app-builder-lib/out/vm/WineVm')
const {UninstallerReader}=require('app-builder-lib/out/targets/nsis/nsisUtil')
const {build,Platform,Arch}=require('electron-builder')
WineVmManager.prototype.exec=async function(file,args,options){
 if(options?.env?.__COMPAT_LAYER!=='RunAsInvoker'||args.length||!file.endsWith('.exe'))throw Error('Unexpected Windows command')
 await UninstallerReader.exec(file,file.slice(0,-3)+'__uninstaller.exe')
}
build({targets:Platform.WINDOWS.createTarget(['nsis'],Arch.x64),prepackaged:path.resolve('dist/win-unpacked'),config:{win:{signAndEditExecutable:false}},publish:'never'}).catch(e=>{console.error(e);process.exitCode=1})
