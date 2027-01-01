function referralUrl(value){
 if(typeof value!=='string')return null
 try{
 const url=new URL(value)
 if(url.protocol!=='https:'||!['torbox.app','www.torbox.app'].includes(url.hostname)||url.port||url.username||url.password)return null
 return url.href
 }catch{return null}
}
module.exports={referralUrl}
