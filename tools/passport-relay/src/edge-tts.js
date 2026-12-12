const EDGE = (() => {
const TRUSTED = "6A5AA1D4EAFF4E9FB37E23D68491D6F4";
const INIT = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
const STATE = [0xfd9fbea2, 0x91243ce7, 0xbe499094, 0xcd2e1e0a, 0x6c006f49, 0x04bd35ab, 0xfeb0a7e4, 0x03effbd2];
const SCHED = [0xeb24bf9e, 0x1558691f, 0xa0c09ee2, 0x0cfa32ba, 0xa622ee8c, 0xd1dd9491, 0xc0dd25a0, 0xf9e70ab6, 0xf0c31573, 0x7058ce4e, 0x7188e606, 0x00e5ab33, 0xd258b060, 0x72766564];
const K = [0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2];
const ADJ = 0xc9dc06a7;
const KB = K.slice(); KB[14] = ADJ;
const CS = [[0xe82e91b1, 0xb32700d0], [0x44de24c6, 0x88dff51d], [0x3beb65bc, 0x29514038], [0xc89c5933, 0xb328cbdf], [0x8d1ec211, 0xd405b4d5], [0x314ef5d5, 0x26e55f3c], [0xe92491b1, 0x607801c6], [0xf0a5b9d5, 0x82b2c1fb], [0x06064cf3, 0xfa51a3da], [0xda79fa60, 0x207cc464], [0xbed20560, 0x3c3c74f3], [0x89f9c9f8, 0xd2d14b61], [0x35fa38c6, 0xbb04a2c1], [0xcb49e3c6, 0xc5626167]];

const u = (x) => x >>> 0;
const rotr = (x, n) => u((x >>> n) | (x << (32 - n)));
const rol16 = (x) => u((x << 16) | (x >>> 16));
const mul = (a, b) => u(Math.imul(a, b));
const s0 = (x) => u(rotr(x, 7) ^ rotr(x, 18) ^ (x >>> 3));
const s1 = (x) => u(rotr(x, 17) ^ rotr(x, 19) ^ (x >>> 10));

function rounds(st, w, first = 0) {
  let [a, b, c, d, e, f, g, h] = st;
  const k = first === 14 ? KB : K;
  for (let i = first; i < 64; i++) {
    const t1 = u(h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + u(g ^ (e & (f ^ g))) + k[i] + w[i]);
    const t2 = u((rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + u((a & b) | (c & (a | b))));
    h = g; g = f; f = e; e = u(d + t1); d = c; c = b; b = a; a = u(t1 + t2);
  }
  return [a, b, c, d, e, f, g, h];
}
function expand(w, from = 16) {
  for (let i = from; i < 64; i++) w.push(u(s1(w[i - 2]) + w[i - 7] + s0(w[i - 15]) + w[i - 16]));
}
const be = (b, o, n) => { let v = 0; for (let i = 0; i < n; i++) v = v * 256 + b[o + i]; return v; };

function shaInit(d) {
  const w = new Array(14).fill(0);
  w.push(be(d, 0, 3)); w.push(be(d, 3, 4));
  for (let i = 16; i < 30; i++) {
    let v = SCHED[i - 16];
    if (i - 2 >= 14) v += i === 16 ? u(s1(w[i - 2]) ^ 0x000b92c0) : s1(w[i - 2]);
    if (i - 7 >= 14) v += w[i - 7];
    if (i - 15 >= 14) v += i === 29 ? u(s0(w[i - 15]) ^ 0x059c0b80) : s0(w[i - 15]);
    w.push(u(v));
  }
  w.push(u(s1(w[28]) + w[23] + s0(w[15]) + w[14] + ADJ - K[14]));
  expand(w, 31);
  const wk = rounds(STATE, w, 14);
  return INIT.map((x, i) => u(x + wk[i]));
}
function sha(data) {
  const len = 57 + data.length;
  const padLen = (((55 - len) % 64) + 64) % 64;
  const rest = data.slice(7);
  const p = new Uint8Array(rest.length + 1 + padLen + 8);
  p.set(rest); p[rest.length] = 0x80;
  const bits = len * 8;
  const dv = new DataView(p.buffer);
  dv.setUint32(p.length - 8, Math.floor(bits / 2 ** 32)); dv.setUint32(p.length - 4, bits >>> 0);
  let st = shaInit(data.slice(0, 7));
  for (let o = 0; o < p.length; o += 64) {
    const w = []; for (let i = 0; i < 16; i++) w.push(dv.getUint32(o + i * 4));
    expand(w);
    const wk = rounds(st, w);
    st = st.map((x, i) => u(x + wk[i]));
  }
  const out = new Uint8Array(32); const od = new DataView(out.buffer);
  st.forEach((x, i) => od.setUint32(i * 4, x));
  return out;
}
function cs64(data, dg) {
  const dd = new DataView(dg.buffer);
  const ka = u(dd.getUint32(0, true) | 1), kb = u(dd.getUint32(4, true) | 1);
  const fac = [mul(ka, 0x82893933), mul(kb, 0x82893933)];
  const terms = CS.map(([c], i) => mul(c, fac[i % 2]));
  const offs = CS.map(([, o]) => o);
  const raw = new Uint8Array(1 + data.length); raw.set(data, 1);
  const pl = raw.length + ((4 - (raw.length % 4)) % 4);
  const pd = new Uint8Array(pl); pd.set(raw);
  const pv = new DataView(pd.buffer);
  const words = []; for (let i = 0; i < pl; i += 4) words.push(pv.getUint32(i, true));
  if (words.length % 2) words.push(0);
  words.forEach((wd, i) => {
    let t = mul(wd, i % 2 === 0 ? ka : kb);
    let of = mul(rol16(wd), i % 2 === 0 ? 0xef0569fb : 0xc31713db);
    if (i === 0) { t = u(t + mul(0xf2f90b1a, fac[0])); of = u(of + 0x0b1a0000); }
    terms.push(t); offs.push(of);
  });
  let sa = 0, sl = 0, s = 0, acc = 0;
  for (let i = 0; i < terms.length; i += 2) {
    const x = terms[i], y = terms[i + 1];
    let t = rol16(u(offs[i] + x)); let q = mul(t, 0x76f50f34);
    sa = u(sa + u(mul(rol16(q), 0xc3efea97) + q));
    t = rol16(u(offs[i + 1] + y)); q = mul(t, 0x1881ce3c);
    sl = u(mul(rol16(q), 0x35bd1ec9) + q);
    sa = u(sa + sl);
    s = u(mul(s, ka) + x);
    s = mul(rol16(s), 0xcf98b111); s = mul(rol16(s), 0x87085b9f); s = mul(rol16(s), 0x12ceb96d); s = mul(rol16(s), 0x257e1d83);
    acc = u(acc + s);
    t = u(mul(s, kb) + y);
    t = mul(rol16(t), 0xa27416f5); t = mul(rol16(t), 0xd38396ff);
    s = mul(rol16(mul(rol16(t), 0x7c932b89)), 0xbfa49f69);
    acc = u(acc + s);
  }
  return [u(sl ^ s), u(sa ^ acc)];
}
const hex = (b) => [...b].map((x) => x.toString(16).padStart(2, "0")).join("").toUpperCase();

function secMsGec(unixSec = Date.now() / 1000) {
  let t = Math.floor(unixSec) + 11644473600;
  t -= t % 300;
  const ticks = BigInt(t) * 10000000n;
  const data = new TextEncoder().encode(ticks.toString() + TRUSTED);
  const dg = sha(data);
  const [c0, c1] = cs64(data, dg);
  const cb = new Uint8Array(8); const cv = new DataView(cb.buffer);
  cv.setUint32(0, c0, true); cv.setUint32(4, c1, true);
  return hex(cb) + "-" + hex(dg);
}


async function edgeTts(text, fmt, voice) {
  const id = crypto.randomUUID().replace(/-/g, "");
  const url = "https://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1?TrustedClientToken=" + TRUSTED +
    "&ConnectionId=" + id + "&Sec-MS-GEC=" + secMsGec() + "&Sec-MS-GEC-Version=2-143.0.3650.75";
  const res = await fetch(url, { headers: {
    Upgrade: "websocket", Origin: "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold",
    "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36 Edg/143.0.0.0",
    Pragma: "no-cache", "Cache-Control": "no-cache", Cookie: "muid=" + id.toUpperCase() + ";",
  } });
  const ws = res.webSocket;
  if (!ws) throw new Error("edge ws " + res.status);
  ws.accept();
  const chunks = [];
  const done = new Promise((ok, bad) => {
    const timer = setTimeout(() => { try { ws.close(); } catch (e) {} bad(new Error("edge timeout")); }, 8000);
    ws.addEventListener("message", (m) => {
      if (typeof m.data === "string") {
        if (m.data.includes("Path:turn.end")) { clearTimeout(timer); try { ws.close(); } catch (e) {} ok(); }
      } else {
        const b = new Uint8Array(m.data);
        const hl = (b[0] << 8) | b[1];
        if (b.length > 2 + hl) chunks.push(b.slice(2 + hl));
      }
    });
    ws.addEventListener("close", () => { clearTimeout(timer); ok(); });
  });
  const ts = new Date().toString();
  ws.send("X-Timestamp:" + ts + "\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n" +
    '{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false","wordBoundaryEnabled":"false"},"outputFormat":"' + fmt + '"}}}}\r\n');
  const safe = text.replace(/[<>&]/g, " ");
  ws.send("X-RequestId:" + id + "\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:" + ts + "Z\r\nPath:ssml\r\n\r\n" +
    "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'><voice name='" + voice +
    "'><prosody pitch='+0Hz' rate='+0%' volume='+0%'>" + safe + "</prosody></voice></speak>");
  await done;
  let n = 0; for (const c of chunks) n += c.length;
  const out = new Uint8Array(n); let o = 0; for (const c of chunks) { out.set(c, o); o += c.length; }
  return out;
}
return { edgeTts, secMsGec };
})();
