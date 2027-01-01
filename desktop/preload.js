const {contextBridge,ipcRenderer}=require('electron');contextBridge.exposeInMainWorld('api',(...args)=>ipcRenderer.invoke('relay',...args))
contextBridge.exposeInMainWorld('deckEvents',fn=>ipcRenderer.on('deck',(_,name,data)=>fn(name,data)))
contextBridge.exposeInMainWorld('promptEvents',fn=>ipcRenderer.on('relay-prompt',(_,prompt)=>fn(prompt)))
contextBridge.exposeInMainWorld('browserDownloads',fn=>ipcRenderer.on('relay-browser-downloads',(_,extractId)=>fn(extractId)))
