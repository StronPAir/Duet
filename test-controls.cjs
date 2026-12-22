const assert = require('node:assert/strict');
const script = require('node:fs').readFileSync(__dirname+'/controls.h','utf8').split('R"JS(')[1].split(')JS"')[0];
function panel(){
  const nodes={},window={};
  const document={querySelector:s=>nodes[s],querySelectorAll:()=>Object.values(nodes)};
  function add(selector,text,click){
    nodes[selector]={textContent:text,click,getClientRects:()=>[1]};
  }
  let confirmed=0;
  function live(){
    delete nodes['button#searchCompanyBtn'];
    delete nodes['button.callScreen__findBtn'];
    add('button.callScreen__cancelCallBtn','Завершить',()=>add('.closeDialogPopup .swal2-confirm','Завершить',()=>{
      confirmed++;
      delete nodes['.closeDialogPopup .swal2-confirm'];
      delete nodes['button.callScreen__cancelCallBtn'];
      add('button.callScreen__findBtn','Начать поиск собеседника',live);
    }));
  }
  add('button#searchCompanyBtn','Начать разговор',live);
  Function('window','top','document','getComputedStyle',script)(window,window,document,()=>({visibility:'visible'}));
  return {cmd:window.duetChat,nodes,confirmed:()=>confirmed};
}
const panels=[panel(),panel()];
for(const p of panels){
 assert.equal(p.cmd('state'),'idle');
 assert.equal(p.cmd('start'),true);
 assert.equal(p.cmd('state'),'live');
 assert.equal(p.cmd('start'),false);
}
panels[1].nodes['.reportConfirm']={};
assert.equal(panels[1].cmd('finish'),false);
delete panels[1].nodes['.reportConfirm'];
for(const p of panels)assert.equal(p.cmd('finish'),true);
setTimeout(()=>{
 for(const p of panels){
  assert.equal(p.confirmed(),1);
  assert.equal(p.cmd('state'),'ended');
  assert.equal(p.cmd('start'),true);
  assert.equal(p.cmd('state'),'live');
 }
 console.log('Controls OK');
},200);
// Exercise the injected playback filter with a simulated site player.
const filter = require('node:fs').readFileSync(__dirname+'/browser.cpp','utf8')
  .split('HTMLMediaElement.prototype.play=async function(){')[1].split('if(output)await')[0];
async function plays(quiet,active,stream=false){
  const media={src:'https://nekto.me/audiochat/sound/connect.mp3',srcObject:stream};
  const fn=Function('window','document','return async function(){'+filter+'return true;}')(
    {duetQuiet:quiet},{querySelector:()=>active});
  return Boolean(await fn.call(media));
}
(async()=>{
 assert.equal(await plays(true,true),false);
 assert.equal(await plays(true,false),true);
 assert.equal(await plays(false,true),true);
 assert.equal(await plays(true,true,true),true);
 console.log('Sound filter OK');
})();
