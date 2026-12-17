// web.js —— 網頁版（/web）：打字跟晞亞聊天、看好感度和劇情進度。跟工牌共用同一份分數、進度、對話記憶。
export function webPage() {
  return `<!DOCTYPE html>
<html lang="zh-Hant"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>晞亞</title>
<style>
:root{--c:#00F0FF;--bg:#05060A;--card:#0E1018;--ink:#E6F9FF;--dim:#4F6A75;--pink:#F085A8;--light:#F7C2D6;--red:#FF2A6D}
body.story{--c:#FCEE0A}
*{box-sizing:border-box}
html,body{margin:0;height:100%;background:var(--bg);color:var(--ink);font-family:"Noto Sans TC","PingFang TC","Microsoft JhengHei",sans-serif}
.wrap{max-width:560px;margin:0 auto;padding:12px 12px 0;display:flex;flex-direction:column;height:100%}
.frame{border:1px solid var(--c);padding:10px 12px;margin-bottom:10px;position:relative;clip-path:polygon(0 0,calc(100% - 10px) 0,100% 10px,100% 100%,10px 100%,0 calc(100% - 10px))}
.top{display:flex;align-items:center;gap:10px;flex-wrap:wrap}
.tag{background:var(--c);color:var(--bg);font-weight:700;padding:2px 10px}
.sw{margin-left:auto;display:flex;gap:8px}
button,.tg{background:var(--card);color:var(--c);border:1px solid var(--c);padding:6px 10px;font:inherit;cursor:pointer}
.tg.on{background:var(--c);color:var(--bg)}
.hearts{display:flex;gap:4px;margin:8px 0 2px}
.hearts svg{width:22px;height:20px}
.score{color:var(--dim);font-size:13px}
h3{margin:4px 0 6px;font-size:14px;color:var(--c);font-weight:700}
.q{display:flex;justify-content:space-between;font-size:14px;padding:3px 0;border-bottom:1px dashed #1c2430}
.q .t{color:var(--ink)}.q .t.no{color:var(--dim)}
.q .m{color:var(--dim);font-size:12px}
.q.act .t::before{content:"▶ ";color:var(--c)}
details summary{cursor:pointer;color:var(--c);font-size:14px}
.log{flex:1;overflow-y:auto;padding:4px 2px}
.msg{margin:8px 0;line-height:1.5;white-space:pre-wrap}
.me{text-align:right;color:var(--dim)}
.me span{display:inline-block;border:1px solid var(--dim);padding:6px 10px;max-width:85%;text-align:left}
.her span{display:inline-block;background:var(--card);border-left:3px solid var(--c);padding:6px 10px;max-width:90%}
.bar{display:flex;gap:8px;padding:10px 0 calc(10px + env(safe-area-inset-bottom))}
.bar input{flex:1;background:var(--card);color:var(--ink);border:1px solid var(--c);padding:10px;font:inherit;font-size:16px}
#login{position:fixed;inset:0;background:var(--bg);display:none;align-items:center;justify-content:center}
#login .frame{width:280px}
#login input{width:100%;margin:10px 0;background:var(--card);color:var(--ink);border:1px solid var(--c);padding:10px;font-size:16px}
.err{color:var(--red);font-size:13px;min-height:1em}
</style></head><body>
<div class="wrap">
  <div class="frame">
    <div class="top"><span class="tag">晞亞</span><span id="modeTxt" class="score"></span>
      <div class="sw"><span class="tg" id="tgStory">劇情模式</span><span class="tg" id="tgVoice">語音</span></div></div>
    <div class="hearts" id="hearts"></div>
    <div class="score" id="score">讀取中…</div>
    <details id="prog"><summary>劇情進度</summary><h3>主線</h3><div id="main"></div><h3>支線</h3><div id="side"></div></details>
  </div>
  <div class="log" id="log"></div>
  <div class="bar"><input id="in" maxlength="200" placeholder="跟晞亞說…" autocomplete="off"><button id="send">送出</button></div>
</div>
<div id="login"><div class="frame"><div class="tag">晞亞</div>
  <input id="pw" type="password" placeholder="密碼" autocomplete="current-password">
  <button id="go">登入</button><div class="err" id="lerr"></div></div></div>
<script>
const $=(i)=>document.getElementById(i);
let voice=localStorage.getItem("voice")!=="0", busy=false, story=0;
const heart=(fill,part,lock)=>{const id="g"+Math.random().toString(36).slice(2);
 const p="M11 18 L3 10 C0 7 1 2 6 2 C8.5 2 10 4 11 5 C12 4 13.5 2 16 2 C21 2 22 7 19 10 Z";
 if(lock)return '<svg viewBox="0 0 22 20"><path d="'+p+'" fill="var(--pink)"/></svg>';
 const h=Math.round(16*part);
 return '<svg viewBox="0 0 22 20"><defs><clipPath id="'+id+'"><rect x="0" y="'+(18-h)+'" width="22" height="'+(h+2)+'"/></clipPath></defs>'+
  (h?'<path d="'+p+'" fill="var(--light)" clip-path="url(#'+id+')"/>':'')+'<path d="'+p+'" fill="none" stroke="var(--c)" stroke-width="1.5"/></svg>';};
function draw(s){
  story=s.mode?1:0; document.body.classList.toggle("story",!!story);
  $("tgStory").classList.toggle("on",!!story); $("tgVoice").classList.toggle("on",voice);
  $("modeTxt").textContent=story?"謎題中":"";
  let h="";for(let i=0;i<10;i++){const lo=i*10;h+=heart(0,Math.max(0,Math.min(10,s.score-lo))/10,lo+10<=s.floor);}
  $("hearts").innerHTML=h; $("score").textContent="好感度 "+s.score+" / 100";
  const row=(q,name)=>'<div class="q'+(q.active?' act':'')+'"><span class="t'+(q.solved?'':' no')+'">'+name+'　'+(q.solved?q.title:'？？？')+'</span><span class="m">'+
    (q.solved?'已解開':q.locked?'需要 ♥'+q.gate:'線索 '+q.clues+'/'+q.total)+'</span></div>';
  $("main").innerHTML=s.quests.main.map(q=>row(q,"第"+"一二三"[q.n-1]+"章")).join("");
  $("side").innerHTML=s.quests.side.map(q=>row(q,"支線 "+q.n)).join("");
}
async function state(){const r=await fetch("/web/state",{cache:"no-store"});if(r.status===401){$("login").style.display="flex";return;}
  $("login").style.display="none";draw(await r.json());}
function add(cls,t){const d=document.createElement("div");d.className="msg "+cls;const s=document.createElement("span");s.textContent=t;d.appendChild(s);$("log").appendChild(d);$("log").scrollTop=1e9;return s;}
async function send(){
  const t=$("in").value.trim(); if(!t||busy)return; busy=true; $("in").value=""; add("me",t);
  const out=add("her","…"); let text="", audio=[];
  try{
    const r=await fetch("/web/chat",{method:"POST",headers:{"content-type":"application/json"},body:JSON.stringify({text:t,vo:voice?1:0})});
    if(r.status===401){$("login").style.display="flex";out.textContent="請先登入";busy=false;return;}
    const rd=r.body.getReader(),dec=new TextDecoder();let buf="";
    for(;;){const {done,value}=await rd.read();if(done)break;buf+=dec.decode(value,{stream:true});let i;
      while((i=buf.indexOf("\\n"))>=0){const line=buf.slice(0,i);buf=buf.slice(i+1);if(!line)continue;const m=JSON.parse(line);
        if(m.t==="T"){text+=m.s;out.textContent=text;$("log").scrollTop=1e9;}
        else if(m.t==="M"){const f=m.m.split(",");if(f.length>=4){story=+f[3];document.body.classList.toggle("story",!!story);$("tgStory").classList.toggle("on",!!story);}}
        else if(m.t==="A"){audio.push(Uint8Array.from(atob(m.b),c=>c.charCodeAt(0)));}}}
    if(!text)out.textContent="（沒有回應）";
    if(voice&&audio.length){const a=new Audio(URL.createObjectURL(new Blob(audio,{type:"audio/mpeg"})));a.play().catch(()=>{});}
  }catch(e){out.textContent="連線失敗："+e.message;}
  busy=false; state();
}
$("send").onclick=send; $("in").onkeydown=(e)=>{if(e.key==="Enter"&&!e.isComposing)send();};
$("tgVoice").onclick=()=>{voice=!voice;localStorage.setItem("voice",voice?"1":"0");$("tgVoice").classList.toggle("on",voice);};
$("tgStory").onclick=async()=>{const r=await fetch("/web/mode",{method:"POST",headers:{"content-type":"application/json"},body:JSON.stringify({sm:story?0:1})});
  if(r.ok)draw(await r.json());};
$("go").onclick=async()=>{const r=await fetch("/web/login",{method:"POST",headers:{"content-type":"application/json"},body:JSON.stringify({pw:$("pw").value})});
  $("pw").value=""; if(r.ok){$("lerr").textContent="";state();}else $("lerr").textContent=r.status===503?"還沒設定網頁密碼":"密碼不對";};
$("pw").onkeydown=(e)=>{if(e.key==="Enter")$("go").onclick();};
state();
</script></body></html>`;
}
