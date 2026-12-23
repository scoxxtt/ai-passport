// v39：三頁共用的 CRT 映像管效果。makeCRT(螢幕 canvas, 240×320 的小畫布) → draw(抖動, 放大倍率, 檔位)；沒有 WebGL 時回傳 null
// 檔位跟設定的「CRT 效果」同一個：0 關閉、1 柔和、2 三原色、3 粗三原色（預設）
"use strict";
window.crtLevel = () => { let v = NaN; try { v = parseInt(localStorage.getItem("set_crt"), 10); } catch (e) {} return v >= 0 && v <= 3 ? v : 3; };
window.makeCRT = (cv, low, W, H) => {
  const gl = cv.getContext("webgl", { alpha: false, antialias: false });
  if (!gl) return null;
  const vs = "attribute vec2 p;varying vec2 v;void main(){v=vec2(p.x*.5+.5,.5-p.y*.5);gl_Position=vec4(p,0.,1.);}";
  const fs = `precision highp float;varying vec2 v;uniform sampler2D t;uniform float k,s,n,j,T;
const vec2 R=vec2(240.,320.);
vec3 px(vec2 u){vec2 q=u*R,i=floor(q),f=q-i;f=clamp((f-.5)*s+.5,0.,1.);return texture2D(t,(i+f)/R).rgb;}   // 邊緣銳利的放大
vec3 lin(vec3 c){return c*c;}
float slot(float x,float a){return 1.-smoothstep(.42-a*.5,.42+a*.5,abs(x));}
float hash(vec2 p){return fract(sin(dot(p,vec2(12.9898,78.233)))*43758.5453);}
void main(){
  if(k<.5){gl_FragColor=vec4(px(v),1.);return;}
  float hard=k-1.;
  vec2 c=v-.5;
  vec2 u=c*(1.+dot(c,c)*mix(.010,.035,hard)*vec2(1.,1.))+.5;   // 玻璃微彎
  vec2 e=smoothstep(vec2(0.),vec2(.006),u)*smoothstep(vec2(0.),vec2(.006),1.-u);
  u.x+=j*(step(.5,hash(vec2(floor(u.y*40.),n)))-.5)/240.;
  float ab=mix(.22,.16,hard)*(.35+dot(c,c)*3.)/240.;            // 邊緣紅藍微微分開
  vec3 a=lin(vec3(px(u+vec2(ab,0.)).r,px(u).g,px(u-vec2(ab,0.)).b));
  vec3 b=vec3(0.);float w=0.;                                     // 發光：亮的地方往外暈
  for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++){vec2 o=vec2(float(x),float(y));float g=exp(-dot(o,o)*.5);b+=lin(texture2D(t,u+o*2.1/R).rgb)*g;w+=g;}
  b/=w;
  float L=dot(a,vec3(.3,.6,.1));
  float d=abs(fract(u.y*R.y)-.5)*2.;                              // 掃描線：亮處細、暗處粗，不會整片發灰
  float beam=1.-mix(.30,.58,hard)*(1.-.65*sqrt(L))*d*d;
  // 三原色螢光粉：紅綠藍直條一組，隔壁一組上下錯半格（slot mask）。格子本身是銳利的，畫面不跟著糊
  vec2 g=vec2(gl_FragCoord.x/T,gl_FragCoord.y/(T*1.15));
  g.y+=.5*mod(floor(g.x),2.);
  vec2 cell=vec2(fract(g.x)*3.,fract(g.y));
  float aa=3./T;
  vec3 col=vec3(slot(cell.x-.5,aa)+slot(cell.x-3.5,aa),slot(cell.x-1.5,aa),slot(cell.x-2.5,aa)+slot(cell.x+.5,aa));
  float gapY=smoothstep(0.,1.2/T,min(cell.y,1.-cell.y)-.03);
  vec3 ph=col*mix(.30,1.,gapY);
  float lum=sqrt(L);
  vec3 mask=mix(vec3(1.),ph*2.35+.10,mix(.10,.78-.30*lum,hard));
  beam=mix(beam,1.-.16*(1.-lum)*d*d,hard);                       // 三原色時格子已經有橫縫，掃描線收淡
  vec3 o=a*beam*mask*mix(1.10,1.62,hard)+b*mix(.17,.13,hard);
  float roll=fract(u.y*.8-n*.0045);                               // 慢慢往下的亮帶
  o*=1.+mix(.018,.05,hard)*smoothstep(.86,1.,roll);
  o*=1.-dot(c,c)*mix(.32,.42,hard);
  o+=(hash(gl_FragCoord.xy+n)-.5)*mix(.003,.004,hard);
  o=o/(1.+max(o-.8,0.)*.45);                                      // 亮部收一點，臉不會爆白
  gl_FragColor=vec4(sqrt(max(o,0.))*e.x*e.y,1.);
}`;
  const mk = (ty, src) => { const o = gl.createShader(ty); gl.shaderSource(o, src); gl.compileShader(o); if (!gl.getShaderParameter(o, gl.COMPILE_STATUS)) console.error(gl.getShaderInfoLog(o)); return o; };
  let loc = null;
  const setup = () => {
    const pr = gl.createProgram();
    gl.attachShader(pr, mk(gl.VERTEX_SHADER, vs)); gl.attachShader(pr, mk(gl.FRAGMENT_SHADER, fs));
    gl.linkProgram(pr); gl.useProgram(pr);
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0); gl.bindAttribLocation(pr, 0, "p");
    gl.vertexAttribPointer(gl.getAttribLocation(pr, "p"), 2, gl.FLOAT, false, 0, 0);
    gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
    for (const [a, b] of [[gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE], [gl.TEXTURE_MIN_FILTER, gl.LINEAR], [gl.TEXTURE_MAG_FILTER, gl.LINEAR]]) gl.texParameteri(gl.TEXTURE_2D, a, b);
    loc = {}; for (const k of ["k", "s", "n", "j", "T"]) loc[k] = gl.getUniformLocation(pr, k);
  };
  setup();
  cv.addEventListener("webglcontextlost", (e) => { e.preventDefault(); loc = null; });   // 手機切到背景回來
  cv.addEventListener("webglcontextrestored", setup);
  let n = 0;
  return (jit, S, lv) => {
    if (!loc) return;
    n = (n + 1) % 4000;
    gl.viewport(0, 0, cv.width, cv.height);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, gl.RGB, gl.UNSIGNED_BYTE, low);
    gl.uniform1f(loc.k, Math.min(2, lv)); gl.uniform1f(loc.s, S); gl.uniform1f(loc.n, n); gl.uniform1f(loc.j, jit); gl.uniform1f(loc.T, Math.max(3, Math.round(S * (lv === 3 ? 2 : 1.25))));
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  };
};
// 一般網頁（命盤）用的：蓋一層淡淡的三原色格子，不擋點擊
window.crtOverlay = () => {
  const lv = window.crtLevel();
  if (!lv) return;
  const d = Math.max(1, Math.round(window.devicePixelRatio || 1)), u = lv === 3 ? 2 : 1;   // u：每條螢光粉幾個 CSS 像素
  const T = 3 * u * d, P = Math.round(T * 1.15), c = document.createElement("canvas");
  c.width = T * 2; c.height = P;
  const x = c.getContext("2d");
  x.fillStyle = "#5c5c5c"; x.fillRect(0, 0, T * 2, P);
  for (let k = 0; k < 2; k++) for (let i = 0; i < 3; i++) {
    x.fillStyle = ["#ff7878", "#78ff78", "#7c7cff"][i];
    for (const o of k ? [-P / 2, P / 2] : [0]) x.fillRect(k * T + i * u * d, Math.round(o), u * d, P - Math.max(1, d * u / 2));
  }
  const e = document.createElement("div");
  e.setAttribute("aria-hidden", "true");
  e.style.cssText = `position:fixed;inset:0;pointer-events:none;z-index:99;mix-blend-mode:multiply;opacity:${lv === 1 ? 0.22 : 0.5};background:url(${c.toDataURL()}) 0 0/${T * 2 / d}px ${P / d}px`;
  document.body.append(e);
};
