// chartcalc.js：v38 命盤計算（西洋星盤＋紫微斗數＋往後的運勢）。瀏覽器和 Node 都能跑。
// 瀏覽器：self.ChartCalc.computeChart(iztro, Astronomy, birth, {today, days})；Node：require 進來測試。
// birth = { date:"YYYY-MM-DD", time:"HH:MM" 或 ""（不知道）, gender:"男"/"女", place, lat, lon, dst,
//           yd:"normal"（農曆正月初一換年）/"exact"（立春換年）, dd:"forward"（23 點起算隔天）/"current"（算當天） }
(function (root, make) {
  if (typeof module === "object" && module.exports) module.exports = make();
  else root.ChartCalc = make();
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";
  const SIGNS = ["牡羊", "金牛", "雙子", "巨蟹", "獅子", "處女", "天秤", "天蠍", "射手", "摩羯", "水瓶", "雙魚"];
  const BODIES = [["日", "太陽", "Sun"], ["月", "月亮", "Moon"], ["水", "水星", "Mercury"], ["金", "金星", "Venus"], ["火", "火星", "Mars"],
    ["木", "木星", "Jupiter"], ["土", "土星", "Saturn"], ["天", "天王星", "Uranus"], ["海", "海王星", "Neptune"], ["冥", "冥王星", "Pluto"]];
  const ASPECTS = [[0, "合"], [60, "六合"], [90, "四分"], [120, "三分"], [180, "對分"]];
  const MUT = ["祿", "權", "科", "忌"];
  const D2R = Math.PI / 180, DAY = 86400000;
  const norm = (x) => ((x % 360) + 360) % 360;
  const gap = (a, b) => { const d = Math.abs(norm(a - b)); return d > 180 ? 360 - d : d; };
  const signOf = (lon) => Math.floor(norm(lon) / 30);
  const r2 = (x) => Math.round(x * 100) / 100;
  const pos = (lon) => `${SIGNS[signOf(lon)]}${Math.floor(norm(lon) % 30)}°`;
  const addDays = (d, n) => new Date(Date.parse(d + "T00:00:00Z") + n * DAY).toISOString().slice(0, 10);

  function lonOf(A, body, t) {   // 地心視黃經（當日真黃道）
    if (body === "Moon") return norm(A.EclipticGeoMoon(t).lon);
    if (body === "Sun") return norm(A.SunPosition(t).elon);
    const v = A.GeoVector(body, t, true);
    if (!A.Rotation_EQJ_ECT) return norm(A.Ecliptic(v).elon);
    const e = A.RotateVector(A.Rotation_EQJ_ECT(t), v);
    return norm(Math.atan2(e.y, e.x) / D2R);
  }
  const allLon = (A, t) => BODIES.map((b) => lonOf(A, b[2], t));
  const isRetro = (now, next) => norm(next - now) > 180;

  function aspectOf(a, b, orb) {
    const g = gap(a, b);
    for (const [deg, name] of ASPECTS) if (Math.abs(g - deg) <= orb) return { name, deg, off: Math.abs(g - deg) };
    return null;
  }

  function western(A, birth) {
    const known = !!birth.time;
    const utc = Date.parse(`${birth.date}T${birth.time || "12:00"}:00Z`) - (birth.dst ? 9 : 8) * 3600000;
    const t = A.MakeTime(new Date(utc)), t2 = A.MakeTime(new Date(utc + DAY));
    const L = allLon(A, t), N = allLon(A, t2);
    let asc = null, mc = null;
    if (known) {
      const ramc = norm(A.SiderealTime(t) * 15 + birth.lon) * D2R, eps = A.e_tilt(t).tobl * D2R, phi = birth.lat * D2R;
      asc = norm(Math.atan2(Math.cos(ramc), -(Math.sin(ramc) * Math.cos(eps) + Math.tan(phi) * Math.sin(eps))) / D2R);
      mc = norm(Math.atan2(Math.sin(ramc), Math.cos(ramc) * Math.cos(eps)) / D2R);
    }
    const s0 = known ? signOf(asc) : -1;
    const planets = BODIES.map((b, i) => ({ k: b[0], n: b[1], lon: r2(L[i]), retro: i > 1 && isRetro(L[i], N[i]), house: known ? ((signOf(L[i]) - s0 + 12) % 12) + 1 : null }));
    const aspects = [];
    for (let i = 0; i < 10; i++) for (let j = i + 1; j < 10; j++) {
      const a = aspectOf(L[i], L[j], i < 2 ? 8 : 6);
      if (a) aspects.push({ a: i, b: j, t: a.name, off: r2(a.off) });
    }
    // 不知道出生時間：月亮一天走約 13 度，那天如果換過星座就標出來
    const start = utc - 12 * 3600000;
    const moonUnsure = !known && signOf(lonOf(A, "Moon", A.MakeTime(new Date(start)))) !== signOf(lonOf(A, "Moon", A.MakeTime(new Date(start + DAY))));
    return { asc: known ? r2(asc) : null, mc: known ? r2(mc) : null, planets, aspects, moonUnsure };
  }

  const branchIndex = (h) => (h === 0 ? 0 : h >= 23 ? 12 : Math.floor((h + 1) / 2));
  function clock(birth) {   // 夏令時間先減一小時，跨日就退一天
    const [h, m] = birth.time.split(":").map(Number);
    let mins = h * 60 + m - (birth.dst ? 60 : 0), date = birth.date;
    if (mins < 0) { mins += 1440; date = addDays(date, -1); }
    return { date, hour: Math.floor(mins / 60) };
  }

  const stars = (p) => p.majorStars.map((s) => s.name).join("、");
  const opp = (a, p) => a.palaces[(a.palaces.indexOf(p) + 6) % 12];
  const starsOf = (a, p) => stars(p) || `空宮，借${palaceSay(opp(a, p).name)}的${stars(opp(a, p))}`;   // v40：空宮借對面那一宮
  const palaceSay = (n) => (/宮$/.test(n) ? n : n + "宮");
  function ziwei(iztro, birth) {
    const c = clock(birth), yd = birth.yd === "exact" ? "exact" : "normal";
    // 換年方式會改變年干，四化、五行局都跟著變：運勢的流年用同一種分法
    iztro.astro.config({ yearDivide: yd, horoscopeDivide: yd, dayDivide: birth.dd === "current" ? "current" : "forward" });
    const a = iztro.astro.bySolar(c.date, branchIndex(c.hour), birth.gender, true, "zh-TW");
    const star = (s) => [s.name, s.brightness || "", s.mutagen || ""];
    const zw = {
      yd, gz: a.chineseDate, lunar: a.lunarDate, zodiac: a.zodiac, ju: a.fiveElementsClass, soul: a.soul, body: a.body, time: a.time,
      pal: a.palaces.map((p) => ({ n: p.name, hs: p.heavenlyStem, eb: p.earthlyBranch, maj: p.majorStars.map(star), min: p.minorStars.map(star),
        rng: p.decadal.range, soul: p.name === "命宮", body: !!p.isBodyPalace })),
    };
    return { a, zw };
  }

  // 一段運勢：命宮落在本命哪一宮、四化各在哪一宮
  function periodText(a, label, x) {
    const p = a.palaces[x.index];
    const where = (name) => { const q = a.palaces.find((o) => [...o.majorStars, ...o.minorStars].some((s) => s.name === name)); return q ? palaceSay(q.name) : ""; };
    const m = x.mutagen.map((s, i) => { const w = where(s); return w ? `${s}化${MUT[i]}在${w}` : ""; }).filter(Boolean);
    return `${label}${x.heavenlyStem}${x.earthlyBranch}，命宮走到本命${palaceSay(p.name)}（${starsOf(a, p)}）；${m.join("、")}。`;
  }

  function natalText(west, zw, a) {
    const P = west.planets, out = [];
    out.push("西洋星盤：" + P.map((p, i) => `${p.n}${pos(p.lon)}${p.house ? `第${p.house}宮` : ""}${p.retro ? "逆行" : ""}${i === 1 && west.moonUnsure ? "（那天月亮換過星座，不確定）" : ""}`).join("、") + "。");
    out.push(west.asc != null ? `上升${pos(west.asc)}、天頂${pos(west.mc)}。` : "不知道出生時間，所以沒有上升星座、宮位，也沒有排紫微。");
    const asp = west.aspects.filter((x) => x.a < 5).sort((x, y) => x.off - y.off).slice(0, 6);
    if (asp.length) out.push("主要相位：" + asp.map((x) => `${P[x.a].n}${x.t}${P[x.b].n}`).join("、") + "。");
    if (zw) {
      const all = a.palaces, body = all.find((p) => p.isBodyPalace), soul = all.find((p) => p.name === "命宮");
      const bright = (p) => p.majorStars.map((s) => s.name + (s.mutagen ? "化" + s.mutagen : "")).concat(p.minorStars.filter((s) => s.mutagen).map((s) => s.name + "化" + s.mutagen)).join("、");
      out.push(`紫微斗數（${zw.yd === "exact" ? "立春" : "農曆年"}換年）：${zw.gz.split(" ")[0]}年、屬${zw.zodiac}、${zw.ju}，命宮在${soul.earthlyBranch}、身宮在${palaceSay(body.name)}。`);
      out.push("十二宮主星：" + all.map((p) => `${palaceSay(p.name)}${p.majorStars.length ? "" : starsOf(a, p) + (bright(p) ? "、" : "")}${bright(p)}`).join("；") + "。");
    }
    return out.join("\n");
  }

  function computeChart(iztro, A, birth, opt) {
    opt = opt || {};
    if (!birth || !/^\d{4}-\d{2}-\d{2}$/.test(birth.date || "") || isNaN(Date.parse(birth.date + "T00:00:00Z")) || addDays(birth.date, 0) !== birth.date) throw new Error("出生日期不對");
    if (birth.time && !/^([01]\d|2[0-3]):[0-5]\d$/.test(birth.time)) throw new Error("出生時間不對");
    if (!isFinite(birth.lat) || !isFinite(birth.lon) || Math.abs(birth.lat) > 66 || Math.abs(birth.lon) > 180) throw new Error("經緯度不對");
    const today = opt.today || new Date(Date.now() + 8 * 3600000).toISOString().slice(0, 10), days = opt.days || 120;
    const west = western(A, birth);
    let a = null, zw = null;
    if (birth.time) ({ a, zw } = ziwei(iztro, birth));
    const out = { v: 1, rev: 2, made: today, birth, west, zw, natal: natalText(west, zw, a), decadal: "", days: {}, months: {}, years: {} };

    const fill = (date) => {   // 紫微：流年、流月的文字（同一段只寫一次），回傳這天的資料
      const h = a.horoscope(date, 6);   // 6 = 午時（台灣中午）
      const y = h.yearly.heavenlyStem + h.yearly.earthlyBranch, m = y + h.monthly.heavenlyStem + h.monthly.earthlyBranch;
      if (!out.years[y]) out.years[y] = periodText(a, "流年", h.yearly);
      if (!out.months[m]) out.months[m] = periodText(a, "流月", h.monthly);
      return { h, y, m };
    };
    const S0 = west.asc != null ? signOf(west.asc) : -1;
    const targets = [0, 1, 2, 3, 4].map((i) => [BODIES[i][1], west.planets[i].lon]);
    if (west.asc != null) targets.push(["上升", west.asc]);
    const ORB = [2, 3, 2, 2, 2, 1.5, 1.5];
    let L = null;
    const noon = (date) => A.MakeTime(new Date(Date.parse(date + "T04:00:00Z")));
    for (let i = 0; i < days; i++) {
      const date = addDays(today, i);
      const now = L || allLon(A, noon(date)), next = allLon(A, noon(addDays(date, 1)));
      L = next;
      const hit = [];
      for (let k = 0; k < 7; k++) for (const [n, lon] of targets) {
        const x = aspectOf(now[k], lon, ORB[k]);
        if (x) hit.push([x.off / ORB[k], `行運${BODIES[k][1]}${x.name}本命${n}`]);
      }
      hit.sort((p, q) => p[0] - q[0]);
      const retro = BODIES.map((b, k) => (k > 1 && isRetro(now[k], next[k]) ? b[1] : "")).filter(Boolean);
      const ms = signOf(now[1]);
      let t = "", rec = { t: "", y: null, m: null, ix: null };
      if (a) {
        const f = fill(date), h = f.h;
        rec = { t: "", y: f.y, m: f.m, ix: [h.decadal.index, h.yearly.index, h.monthly.index, h.daily.index] };
        t = periodText(a, "流日", h.daily);
        if (i === 0 && h.decadal.index >= 0) {
          const r = a.palaces[h.decadal.index].decadal.range;
          out.decadal = periodText(a, `大限（虛歲${r[0]}～${r[1]}）`, h.decadal);
        }
      }
      t += `月亮在${SIGNS[ms]}${S0 >= 0 ? `（你的第${((ms - S0 + 12) % 12) + 1}宮）` : ""}`;
      if (hit.length) t += "；" + hit.slice(0, 3).map((x) => x[1]).join("、");
      if (retro.length) t += "；逆行中：" + retro.join("、");
      rec.t = t + "。";
      out.days[date] = rec;
    }
    if (a) {   // 補齊後面 12 個月（每月 15 號）、3 年（每年 7/1）
      const Y = +today.slice(0, 4), M = +today.slice(5, 7);
      for (let i = 1; i <= 12; i++) { const k = M - 1 + i; fill(`${Y + Math.floor(k / 12)}-${String((k % 12) + 1).padStart(2, "0")}-15`); }
      for (let i = 1; i <= 3; i++) fill(`${Y + i}-07-01`);
    }
    return out;
  }
  return { computeChart, SIGNS, BODIES, addDays };
});
