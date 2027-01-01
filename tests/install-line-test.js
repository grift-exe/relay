const test=require('node:test'),assert=require('node:assert/strict'),L=require('../desktop/install-line')
const make=(...names)=>{const jobs=names.map(id=>({id}));for(const j of jobs)L.add(j,jobs,{console:'a',name:j.id});return jobs}
const order=jobs=>L.waiting(jobs,'a').map(j=>j.id).join('')
test('games wait in the order they were added, and can be moved',()=>{
 const jobs=make('x','y','z');assert.equal(order(jobs),'xyz')
 assert(L.move(jobs,jobs[2],-1));assert.equal(order(jobs),'xzy')
 assert(!L.move(jobs,jobs[0],-1),'the first cannot go higher');assert(!L.move(jobs,jobs[1],1),'the last cannot go lower');assert.equal(order(jobs),'xzy')
})
test('each console has its own queue',()=>{
 const jobs=make('x','y');jobs[0].line.console='b'
 assert.equal(L.next(jobs,'a',1).id,'y');assert.equal(L.next(jobs,'b',1).id,'x');assert.equal(L.waiting(jobs).length,2)
 assert(!L.move(jobs,jobs[1],-1))
})
test('a game that cannot start lets the next one go, then asks for help',()=>{
 const jobs=make('x','y');let now=1000
 assert.equal(L.setback(jobs[0].line,'no answer',now),false);assert.equal(L.next(jobs,'a',now).id,'y')
 assert.equal(L.next(jobs,'a',now+60000).id,'x','it keeps its place')
 assert.equal(L.setback(jobs[0].line,'no answer',now),false);assert.equal(L.setback(jobs[0].line,'no answer',now),false)
 assert.equal(L.setback(jobs[0].line,'no answer',now),true);assert.equal(jobs[0].line.problem,'no answer');assert.equal(order(jobs),'y')
 L.again(jobs[0],jobs);assert.equal(order(jobs),'yx');assert.deepEqual([jobs[0].line.problem,jobs[0].line.tries,jobs[0].line.nextAt],[undefined,0,0])
})
test('queueing a failed install again drops the old attempt',()=>{
 const job={id:'x',ps:{status:'failed'},transfer:'t',sent:1};L.add(job,[job],{console:'a'})
 assert.deepEqual(Object.keys(job),['id','line'])
})
