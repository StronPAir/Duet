#pragma once
// Only operate on the voice chat's known controls. Never confirm a report dialog.
constexpr auto chatControls = R"JS(
if (window===top) {
  const find=s=>document.querySelector(s);
  const visible=b=>b && b.getClientRects().length && getComputedStyle(b).visibility!=='hidden';
  const end=()=>find('button.callScreen__cancelCallBtn');
  const again=()=>find('button.callScreen__findBtn');
  const start=()=>find('button#searchCompanyBtn');
  const stop=()=>[...document.querySelectorAll('button')].find(b=>visible(b)&&b.textContent.trim()==='Остановить поиск');
  const click=b=>{
    if(!visible(b)||b.disabled)return false;
    b.click();return true;
  };
  let finishing=false;
  window.duetChat=cmd=>{
    if(cmd==='state'){
      if(end())return 'live';
      if(again())return 'ended';
      if(start())return 'idle';
      return 'other';
    }
    if(cmd==='start'){
      if(end()||finishing)return false;
      return click(again())||click(start());
    }
    if(cmd==='finish'){
      if(!end())return click(stop());
      if(finishing||find('.reportConfirm'))return false;
      finishing=true;
      const confirm=()=>find('.closeDialogPopup .swal2-confirm');
      if(!confirm()&&!click(end())){finishing=false;return false;}
      let attempts=0;
      const id=setInterval(()=>{
        const b=confirm();
        if((b&&b.textContent.trim()==='Завершить'&&click(b))||++attempts>30||!end()){
          clearInterval(id);finishing=false;
        }
      },60);
      return true;
    }
  };
}
)JS";
