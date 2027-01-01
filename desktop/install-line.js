// Games waiting for their turn on a console. Relay PS5 installs one at a time, so each
// waits here, saved with its job, until the console says it is free.
const RETRY=[60000,5*60000,15*60000]
const waiting=(jobs,host)=>jobs.filter(j=>j.line&&!j.line.problem&&(!host||j.line.console===host)).sort((a,b)=>a.line.order-b.line.order)
const last=jobs=>Math.max(0,...jobs.map(j=>j.line?.order||0))
function add(job,jobs,details){
 // The old attempt is over once the game is queued again.
 delete job.ps;delete job.transfer;delete job.sent;delete job.installNotice
 job.line={...details,order:last(jobs)+1,tries:0,nextAt:0}
}
function move(jobs,job,step){
 const list=waiting(jobs,job.line.console),other=list[list.indexOf(job)+step]
 if(!list.includes(job)||!other)return false
 ;[job.line.order,other.line.order]=[other.line.order,job.line.order]
 return true
}
// A game waiting for its next try lets the ones behind it go first.
const next=(jobs,host,now)=>waiting(jobs,host).find(j=>j.line.nextAt<=now)
// Returns true when it has given up and needs the person.
function setback(line,message,now){
 if(line.tries>=RETRY.length){line.problem=message;return true}
 line.nextAt=now+RETRY[line.tries++];line.note=message
 return false
}
function again(job,jobs){
 const {problem,note,...line}=job.line
 job.line={...line,order:last(jobs)+1,tries:0,nextAt:0}
}
module.exports={waiting,add,move,next,setback,again}
