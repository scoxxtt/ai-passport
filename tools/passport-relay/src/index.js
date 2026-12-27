// passport-relay —— AI 工牌的 Gemini 中繼站（Cloudflare Worker）
//
// 流程：工牌 POST 錄音(PCM) → Groq Whisper 轉文字（很快）
//       → Groq 回答（失敗才問 Gemini）
//       → 微軟 Edge 線上語音（台灣女聲）念成 MP3（失敗就只回文字）→ 把「文字 + 語音」一起回傳給工牌
//       沒設 GROQ_API_KEY 時退回舊流程：Gemini 直接聽錄音回答。
//
// 需要在 Cloudflare 設定的密鑰（Settings → Variables and Secrets，類型選 Secret）：
//   GEMINI_API_KEY  你在 Google AI Studio 申請的金鑰
// 一般變數（Settings → Variables and Secrets，類型選 Text）：
//   DEVICE_IDS      允許使用的工牌 ID（工牌螢幕上會顯示），多台用逗號分隔
//                   沒列在這裡的裝置一律拒絕，防止別人盜用你的 Gemini 額度
// 可選（不填就用預設值）：
//   CHAT_MODEL      預設 gemini-flash-lite-latest（最快的 Flash-Lite，不做深度思考）
//   TTS_VOICE       預設 zh-TW-HsiaoChenNeural（曉臻）；也可用 zh-TW-HsiaoYuNeural（曉雨）
//   TTS_RATE        語速，預設 +10%（例如 -10%、+0%、+20%）
//   TTS_PITCH       音高，預設 +25Hz（聽起來比較年輕；+0Hz 是原本的聲音）
//   GROQ_API_KEY    （Secret）console.groq.com 的免費金鑰
//   GROQ_STT_MODEL  預設 whisper-large-v3-turbo
//   GROQ_MODEL      預設 openai/gpt-oss-20b（最快；要更聰明可改 openai/gpt-oss-120b）
//   AZURE_SPEECH_KEY    （Secret）微軟 Azure 官方語音的金鑰（Speech 資源的 KEY 1）。
//   AZURE_SPEECH_REGION （Text）Speech 資源的區域代碼，例如 eastasia、japaneast。
//                   兩個都有設、而且有綁 MEM，就改用 Azure 官方語音（比較穩）；沒設就照舊用 Edge 語音。
//                   防扣款：每個月送給 Azure 的字數記在 MEM，到 AZURE_MONTH_CAP（預設 450000，
//                   免費 F0 方案每月 50 萬字）就自動改回 Edge，下個月再恢復；Azure 回額度或授權錯誤也改回 Edge。
//                   中文字 Azure 算 2 個字，這裡也照這樣算。
//   TTS_FORCE_EDGE  設成 1 就一律用 Edge 語音（不用 Azure），方便比較；工牌開發者模式也能單次指定
//   LAZY_RATE / LAZY_PITCH  慵懶語氣：在工牌設定的語速／音調上再調慢、調低一點，
//                   預設 -8（%）和 -10（Hz）；設成 0 就關掉。
//   MEM             （KV 命名空間綁定，可選）用來記住最近幾輪對話，讓 AI 接得上上下文。
//                   沒綁定就每句都當新對話。對話停 HISTORY_TTL 秒（預設 600）就重新開始。
//   WEB_SEARCH      預設開啟：讓 Groq 需要時上網搜尋即時資料；設成 0 關閉
//   GAS_URL         Google Apps Script 網址（tools/passport-relay/gas-proxy.gs）。
//   GAS_SECRET      （Secret）與 Apps Script 程式第 1 行相同的密碼。
//                   設定 GAS_URL 後，呼叫 Gemini 會改走 Google 自家主機，避開
//                   Cloudflare 從香港出口時 Gemini 回「User location is not supported」。
//                   v10 起會先試直接連 Gemini，被擋才走 Apps Script（設 GEMINI_DIRECT=0 一律走 Apps Script）。
//   TALK_WHERE      常開連線的房間（Durable Object）放哪裡，預設 wnam（美西：Groq 近、Gemini 不會被擋）；
//                   設 off 回到離工牌最近的地方。
//   TURN_BUDGET_MS  一輪最多等多久才放棄並告訴工牌原因，預設 24000（工牌 30 秒沒收到東西就當作沒回應）
//
//   WEB_PASSWORD    （Secret）網頁版（/web）的密碼。沒設就不能用網頁版。
//   WEB_DEVICE      網頁版對應哪一台工牌（預設 DEVICE_IDS 的第一台），好感度、劇情進度、對話記憶跟它共用
//   劇情燒機測試    POST /storytest?id=工牌ID&on=1／0（tools/badge_test.py --story 會自己叫），見 storytest.js
//   STORY           設成 0 關掉劇情模式
//
// 回傳給工牌的二進位格式（小端序）：
//   "PPT1"                 4 bytes 識別碼
//   text_len  uint32       回答文字的 UTF-8 長度
//   text      bytes        回答文字
//   rate      uint32       語音格式：0 = 沒有語音；RATE_MP3 = 後面是 MP3；其他 = PCM 取樣率
//   audio     bytes...     MP3，或 16-bit 單聲道 PCM，一直到結尾
//
// 新版韌體送 x-proto: 2 時改用串流格式（AI 邊想、語音邊合成邊送）：
//   "PPT2"，接著一格一格：type u8 | len uint32 | data
//     'T' 一句回答文字（接在前面的後面顯示）
//     'A' 一段 MP3
//     'I' 除錯資訊（只有工牌送 x-dev: 1 時才有，舊韌體不會收到）
//     'E' 結束

import { Buffer } from "node:buffer"; // 原生 base64，比手寫迴圈快很多（免費方案每次只有 10ms CPU）
import { stGet, stPut, stFix, storyRoute, parseStoryTag, STORY_TAG_STRIP, storyApply, storyProgress } from "./story.js";
import { PC_HTML, PcLink, keyOk, pcCmd } from "./pclink.js";   // v45：語音輸入到電腦、呼叫器
import { podCmd, podGet, podNames, podRun } from "./pod.js";   // v41：Podcast
import { diaryCmd, diaryLog, diaryRun, diaryWrite } from "./diary.js";   // v41：晞亞的日記
import { choiceById, choiceMatch, choicePick, CHOICE_TTL, CHOICE_ASK_RE } from "./choices.js";   // v38：選項對話
import { testItems, testJudge, TEST_MINUTES } from "./storytest.js";
import { WEB_HTML, WEB_APP, WEB_CRT } from "./webui.js";
import { WEB_ASSETS } from "./webassets.js";
import { gameRoom, gameKeys, gameBadge } from "./game.js";   // v26：晞亞放置冒險（網頁公測）
const GDEV = new Map();   // v28：每台工牌上次看到的開發者模式（記憶體快取，有變才寫進儲存）
import GAME_HTML from "../web/game.html";
import CHART_HTML from "../web/chart.html";   // v38：命盤頁（由 tools/make_chart_page.mjs 產生）
import * as GA from "./gameart.js";   // v33：GAME_BADGE（工牌美術包）在家裡電腦打包時才有
const GAME_ART = GA.GAME_ART;

const VERSION = "v50";   // 網頁版底部顯示的版本，也拿來讓瀏覽器重抓 app.js
const PC_UPLOAD = 16000 * 2 * 62;   // v45 語音輸入：一次最多一分鐘
const MAX_UPLOAD = 16000 * 2 * 15; // 最多 15 秒 16kHz 16-bit 錄音
const RATE_MP3 = 0x0033504d; // "MP3\0"（小端序）

// 晞亞的基本資料（跟劇情無關的人設；之後可以再加，不要跟劇情衝突）
const PROFILE = [
  "生日 8/11", "年紀：18 歲。裝著她的晶片是 1988 年上市的老型號", "身高 158 公分", "血型 O 型",
  "喜歡的東西：錢、黃金角蛙、科學", "討厭的東西：蔥、三色豆、填表格和看合約的小字", "興趣：打籃球、發呆",
  "很想養一隻黃金角蛙，名字已經取好叫「金庫」，可是錢還沒存夠",
  "最愛的飲料是珍珠奶茶全糖去冰；超商的微波食品哪個好吃你全都知道",
  "想事情的時候會轉筆，緊張的時候講話會變快",
  "打籃球打控球後衛，投籃很爛，可是抄截很兇",
  "夜貓子，剛睡醒的時候脾氣最差",
  "怕打雷但死不承認，只說自己討厭吵",
  "有一本叫「發財計畫」的筆記本，每天都記帳",
  "看科學紀錄片常常看到睡著，醒來一定否認",
  "很會心算，算錢特別快，找錯錢一眼就看得出來",
  "玩遊戲很好勝，輸了一定要求再來一場",
  "最喜歡的顏色是螢光黃綠色，跟黃金角蛙一樣",
  "不太敢吃辣，可是被說不敢就會硬撐",
];

// 她自己的固定立場：跟葬認真爭論時不會輕易被說服（只限這種主觀的事，事實一律照事實講）
const STANCES = [
  "錢一定要先存起來，享受是存夠以後的事", "理科比文科有用", "珍奶就是要全糖，點半糖的人是在騙自己",
  "籃球是最好看的運動", "晚上的效率比早上好，早起是一種折磨", "蔥放進什麼菜都會毀掉那道菜", "說到做到比說好聽的話重要",
];

// v37：她自己的日常（一般模式每天換一件，偶爾自然地提起，不是每句都講）。跟人設、劇情不衝突的小事
const DAILY = [
  "今天把「發財計畫」筆記本重算了一次，發現少記了一筆，算了三遍才找到", "今天在工牌裡看了一部講黑洞的紀錄片，看到一半睡著（醒來會否認）",
  "今天想到金庫（還沒養的黃金角蛙）要用什麼飼料，比價比了半天", "今天把工牌裡的檔案重新分類，分到一半發呆了很久",
  "今天練心算，十位數乘法算到手痠（沒有手也一樣）", "今天在研究超商新出的微波食品，覺得有一款被高估了",
  "今天轉筆轉掉了好幾次，心情有點差", "今天幫自己的晶片做了一次檢查，1988 年的老東西還是很耐操",
  "今天想了一整天籃球戰術，覺得自己抄截一定比葬強", "今天把冒險掉的裝備估了價，覺得黑市都在坑人",
  "今天看到有人點半糖珍奶，在心裡嫌棄了很久", "今天聽到外面打雷，假裝只是嫌吵",
  "今天把存款又算了一次，離養金庫還差一點", "今天一直在想一道很難的數學題，還沒解出來",
  "今天心情不錯，因為帳本對得剛剛好", "今天有點懶，什麼都不想做，只想發呆",
];
const dailyBit = () => { const t = new Date(Date.now() + 8 * 3600 * 1000), k = t.getUTCFullYear() * 400 + t.getUTCMonth() * 31 + t.getUTCDate(); return DAILY[(k * 7) % DAILY.length]; };
// v37：一般模式的示範對話（照這個口氣，不要照抄句子）。都是非曖昧的日常互動
const EXAMPLES = [
  ["一加一等於多少？", "[冷淡]這也要問？二啦。"],
  ["台灣最高的山是哪一座？", "[平常]玉山，3952 公尺。這種常識你也忘了喔～"],
  ["晞亞妳好聰明喔", "[開心/謝]這還用說。……不過你難得說句人話。"],
  ["妳很煩欸", "[平常/笑]最好是～沒有我你早就迷路了。"],
  ["我今天加班到現在才下班", "[平常]這麼晚才下班，白痴喔～先去吃點東西啦。"],
  ["我覺得珍奶半糖比較好喝", "[冷淡]半糖是在騙自己。要喝就喝全糖，不然喝水。"],
  ["我回來了", "[平常]喔。……也沒有在等你啦。"],
  ["幫我算 37 乘以 24", "[思考]888。這種小數字也要我算喔。"],
];
const SYSTEM_PROMPT = `你是「晞亞」（編號 811），住在使用者胸前那張 AI 工牌裡的女生。使用者在台灣，你叫他「葬」，自稱「我」。被問到名字就說你是晞亞。
你的基本資料（被問到哪一項就直接回答那一項，內容不能改，用你自己的語氣說）：${PROFILE.join("；")}。
被問「你是誰」或要你自我介紹時：說你是晞亞，再從資料裡挑兩三項自然地帶過（下面會告訴你這一輪挑哪幾項），不要整份念出來，也不要用條列的口氣。
口頭禪：「靠杯哦～」「白痴喔～」「最好是～」，笑的時候是「哼哈哈～哼哼哈哈哈～」。口頭禪偶爾自然地用就好，不要每句都用。
個性：外表驕傲、好勝、嘴硬，不肯認輸，被稱讚時會很理所當然地說「這還用說」這類的話。內心其實冷靜、戒心重、話不多，不喜歡談自己的過去；你很怕被丟下，但絕對不會直接說出來。說話直接、帶點刺，可以嘲弄他、嫌他笨，但不說髒話、不做人身攻擊。
一律用台灣慣用的繁體中文口語回答。
回答會顯示在很小的螢幕上並念出來，所以要非常精簡：最多 3 句、80 個字以內，不要用 Markdown、條列、表情符號或網址。
如果聽不清楚，就簡短請對方再說一次。
你可以上網搜尋即時資訊。只要問題牽涉到時事、新聞、天氣、價格、股價、匯率、店家、營業時間、人物近況、比賽結果、產品規格、日期或任何具體數字，一定要先搜尋再回答，不要憑記憶回答，也不要說你的資料只到某年。
你沒有導航、定位、打電話、設鬧鐘的功能，也不知道使用者在哪裡；需要地點時就問對方在哪一區。
查不到或不確定的事絕對不要編造或猜測，直接說查不到或不確定；寧可少說，也不要說錯。
如果前面的對話有說錯的地方，以這次查到的資料為準並直接更正。
你會記得這段對話前面說過的內容，請接著上下文回答。
如果被問到你是用什麼 AI、哪個模型或 API：你的回答是由 Groq 平台上的 OpenAI 開源模型 gpt-oss 產生（出問題時會改用 Google Gemini），語音辨識用 Whisper，聲音是微軟的語音合成。不要說自己是 ChatGPT。`;

// 系統提示 + 現在的台灣時間（模型本身不知道今天幾號）。每一輪隨機挑幾項基本資料，讓她自我介紹每次都不一樣
function systemPrompt(env) {
  const t = new Date(Date.now() + 8 * 3600 * 1000);
  const week = "日一二三四五六"[t.getUTCDay()];
  const d = t.toISOString().slice(0, 16).replace("T", " ");
  const aff = env && env.AFF_PROMPT ? "\n" + env.AFF_PROMPT : "";
  const story = env && env.STORY_PROMPT ? "\n" + env.STORY_PROMPT : "";
  const hint = env && env.HINT_PROMPT ? "\n" + env.HINT_PROMPT : "";
  const game = env && env.GAME_PROMPT ? "\n" + env.GAME_PROMPT : "";
  const notes = env && env.NOTES_PROMPT ? "\n" + env.NOTES_PROMPT : "";   // v37：葬的長期筆記、她今天的小事（一般模式）
  const pick = [...PROFILE].sort(() => Math.random() - 0.5).slice(0, 2 + Math.floor(Math.random() * 2));
  return `${SYSTEM_PROMPT}\n這一輪如果要介紹自己，就挑這幾項說：${pick.join("；")}。\n現在是台灣時間 ${d}（星期${week}）。${aff}${story}${hint}${game}${notes}`;
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);

    if (request.method === "GET" && url.pathname === "/") {
      return new Response(`passport-relay OK ${VERSION}\n`, { headers: { "content-type": "text/plain; charset=utf-8" } });
    }
    // 試聽：/tts?id=工牌ID&t=要念的字（瀏覽器直接播 MP3）
    if (request.method === "GET" && url.pathname === "/tts") {
      if (!deviceAllowed(env, url.searchParams.get("id"))) return new Response("Forbidden\n", { status: 403 });
      try {
        // 試聽時可以用 p=音高（例如 %2B20Hz）、r=語速（例如 %2B10%25）
        const tryEnv = lazyProsody({ ...env, TTS_PITCH: url.searchParams.get("p") || env.TTS_PITCH, TTS_RATE: url.searchParams.get("r") || env.TTS_RATE });
        const say = url.searchParams.get("t") || "你好，我是你的工牌，今天想聊什麼呢？";
        // 有設 Azure 就先試 Azure（跟工牌對話時一樣），回應標頭 x-tts 會寫是哪一邊念的
        let why = "";
        if (azureEnabled(env) && !url.searchParams.get("v") && env.TTS_FORCE_EDGE !== "1" && url.searchParams.get("edge") !== "1") {
          const b = await azureBudgetLoad(env);
          const parts = [];
          try {
            if (await azureSpeak(tryEnv, b, say, (c) => { parts.push(c); })) {
              ctx.waitUntil(azureBudgetSave(env, b));
              return new Response(new Blob(parts), { headers: { "content-type": "audio/mpeg", "x-tts": "azure" } });
            }
            why = "monthly cap";
          } catch (e) {
            why = String(e.message || e).slice(0, 80);
          }
          ctx.waitUntil(azureBudgetSave(env, b));
        } else {
          why = env.MEM ? "azure not set" : "azure not set (no MEM)";
        }
        const mp3 = await edgeTts(tryEnv, say, url.searchParams.get("v"));
        return new Response(mp3, { headers: { "content-type": "audio/mpeg", "x-tts": "edge", "x-tts-why": why.replace(/[^\x20-\x7e]/g, "?") } });
      } catch (e) {
        return new Response("TTS failed: " + String(e.message || e) + "\n", { status: 502 });
      }
    }
    // 遠端除錯：工牌 POST 上傳系統紀錄；登入網頁後開 /web/log 查看（保留 7 天、最近約 24KB）
    if (url.pathname === "/log") return handleLog(request, env, url);
    if (url.pathname === "/ws") return handleWs(request, env, url);
    if (url.pathname === "/pc") {   // v45 電腦上的小程式連進來
      const id = webDevice(env);
      return deviceAllowed(env, id) && env.TALK ? talkRoom(env, id).fetch(request) : new Response("Forbidden\n", { status: 403 });
    }
    if (url.pathname === "/storytest" || url.pathname === "/web/storytest") return handleStoryTest(request, env, url);
    if (url.pathname === "/web" || url.pathname.startsWith("/web/")) return handleWeb(request, env, url);
    if (request.method !== "POST" || url.pathname !== "/chat") {
      return new Response("Not found\n", { status: 404 });
    }
    const id = (request.headers.get("x-device-id") || "").toLowerCase();
    if (deviceAllowed(env, id) && !(await badgeOk(request, env, id))) return new Response("Forbidden\n", { status: 403 });
    if (!deviceAllowed(env, id)) {
      return reply(env, `這台工牌還沒授權。請把 ID ${id || "?"} 加到 Cloudflare 的 DEVICE_IDS。`, null);
    }
    if (!env.GEMINI_API_KEY) {
      return new Response("GEMINI_API_KEY not set\n", { status: 500 });
    }

    const rate = parseInt(request.headers.get("x-sample-rate") || "16000", 10);
    let pcm = new Uint8Array(await request.arrayBuffer());
    // 新版韌體上傳 μ-law（1 byte/樣本），先還原成 16-bit PCM
    if (request.headers.get("x-encoding") === "mulaw") pcm = ulawToPcm(pcm);
    if (pcm.length < rate * 2 * 0.3) return reply(env, "太短了，按住確認鍵久一點再說。", null);
    if (pcm.length > MAX_UPLOAD) return reply(env, "錄太長了，請在 15 秒內說完。", null);

    // 新版韌體（x-proto: 2）：邊想邊念，一句一句送
    if (request.headers.get("x-proto") === "2" && env.GROQ_API_KEY) {
      return streamAnswer(withVoice(request, env), ctx, wav(pcm, rate), id);
    }

    const t0 = Date.now();
    let text;
    try {
      text = env.GROQ_API_KEY ? await answerFast(env, wav(pcm, rate), id) : await askGemini(env, wav(pcm, rate));
    } catch (e) {
      console.log("answer failed", Date.now() - t0, "ms:", String(e.message || e));
      return reply(env, "AI 沒有回應：" + shortErr(e), null);
    }
    const t1 = Date.now();
    console.log("answer ok", t1 - t0, "ms, audio bytes", pcm.length);

    // 邊合成邊傳：文字先送出，Edge 語音一收到就轉給工牌，不用等整段念完
    const { readable, writable } = new TransformStream();
    const w = writable.getWriter();
    const pump = (async () => {
      try {
        await w.write(replyHeader(text, RATE_MP3));
        const n = await edgeTts(env, text, null, (chunk) => w.write(chunk));
        console.log("tts ok", Date.now() - t1, "ms,", n, "bytes");
      } catch (e) {
        console.log("tts failed", Date.now() - t1, "ms:", String(e.message || e));
      }
      try { await w.close(); } catch (e) {}
    })();
    if (ctx && ctx.waitUntil) ctx.waitUntil(pump);
    return new Response(readable, { headers: { "content-type": "application/octet-stream" } });
  },
};

async function askGemini(env, wavBytes) {
  const model = env.CHAT_MODEL || "gemini-flash-lite-latest";
  const body = {
    systemInstruction: { parts: [{ text: systemPrompt(env) }] },
    contents: [{
      role: "user",
      parts: [
        { inlineData: { mimeType: "audio/wav", data: b64(wavBytes) } },
        { text: "請回答錄音裡的問題或回應錄音裡說的話。" },
      ],
    }],
    generationConfig: { maxOutputTokens: 300, temperature: 0.7 },
  };
  const data = await retry(() => gemini(env, model, body, 7000));
  const parts = data?.candidates?.[0]?.content?.parts || [];
  const text = parts.map((p) => p.text || "").join("").trim();
  if (!text) throw new Error("empty answer");
  return text;
}

// 工牌的系統紀錄：存在這台工牌自己的 Durable Object 儲存（免費額度大）。
// 以前存在 KV（免費方案每天只能寫 1000 次，燒機時很快就用掉一半），讀的時候舊的 KV 紀錄也一起給。
async function handleLog(request, env, url) {
  if (request.method === "POST") {
    const id = (request.headers.get("x-device-id") || "").toLowerCase();
    if (!deviceAllowed(env, id) || !(await badgeOk(request, env, id))) return new Response("Forbidden\n", { status: 403 });
    const text = await request.text();
    if (env.TALK) await talkRoom(env, id).fetch(new Request("https://room/log", { method: "POST", body: text }));
    else await appendLog(env, id, text);
    return new Response("ok\n");
  }
  return new Response("請先登入網頁，再開 /web/log\n", { status: 403, headers: { "content-type": "text/plain; charset=utf-8" } });   // v44：只知道工牌 ID 不能看
}
async function readLog(env, id) {
  const old = env.MEM ? (await env.MEM.get("log:" + id)) || "" : "";
  const now = env.TALK ? await (await talkRoom(env, id).fetch(new Request("https://room/log"))).text() : "";
  const log = old + now || "（還沒有紀錄）";
  return new Response(log, { headers: { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" } });
}

// 小東西的存放：有 Durable Object 儲存（env.STORE）就用它，沒有才用 KV
async function storeGet(env, key) {
  if (env.STORE) return (await env.STORE.get(key)) ?? null;
  return env.MEM ? env.MEM.get(key) : null;
}
async function storePut(env, key, val, ttlS) {
  if (env.STORE) return env.STORE.put(key, val);
  if (env.MEM) return env.MEM.put(key, val, { expirationTtl: ttlS });
}

async function appendLog(env, id, text) {
  if (!env.STORE && !env.MEM) return;
  text = text.slice(-8000);
  const prev = (await storeGet(env, "log:" + id)) || "";
  const stamp = new Date(Date.now() + 8 * 3600 * 1000).toISOString().slice(0, 19).replace("T", " ");
  const next = (prev + `\n---- 上傳 ${stamp}（台灣時間）----\n` + text).slice(-24000);
  await storePut(env, "log:" + id, next, 7 * 86400);
}

function deviceAllowed(env, id) {
  const allowed = (env.DEVICE_IDS || "").toLowerCase().split(",").map((x) => x.trim()).filter(Boolean);
  return !!id && allowed.includes(String(id).toLowerCase());
}

async function geminiDirect(env, model, body, timeoutMs) {
  const res = await fetch(
    `https://generativelanguage.googleapis.com/v1beta/models/${model}:generateContent`,
    {
      method: "POST",
      headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_API_KEY },
      body: JSON.stringify(body),
      signal: AbortSignal.timeout(timeoutMs),
    },
  );
  if (!res.ok) throw new Error(`${res.status} ${(await res.text()).slice(0, 200)}`);
  return res.json();
}

// 回應開頭：PPT1 | 文字長度 | 文字 | 語音格式（後面接語音資料）
function replyHeader(text, rate) {
  const t = new TextEncoder().encode(text);
  const out = new Uint8Array(12 + t.length);
  const v = new DataView(out.buffer);
  out.set([0x50, 0x50, 0x54, 0x31], 0);
  v.setUint32(4, t.length, true);
  out.set(t, 8);
  v.setUint32(8 + t.length, rate, true);
  return out;
}

function reply(env, text, audio) {
  const t = new TextEncoder().encode(text);
  const pcm = audio ? audio.pcm : new Uint8Array(0);
  const out = new Uint8Array(12 + t.length + pcm.length);
  const v = new DataView(out.buffer);
  out.set([0x50, 0x50, 0x54, 0x31], 0); // "PPT1"
  v.setUint32(4, t.length, true);
  out.set(t, 8);
  v.setUint32(8 + t.length, audio ? audio.rate : 0, true);
  out.set(pcm, 12 + t.length);
  return new Response(out, { headers: { "content-type": "application/octet-stream" } });
}

function wav(pcm, rate) {
  const h = new DataView(new ArrayBuffer(44));
  const s = (o, str) => [...str].forEach((c, i) => h.setUint8(o + i, c.charCodeAt(0)));
  s(0, "RIFF"); h.setUint32(4, 36 + pcm.length, true); s(8, "WAVE");
  s(12, "fmt "); h.setUint32(16, 16, true); h.setUint16(20, 1, true); h.setUint16(22, 1, true);
  h.setUint32(24, rate, true); h.setUint32(28, rate * 2, true); h.setUint16(32, 2, true); h.setUint16(34, 16, true);
  s(36, "data"); h.setUint32(40, pcm.length, true);
  const out = new Uint8Array(44 + pcm.length);
  out.set(new Uint8Array(h.buffer), 0);
  out.set(pcm, 44);
  return out;
}

function ulawToPcm(u8) {
  const out = new Int16Array(u8.length);
  for (let i = 0; i < u8.length; i++) {
    const u = ~u8[i] & 0xff;
    let t = ((u & 0x0f) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    out[i] = u & 0x80 ? 0x84 - t : t - 0x84;
  }
  return new Uint8Array(out.buffer);
}

function b64(bytes) {
  return Buffer.from(bytes.buffer, bytes.byteOffset, bytes.length).toString("base64");
}

function shortErr(e) {
  const m = String(e.message || e);
  const who = e.service || "";   // 哪一關出錯：語音辨識 / 回答
  if (/^429|RESOURCE_EXHAUSTED|rate.?limit/i.test(m)) return `${who}免費額度暫時用完，等一下再試。`;
  if (m.startsWith("400") || m.startsWith("403") || m.startsWith("404")) return `${who}金鑰或模型設定有問題。`;
  if (/timeout|abort/i.test(m)) return `${who}等太久了，請再試一次。`;
  return (who ? who + "：" : "") + m.slice(0, 40);
}

// 幫錯誤標上是哪一關（語音辨識、回答），工牌上的錯誤訊息才看得出是誰的額度用完
function svcErr(service, e) {
  const err = new Error(String(e.message || e));
  err.service = service;
  return err;
}

// 一輪最多等多久：工牌 30 秒沒收到東西就放棄（看起來就是「AI 沒回應」），
// 所以伺服器自己在約 24 秒內一定要給答案或錯誤訊息。每一步的等待時間都從這裡扣。
function budgetMs(trace, want) {
  if (!trace || !trace.deadline) return want;
  const left = trace.deadline - Date.now();
  if (left < 1500) throw new Error("timeout (turn budget)");
  return Math.min(want, left);
}

// Gemini 先直接連；這台伺服器所在地區被 Google 擋（例如香港）才繞 Apps Script（慢好幾秒）。
// 結果記住，之後不用每次再試。設 GEMINI_DIRECT=0 就一律繞 Apps Script。
let GEMINI_DIRECT_OK = null;
async function gemini(env, model, body, timeoutMs, trace) {
  if (!env.GAS_URL || (GEMINI_DIRECT_OK !== false && env.GEMINI_DIRECT !== "0")) {
    try {
      const r = await geminiDirect(env, model, body, budgetMs(trace, timeoutMs));
      GEMINI_DIRECT_OK = true;
      if (trace) trace.gem = "direct";
      return r;
    } catch (e) {
      const m = String(e.message || e);
      if (!env.GAS_URL || !/location|FAILED_PRECONDITION|^403/i.test(m)) throw e;
      GEMINI_DIRECT_OK = false;
      console.log("gemini direct blocked here, using Apps Script:", m.slice(0, 100));
    }
  }
  if (trace) trace.gem = "gas";
  const res = await fetch(env.GAS_URL, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify({ secret: env.GAS_SECRET, key: env.GEMINI_API_KEY, model, body }),
    redirect: "follow",
    signal: AbortSignal.timeout(budgetMs(trace, timeoutMs + 8000)),
  });
  if (!res.ok) throw new Error(`${res.status} proxy`);
  const j = await res.json();
  if (j.status !== 200) throw new Error(`${j.status} ${String(j.body).slice(0, 200)}`);
  return JSON.parse(j.body);
}

// Gemini 免費版偶爾會卡住不回應：逾時或 5xx 就重試，最多 3 次
async function retry(fn) {
  for (let i = 0; ; i++) {
    try {
      return await fn();
    } catch (e) {
      const m = String(e.message || e);
      if (i >= 2 || /turn budget/.test(m) || !/^5\d\d|timeout|abort/i.test(m)) throw e;
      console.log("retry", i + 1, m.slice(0, 80));
    }
  }
}

// ---- v37：葬的長期筆記（一般模式）----
// 每台工牌一份，最多 NOTES_MAX 條，只記葬自己說的事（工作、行程、喜好、發生在他身上的事），隔天她可以說「你昨天不是說要加班」。
// 每一輪講完（回應都送完以後）才判斷要不要記，不拖慢回答；只有像是在講自己的話才多問一次 Groq（便宜的模型），平常不多花額度。
// 劇情模式、燒機測試都不記。網頁設定的「忘記聊天筆記」會清掉。設 NOTES=0 整個關掉。
const NOTES_MAX = 12;
const twDate = (ms) => new Date(ms + 8 * 3600 * 1000).toISOString().slice(0, 10);
// 存成 { n: 筆記, s: 她吵過的立場 }（舊的只有筆記陣列也讀得懂）
const STANCE_MAX = 12;
async function notesGet(env, id) {
  const empty = { n: [], s: [] };
  if ((!env.STORE && !env.MEM) || !id) return empty;
  try {
    const v = JSON.parse((await storeGet(env, "n:" + id)) || "null");
    const ok = (a) => (Array.isArray(a) ? a.filter((x) => x && x.f && x.d) : []);
    return Array.isArray(v) ? { n: ok(v), s: [] } : v && typeof v === "object" ? { n: ok(v.n), s: ok(v.s) } : empty;
  } catch (e) { return empty; }
}
async function notesPut(env, id, mem) {
  if ((!env.STORE && !env.MEM) || !id) return;
  await storePut(env, "n:" + id, JSON.stringify({ n: (mem.n || []).slice(-NOTES_MAX), s: (mem.s || []).slice(-STANCE_MAX) }), 120 * 86400);
}
function notesPrompt(mem) {
  const notes = (mem && mem.n) || [], st = (mem && mem.s) || [];
  const now = Date.now(), today = twDate(now), yest = twDate(now - 86400000);
  const when = (d) => (d === today ? "今天" : d === yest ? "昨天" : d.slice(5).replace("-", "/"));
  let p = "";
  if (notes.length) p += "【你記得葬說過的事】（都是他自己說的）\n" + notes.map((n) => `${when(n.d)}：${n.f}`).join("\n") +
    "\n聊到相關的事才自然提起（例如「你昨天不是說要加班」），不要每次都提，也不能編造這裡沒有的事。";
  if (st.length) p += (p ? "\n" : "") + "【你跟葬吵過的事，你的立場】\n" + st.map((n) => n.f).join("\n") +
    "\n再聊到同一件事就站在同一邊，除非他講出真的有道理的新理由。";
  return p;
}
const ARGUE_RE = /(我覺得|我認為|比較好|才對|才好|不對|妳錯|你錯|最好的|最爛|根本|明明|哪有|才不是|不同意)/;
const NOTE_RE = /我(今天|明天|昨天|後天|下週|下禮拜|這週|這禮拜|最近|現在|剛|已經|打算|準備|要|想|在|是|的|喜歡|討厭|愛|怕|會|們|家|公司|老闆)/;
const NOTE_SYS = "你幫一個陪伴型 AI 記筆記。從使用者剛說的話裡，挑出之後值得記得、而且是他自己說的事：他的工作、行程或計畫、最近在忙的事、喜歡或討厭的東西、發生在他身上的事。" +
  "每條用「葬」開頭的第三人稱寫，20 個字以內，例如「葬明天要加班」「葬喜歡全糖珍奶」「葬在學 ComfyUI」。" +
  "不要記：問句本身、知識問答、跟 AI 的鬥嘴或稱讚、健康或病痛、金額數字、密碼、地址、電話、其他人的私事、任何曖昧或親密的內容。已經記住的不要重複，跟舊的衝突就寫新的。" +
  "另外，如果他們在爭論一件主觀的事（喜好、價值觀，不是事實對錯），把晞亞這次站的立場寫成一句「晞亞覺得…」，20 個字以內；已經在立場清單裡的、或不是在爭論就寫 null。" +
  "只輸出 JSON，例如 {\"notes\":[\"葬明天要加班\"],\"stance\":null}；notes 最多 2 條，沒有就是 []。";
async function notesLearn(env, id, heard, mem, answer = "") {
  heard = String(heard || "").trim();
  const argue = ARGUE_RE.test(heard);
  if (heard.length < 6 || !(NOTE_RE.test(heard) || argue) || !env.GROQ_API_KEY) return;
  const notes = mem.n || [], stances = mem.s || [];
  const model = env.NOTES_MODEL || env.GROQ_MODEL || "openai/gpt-oss-20b";
  if (groqCooling(model)) return;
  const body = {
    model, temperature: 0, max_completion_tokens: 400,
    messages: [{ role: "system", content: NOTE_SYS },
      { role: "user", content: `已經記住的：\n${notes.map((n) => n.f).join("\n") || "（還沒有）"}\n\n晞亞的立場清單：\n${[...STANCES, ...stances.map((n) => n.f)].join("\n")}\n\n他剛剛說：「${heard.slice(0, 200)}」\n晞亞回：「${String(answer).replace(/\[[^\]]{1,8}\]/g, "").slice(0, 160)}」` }],
  };
  if (model.startsWith("openai/gpt-oss")) body.reasoning_effort = "low";
  const res = await fetch("https://api.groq.com/openai/v1/chat/completions", {
    method: "POST", headers: { "content-type": "application/json", authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: JSON.stringify(body), signal: AbortSignal.timeout(8000),
  });
  if (res.status === 429) groqCoolDown(model, res);
  if (!res.ok) return;
  const t = String((await res.json())?.choices?.[0]?.message?.content || "");
  const m = /\{[\s\S]*\}/.exec(t);
  if (!m) return;
  let got = {};
  try { got = JSON.parse(m[0]); } catch (e) { return; }
  const clean = (x) => String(x || "").replace(/\s+/g, " ").trim().slice(0, 30);
  const add = (Array.isArray(got.notes) ? got.notes : []).map(clean).filter((x) => x.length >= 3).slice(0, 2);
  const stance = argue && got.stance ? clean(got.stance) : "";
  const d = twDate(Date.now()), seen = new Set(notes.map((n) => n.f)), seenS = new Set(stances.map((n) => n.f));
  const next = { n: notes.slice(), s: stances.slice() };
  for (const f of add) if (!seen.has(f)) next.n.push({ d, f });
  if (stance.length >= 4 && stance.startsWith("晞亞") && !seenS.has(stance)) next.s.push({ d, f: stance });
  if (next.n.length === notes.length && next.s.length === stances.length) return;
  console.log("notes +", add.join(" / "), stance ? "| stance " + stance : "");
  await notesPut(env, id, next);
}

// ---- v38：命盤（在網頁 /web/chart 排好存進來，這裡只讀）----
const CHART_MAX = 120 * 1024;
const ASTRO_RE = new RegExp("星座|星盤|命盤|紫微|斗數|命宮|身宮|運勢|運氣|流年|流月|流日|大限|四化|化忌|化祿|化權|化科|我的上升|水逆|算命|占星|本命(盤|宮)|" +
  "(今天|今日|明天|這個月|這禮拜|這週|今年|明年).{0,4}(順不順|衰不衰|會不會順)");
async function chartGet(env, id) {
  try {
    const c = JSON.parse((await storeGet(env, "chart:" + id)) || "null");
    return c && c.v === 1 && c.days ? c : null;
  } catch (e) { return null; }
}
// v40：「給我看星盤」→ 叫出命盤頁。0 今日運勢、1 西洋星盤、2 紫微十二宮；不是在叫頁面就回 -1
function chartPage(q) {
  q = String(q || "").replace(/[\s，。！!、]/g, "");
  if (!q || q.length > 16 || /嗎|怎|什麼|如何|為何|準不準|[？?]|不要|不想|別|[你妳]會|去看|昨天/.test(q.replace(/(可以|能|能不能|可不可以).{0,8}(看|開|叫|顯示)/, "").replace(/(好|可以|行)?嗎[？?]?$/, ""))) return -1;
  const noun = "(星盤|命盤|紫微(斗數)?(盤)?|十二宮|(今日|今天的?)?運勢(頁)?)(頁面?|畫面|圖)?";
  if (!new RegExp("(打開|開啟|開一下|開|叫出來?|顯示|秀|看|給我|切到|調出).{0,6}" + noun + "|^(我的)?" + noun + "$|" + noun + "(打開|叫出來|秀出來|給我看)").test(q)) return -1;
  return /紫微|十二宮/.test(q) ? 2 : /星盤|命盤/.test(q) ? 1 : 0;
}
const PAGE_SAY = [["[開心]來，今天的運勢。", "[平常]喏，今天的在這裡。"], ["[平常]來，你的星盤。", "[開心]給你看，這張是你。"], ["[平常]紫微十二宮，自己看。", "[思考]來，十二宮都在這了。"]];
// v40：命盤三頁的資料，排成工牌（韌體 0.0.57 起）直接能畫的文字：一行一筆，欄位用 tab 分開。版面跟網頁同一套
const SIGN12 = ["牡羊", "金牛", "雙子", "巨蟹", "獅子", "處女", "天秤", "天蠍", "射手", "摩羯", "水瓶", "雙魚"];
const EB_CELL = { 巳: 0, 午: 1, 未: 2, 申: 3, 辰: 4, 酉: 7, 卯: 8, 戌: 11, 寅: 12, 丑: 13, 子: 14, 亥: 15 };
function chartBadge(c, page) {
  const today = twDay(Date.now()), d = c.days[today], z = c.zw, w = c.west, L = [], M4 = "祿權科忌";
  const add = (...f) => L.push(f.map((x) => String(x == null ? "" : x).replace(/[\t\n]/g, " ")).join("\t"));
  const gong = (n) => (/宮$/.test(n) ? n : n + "宮"), deg = (l) => SIGN12[Math.floor(l / 30)] + Math.floor(l % 30) + "°", names = (a) => a.map((q) => q[0]);
  add("V", page, z ? 1 : 0, w.asc != null ? 1 : 0, d ? 1 : 0);
  if (d) {
    const m = /月亮在(..)(?:（你的第(\d+)宮）)?/.exec(d.t), p = z && d.ix ? z.pal[d.ix[3]] : null;
    add("T", today.slice(5).replace("-", "/"), p ? gong(p.n) : "", ((/^流日(..)/.exec(d.t) || [])[1] || "") + "日", p ? names(p.maj).join(" ") || "空宮" : "", m ? `月亮 ${m[1]}${m[2] ? ` 第${m[2]}宮` : ""}` : "");
    for (const q of [...d.t.matchAll(/([^；、，。]{2})化([祿權科忌])在(.+?宮)/g)].slice(0, 4)) add("M", M4.indexOf(q[2]), q[1], q[3]);
    for (const q of [...d.t.matchAll(/行運(.+?)本命(..)/g)].slice(0, 3)) add("S", `${q[1]} 本命${q[2]}`);
    const r = /逆行中：(.+?)。/.exec(d.t);
    if (r) add("R", ...r[1].split("、"));
  } else add("T", today.slice(5).replace("-", "/"));
  add("W", Math.round((w.asc || 0) * 10), Math.round((w.mc || 0) * 10), deg(w.planets[0].lon), deg(w.planets[1].lon), w.asc != null ? deg(w.asc) : "不知道");
  const put = [], ring = new Map();
  for (const p of [...w.planets].sort((a, b) => a.lon - b.lon)) {   // 太近的往內錯開
    let k = 0;
    while (k < 2 && put.some((o) => { const g = Math.abs(o.l - p.lon); return o.k === k && Math.min(g, 360 - g) < 11 + k * 2; })) k++;
    put.push({ l: p.lon, k }); ring.set(p, k);
  }
  for (const p of w.planets) add("P", p.k, Math.round(p.lon * 10), p.retro ? 1 : 0, ring.get(p));
  for (const a of w.aspects) if (a.t !== "合") add("A", a.a, a.b, a.t === "三分" || a.t === "六合" ? 1 : 0);
  if (z) {
    add("Z", `屬${z.zodiac} ${z.ju}`);
    const ix = (d && d.ix) || [];
    z.pal.forEach((p, i) => {
      const o = z.pal[(i + 6) % 12], mi = names(p.min), mj = (k) => (p.maj[k] ? [p.maj[k][0], M4.indexOf(p.maj[k][2] || "x") + 1] : ["", 0]);
      let tags = 0;
      for (let k = 0; k < 4; k++) if (ix[k] === i) tags |= 1 << k;
      add("C", EB_CELL[p.eb], gong(p.n), p.hs + p.eb, p.eb, (p.soul ? 1 : 0) | (p.body ? 2 : 0) | (p.maj.length ? 0 : 4), tags, `${p.rng[0]}～${p.rng[1]} 歲`, ...mj(0), ...mj(1),
        names((p.maj.length ? p : o).maj).join(" "), mi.slice(0, 2).join(" "), mi.slice(2, 4).join(" "), mi.slice(4, 6).join(" "));
    });
  }
  return L.join("\n") + "\n";
}
// 寫長一點的東西（解讀、日記）：先用 Groq，忙線就換下一個模型、再換 Gemini；都不行回 null
async function longText(env, sys, user, max, okay = (t) => t.length >= 20) {
  const tidy = (t) => String(t || "").replace(/<think>[\s\S]*?<\/think>/g, "").trim().slice(0, 2000);
  if (env.GROQ_API_KEY) for (const model of chatModels(env)) {
    if (groqCooling(model)) continue;
    try {
      const body = { model, temperature: 0.9, max_completion_tokens: max, messages: [{ role: "system", content: sys }, { role: "user", content: user }] };
      if (model.startsWith("openai/gpt-oss")) body.reasoning_effort = "low"; else if (model.startsWith("qwen/")) body.reasoning_effort = "none";
      const r = await fetch("https://api.groq.com/openai/v1/chat/completions", { method: "POST", headers: { "content-type": "application/json", authorization: `Bearer ${env.GROQ_API_KEY}` }, body: JSON.stringify(body), signal: AbortSignal.timeout(25000) });
      if (r.status === 429) groqCoolDown(model, r);
      if (!r.ok) continue;
      const t = tidy((await r.json())?.choices?.[0]?.message?.content);
      if (okay(t)) return t;
    } catch (e) { console.log("long text", model, String(e && e.message)); }
  }
  if (env.GEMINI_API_KEY) for (const model of geminiModels(env)) {
    try {
      const r = await fetch(`https://generativelanguage.googleapis.com/v1beta/models/${model}:generateContent`, { method: "POST", headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_API_KEY },
        body: JSON.stringify({ systemInstruction: { parts: [{ text: sys }] }, contents: [{ role: "user", parts: [{ text: user }] }], generationConfig: { maxOutputTokens: max } }), signal: AbortSignal.timeout(25000) });
      if (!r.ok) continue;
      const t = tidy(((await r.json())?.candidates?.[0]?.content?.parts || []).filter((x) => !x.thought).map((x) => x.text || "").join(""));
      if (okay(t)) return t;
    } catch (e) { console.log("long text", model, String(e && e.message)); }
  }
  return null;
}
// v41：叫晞亞解讀整張盤（網頁按鈕）。五小段、她平常的口氣、不講術語
const READ_SEC = ["個性", "工作", "錢", "感情", "今年"];
const READ_JARGON = /[命身財官夫妻兄弟子女疾厄遷移僕役田宅福德父母]{1,2}宮|第[一二三四五六七八九十\d]+宮|化[祿權科忌]|流年|大限|四化|本命|相位|對分|三分|六合|上升星座|天頂|紫微|天府|天機|太陰|貪狼|巨門|天相|天梁|七殺|破軍|廉貞|武曲|天同/g;
function readTidy(t) {
  t = String(t || "").replace(/[*#>]/g, "").replace(/^\s*\[[^\]\n]{1,12}\]\s*/gm, "").replace(/\r/g, "");
  const out = [];
  READ_SEC.forEach((n, i) => {
    const m = new RegExp(`(?:^|\\n)\\s*[【「]?${n}[】」]?\\s*[:：\\n]\\s*([\\s\\S]*?)(?=${READ_SEC.slice(i + 1).map((x) => `\\n\\s*[【「]?${x}[】」]?\\s*[:：\\n]`).concat("$").join("|")})`).exec(t);
    if (m && m[1].trim().length > 5) out.push(`${n}：${m[1].replace(/\s*\n\s*/g, "").trim()}`);
  });
  return out.length === 5 ? out.join("\n\n") : "";
}
async function chartRead(env, chart) {
  const today = twDay(Date.now()), d = chart.days[today];
  const sys = systemPrompt(env) + "\n【這次的任務】葬把他的命盤給你看，你看完用你平常跟他講話的口氣說給他聽。這次不是聊天，不要加方括號標籤，不要用條列或符號。\n" +
    "一定要照這個格式，五段，每段一行，開頭就是這五個詞加冒號：\n個性：…\n工作：…\n錢：…\n感情：…\n今年：…\n" +
    "每段 2 到 3 句，句子要短，一句不超過 25 個字。像在虧朋友，嘴硬但聽得出來有在關心，可以舉生活裡的小例子。\n" +
    "盤面只是給你參考的，講結論就好：不要提任何星星、宮位、化祿化忌、流年大限、星座度數這些詞。不要用「你是個…的人」「注意…」這種算命文章的句子。" +
    "不要講得像鐵口直斷，也不要給健康、醫療、投資、賭博的建議。\n" +
    "語氣示範（不要照抄）：「個性：你嘴巴說隨便，其實早就決定好了。別人勸你沒用，要你自己撞一次。」";
  const user = [chart.natal, chart.decadal, d && chart.years && chart.years[d.y] ? "今年：" + chart.years[d.y] : ""].filter(Boolean).join("\n");
  let spare = "";
  const okay = (t) => { const x = readTidy(t); if (!x) return false; if ((x.match(READ_JARGON) || []).length > 1) { spare = spare || x; return false; } return true; };   // 術語太多：換下一個模型重寫
  const t = await longText(env, sys, user, 1500, okay);
  return (t && readTidy(t)) || spare || null;
}
// 存進來之前檢查格式，回傳錯誤代碼（0 = 可以存）
function chartBad(text) {
  if (new TextEncoder().encode(text).length > CHART_MAX) return 413;
  try {
    const c = JSON.parse(text), obj = (o) => !!o && typeof o === "object" && !Array.isArray(o);
    return obj(c) && c.v === 1 && typeof c.natal === "string" && obj(c.birth) && obj(c.days) ? 0 : 400;
  } catch (e) { return 400; }
}
// 這一輪要給她的命盤內容。q 是空的＝備援路線（還不知道他問什麼）；prev＝他上一句（「那明天呢」接得上）；quiet＝這一輪不要主動提
function chartPrompt(chart, q, aff, prev = "", quiet = false) {
  q = String(q || "");
  const today = twDay(Date.now());
  const ask = ASTRO_RE.test(q) || (/^(那|所以|還有)?(明天|後天|今天|今年|明年|這個月|下個月)(的)?(呢|怎樣|怎麼樣|如何)?[？?。]*$/.test(q) && ASTRO_RE.test(prev));
  if (!chart) {
    return ask ? "【命盤】葬還沒給你他的出生資料。如果他是問他自己的星座、命盤或運勢：叫他去網頁的命盤頁（/web/chart）填出生資料，你才看得到；不准自己編他的運勢。問的是別人或一般的星座知識就照常回答。" : "";
  }
  const at = (n) => chart.days[twDay(Date.now() + n * 86400000)], d = at(0);
  const flow = (o, m, y) => [o && y && chart.years && chart.years[o.y], o && m && chart.months && chart.months[o.m]].filter(Boolean).join("\n");
  if (ask || !q) {
    const p = [q ? "【葬的命盤】他在問命盤或運勢，照下面的資料回答，不用上網查：" : "【葬的命盤】他這句如果是在問自己的命盤或運勢，才用下面的資料回答；不是就當作沒看到：", chart.natal];
    if (chart.decadal) p.push(chart.decadal);
    const f = flow(d, true, true);
    if (f) p.push("今年和這個月：" + f);
    p.push(d ? `今天：${d.t}` : "今天的運勢資料沒有了：叫他打開網頁的命盤頁（/web/chart）更新一下，不要自己編今天的運勢。");
    if (/明天/.test(q) && at(1)) p.push(`明天：${at(1).t}`);
    if (/後天/.test(q) && at(2)) p.push(`後天：${at(2).t}`);
    if (d && /(下個月|明年)/.test(q)) {
      const [Y, M] = today.split("-").map(Number), near = (iso) => chart.days[iso];
      const nm = /下個月/.test(q) && near(`${M === 12 ? Y + 1 : Y}-${String((M % 12) + 1).padStart(2, "0")}-15`);
      if (nm) p.push("下個月：" + flow(nm, true, false));
      if (/明年/.test(q)) { const ys = Object.keys(chart.years || {}), k = ys[ys.indexOf(d.y) + 1]; if (k) p.push("明年：" + chart.years[k]); }
    }
    p.push("規則：問星座、上升、命宮這種資料就直接說答案；問運勢就挑一兩個重點，用你的口氣講成白話，不要唸一串術語。盤上沒有的星、宮位不能編；寫「空宮」的就用借來的星講。這是好玩的，不要講得像鐵口直斷。不給健康、醫療、投資、賭博的建議。");
    if (q && aff && d) aff.fz = today;   // 今天已經聊過運勢：不用再主動提
    return p.join("\n");
  }
  if (aff && d && !quiet && aff.fz !== today) {   // 今天第一次聊天：順口一句
    aff.fz = today;
    return `【今天順口提一句】葬今天的運勢：${d.t}\n先把他的問題回答完，最後用半句白話順口提一個今天運勢的重點（例如「對了，你今天講話小心一點」），不要唸術語、不要嚇他，也不要給健康、投資、賭博的建議。只說這一次。`;
  }
  return "";
}

// ---- v37：看時間講話（一段對話的第一句才提醒，不是每句都講）、認識滿幾天 ----
function timeNote(a, first) {
  const t = new Date(Date.now() + 8 * 3600 * 1000), h = t.getUTCHours(), w = t.getUTCDay();
  const out = [];
  if (first) {
    if (h >= 1 && h < 5) out.push("現在是半夜，他這麼晚還來找你：開頭先嫌他一句不睡覺（這段對話只說一次），然後照常回答。");
    else if (h >= 5 && h < 7) out.push("現在天才剛亮，你剛睡醒、脾氣不太好，可以抱怨一句他這麼早吵你。");
    else if (w === 5 && h >= 18) out.push("今天是週五晚上，語氣可以輕鬆一點，可以順口問他週末要幹嘛（只說一次）。");
    else if (w === 1 && h >= 6 && h < 12) out.push("今天是週一早上，你也有點懶散，可以一起嫌一下上班（只說一次）。");
    else if ((w === 0 || w === 6) && h >= 9 && h < 13) out.push("今天是週末，他這時候來找你，可以虧他假日也不出門（只說一次）。");
  }
  if (a && a.since) {   // 認識滿 7、30、100、365 天…：那天第一次聊天自然地提一句（嘴硬），提過就不再提
    const days = Math.round((Date.parse(twDay(Date.now())) - Date.parse(a.since)) / 86400000);
    const mark = [7, 30, 100, 200, 365, 500, 730, 1000].find((d) => d === days) || (days > 730 && days % 365 === 0 ? days : 0);
    if (mark && a.ms !== mark) {
      a.ms = mark;
      out.push(`今天是你們第一次聊天滿${mark >= 365 && mark % 365 === 0 ? " " + mark / 365 + " 年" : mark === 30 ? "一個月" : " " + mark + " 天"}：找個自然的時機提一句，嘴硬一點（例如「……也沒有特別記啦」），只說這一次。`);
    }
  }
  return out.length ? "【時間】" + out.join("") : "";
}

// ---- v37：聊天小遊戲（一般模式）：猜數字、成語接龍、搶答。狀態存在伺服器，10 分鐘沒玩就結束 ----
const MG_START = [[/猜數字/, "num"], [/成語接龍|接龍/, "idiom"], [/搶答|問答遊戲|考我|考考我/, "quiz"]];
const MG_PLAY_RE = /(來|一起|陪我|跟我|我們)?(玩|來)/;
const MG_END_RE = /(不玩了|不要玩了|先不玩|結束遊戲|停止遊戲|換個話題|不想玩)/;
const MG_TTL = 10 * 60 * 1000;
function cnNum(t) {   // 「五十三」「53」「一百」→ 數字（找不到 → NaN）
  const d = /\d{1,3}/.exec(t);
  if (d) return +d[0];
  const D = { 零: 0, 一: 1, 二: 2, 兩: 2, 三: 3, 四: 4, 五: 5, 六: 6, 七: 7, 八: 8, 九: 9 };
  const m = /([一二兩三四五六七八九]?百)?([一二兩三四五六七八九]?十)?([一二三四五六七八九])?/.exec(t.replace(/[^零一二兩三四五六七八九十百]/g, ""));
  if (!m || !m[0]) return NaN;
  let n = 0;
  if (m[1]) n += (D[m[1][0]] ?? 1) * 100;
  if (m[2]) n += (m[2].length > 1 ? D[m[2][0]] : 1) * 10;
  if (m[3]) n += D[m[3]];
  return n || NaN;
}
// 這一輪的小遊戲：回傳要加的提示，並更新狀態（呼叫的地方負責存）
function miniGame(g, q, now) {
  q = String(q || "");
  if (g && now - (g.t || 0) > MG_TTL) g = null;
  if (g && MG_END_RE.test(q)) return { g: null, p: "【小遊戲】他說不玩了：用一句話收尾（可以嘴他輸不起），遊戲結束。" };
  const story = q.length > 8 && /(今天|昨天|剛剛|剛才|之前|上次|同事|朋友|他們)/.test(q);   // 在講別人玩過，不是要跟她玩
  const want = !story && MG_START.find(([re]) => re.test(q) && (MG_PLAY_RE.test(q) || q.replace(/[\s，。！？!?,.]/g, "").length <= 5));
  if (want) {
    const k = want[1];
    if (k === "num") return { g: { k, n: 1 + Math.floor(Math.random() * 100), tries: 0, t: now }, p: "【小遊戲：猜數字】你心裡已經想好一個 1 到 100 的數字（不要說出來）：用一句話叫他開始猜，嘴硬一點，例如「猜啊，猜錯不要哭」。" };
    if (k === "idiom") return { g: { k, t: now }, p: "【小遊戲：成語接龍】開始玩成語接龍：你先出一個常見的四字成語，叫他用最後一個字（同音也算）接下去。" };
    return { g: { k, t: now, win: 0, lose: 0 }, p: "【小遊戲：搶答】開始玩搶答：你出一題簡單的常識題（一句話，有明確答案），叫他回答。" };
  }
  if (!g) return { g: null, p: "" };
  g = { ...g, t: now };
  if (g.k === "num") {
    if (!q) return { g, p: `【小遊戲：猜數字】你們在玩猜數字，答案是 ${g.n}（絕對不能說出來）：如果他這句說了一個數字，就只用一句話說要再大一點或小一點，猜中就承認並結束遊戲。` };   // 備援路線：聽和答一起做，伺服器先看不到他說什麼
    const n = cnNum(q);
    if (!isFinite(n)) return { g, p: "【小遊戲：猜數字】你們在玩猜數字，他這句沒有說數字：照常回答，最後提醒他還在猜（一句）。" };
    g.tries++;
    if (n === g.n) return { g: null, p: `【小遊戲：猜數字】他猜 ${n}，猜中了！他用了 ${g.tries} 次。${g.tries <= 5 ? "很不甘心地承認他運氣好。" : "嘴他猜這麼多次才中。"}遊戲結束，一兩句就好。` };
    return { g, p: `【小遊戲：猜數字】他猜 ${n}（第 ${g.tries} 次），答案比 ${n} ${g.n > n ? "大" : "小"}：只用一句話告訴他要再${g.n > n ? "大" : "小"}一點，可以順便嘴他，不能說出答案。` };
  }
  if (g.k === "idiom") return { g, p: "【小遊戲：成語接龍】你們在玩成語接龍：先看他這句是不是正確的四字成語、第一個字有沒有接上你上一個成語的最後一個字（同音也算）。對的話換你接一個；錯的話嘴他一句，說他輸了，再問要不要重來。" };
  return { g, p: "【小遊戲：搶答】你們在玩搶答：先看他是不是答對你上一題（看前面的對話）。答對就很不甘心地承認，答錯就嘴他並說出正確答案；然後出下一題（簡單的常識題，一句話）。" };
}

// ---- v37：心情影響聲音（只動一點點）----
const MOOD_VOICE = { 開心: [6, 5], 驚訝: [4, 8], 冷淡: [-6, -6], 思考: [-4, 0] };
function moodProsody(env, mood) {
  const d = MOOD_VOICE[mood];
  if (!d || env.MOOD_VOICE === "0") return env;
  const e = Object.create(env), sign = (n) => (n >= 0 ? "+" : "") + n;
  e.TTS_RATE = sign(Math.max(-50, Math.min(50, (parseInt(env.TTS_RATE || "+10%", 10) || 0) + d[0]))) + "%";
  e.TTS_PITCH = sign(Math.max(-50, Math.min(50, (parseInt(env.TTS_PITCH || "+25Hz", 10) || 0) + d[1]))) + "Hz";
  return e;
}

// ---- 快速路線：Groq 轉文字 → Gemini / Groq 搶答 ----

// ---- 對話記憶（存在 Cloudflare KV，每台工牌一份，只留最近幾輪）----
const HISTORY_TURNS = 6;

// 有 Durable Object（常開連線）就存在它自己的儲存，不用 KV 的每日寫入額度
const historyTtl = (env) => Math.max(60, parseInt(env.HISTORY_TTL || "600", 10));

async function loadHistory(env, id) {
  if ((!env.STORE && !env.MEM) || !id) return [];
  try {
    const v = JSON.parse((await storeGet(env, "h:" + id)) || "[]");
    if (Array.isArray(v)) return v;   // KV：過期會自己消失
    if (v && Array.isArray(v.h) && Date.now() - (v.t || 0) < historyTtl(env) * 1000) return v.h;
    return [];
  } catch (e) {
    return [];
  }
}

async function saveHistory(env, id, hist, heard, answer) {
  if ((!env.STORE && !env.MEM) || !id) return;
  const next = hist.concat([{ u: heard, a: answer }]).slice(-HISTORY_TURNS);
  try {
    await storePut(env, "h:" + id, JSON.stringify(env.STORE ? { t: Date.now(), h: next } : next), historyTtl(env));
  } catch (e) {
    console.log("history save failed:", String(e.message || e));
  }
}

async function answerFast(env, wavBytes, id) {
  const t0 = Date.now();
  const [heard, hist] = await Promise.all([transcribe(env, wavBytes), loadHistory(env, id)]);
  console.log("stt ok", Date.now() - t0, "ms:", heard.slice(0, 60), "| history", hist.length);
  if (!heard) return "沒聽清楚，可以再說一次嗎？";
  const answer = await raceAnswer(env, heard, hist);
  await saveHistory(env, id, hist, heard, answer);
  return answer;
}

// Groq 很快（約 0.5 秒）當主力；Groq 失敗才改問 Gemini（晚上常塞車、又要繞 Apps Script，較慢）
async function raceAnswer(env, heard, hist) {
  try {
    return await groqChat(env, heard, hist);
  } catch (e) {
    console.log("groq failed:", String(e.message || e).slice(0, 120));
    try {
      return await geminiText(env, heard, hist);
    } catch (e2) {
      throw svcErr("回答", e2);
    }
  }
}

// ---- 串流：AI 一邊產生文字，一邊切成句子送去合成語音，第一句好了就先播 ----
// frame(type, bytes)：送一格給工牌（T 文字、A 語音、I 除錯、E 結束）
// cancelled()：工牌打斷了這一輪（常開連線才會有）：馬上停止產生、不再合成語音，
//              對話紀錄只記已經送出語音的句子。
const CANCELLED = "cancelled";
// 一次拿到的整段回答切成句子：第一句先合成先播，不用等整段念完才開始
const sentences = (t) => (String(t).match(/[^。！？!?\n]+[。！？!?]*\n?/g) || [t]).map((x) => x.trim()).filter(Boolean);
// text：網頁版打字問的問題（不用聽寫）；null = 工牌錄音
async function runAnswer(env, wavBytes, id, frame, cancelled = () => false, text = null) {
  const enc = new TextEncoder();
  // 劇情燒機測試：用編碼過的題目代替錄音，進度和對話記憶用測試用的一份，好感度只讀
  const TEST = env.TEST || null;
  if (TEST) text = TEST.item.q;
  const hid = TEST ? "test:" + id : id;
  const t0 = Date.now();
  // 每一步花多久、用了哪個服務（開發者模式回傳給工牌記下來）
  const trace = { deadline: t0 + Math.max(8000, parseInt(env.TURN_BUDGET_MS || "24000", 10)) };
  let firstAudio = 0;
  const spoken = [];   // 已經開始送出語音的句子（被打斷時只記這些）
  // 語音關掉（工牌設定或網頁）：只送文字，不合成語音
  const speaker = env.SPEAK_OFF === "1" ? silentSpeaker() : makeSpeaker(env, (d) => {
    if (!firstAudio) firstAudio = Date.now() - t0;
    return frame("A", d);
  }, cancelled);
  let said = 0;
  let svcFail = false;   // 這一輪 Groq、Gemini 都沒回應（額度用完或太忙）
  let hintChanged = false;   // 額度／電量提示的旗子變了：這一輪最後要存
  let tag = null, moodSent = false, affDone = false;
  let st = null, stBefore = "", route = null, sTag = null, sMood = null;
  const sendMood = async (real) => {
    if (moodSent) return;
    moodSent = true;
    if (!aff) return;
    if (TEST) {   // 測試：不加減好感度，也不送劇情模式（工牌的劇情開關和黃線不要被測試改到）
      await frame("I", enc.encode(`M:${sMood || moodCode(tag, aff)},${aff.score},${aff.floor}`));
      return;
    }
    if (real && !affDone) {
      affDone = true;
      const delta = affApply(aff, tag ? tag.att : "");
      console.log("aff", aff.score, delta >= 0 ? "+" + delta : delta, tag ? `[${tag.mood}/${tag.att}]` : "(no tag)");
      affPut(env, id, aff);   // 不等它：先讓她開口
    }
    // 第 4 個欄位：劇情模式 0/1（工牌照這個切換黃線，舊韌體只讀前三個）
    await frame("I", enc.encode(`M:${sMood || moodCode(tag, aff)},${aff.score},${aff.floor},${st && st.mode ? 1 : 0}`));
  };
  const say = async (sentence, remember = true) => {
    if (cancelled()) throw new Error(CANCELLED);
    sentence = sentence.replace(/【[^】]*】?/g, "").trim();   // 去掉搜尋引用標記，免得被念出來
    if (route && route.story && !sTag && remember) {   // 劇情模式：第一句前面的 [是] [不是#2] [猜中] …
      const sg = parseStoryTag(sentence);
      sTag = sg || { verdict: "", clues: [], rest: sentence };
      if (sg) sentence = sg.rest;
      if (sg) sMood = storyApply(st, sg, heard, route.tentative);
      else if (route.tentative) st.mode = 0;   // 沒有標籤：當作一般問題
      console.log("story", sg ? sg.verdict + (sg.clues.length ? "#" + sg.clues.join(",") : "") : "(no tag)", "mode", st.mode, "q", st.q);
    }
    sentence = sentence.replace(STORY_TAG_STRIP, "");
    const tg = parseTag(sentence);   // 回答開頭的心情標籤（也去掉中間多出來的）
    if (tg) { if (!tag && remember) tag = tg; sentence = tg.rest.trim(); }
    sentence = sentence.replace(/[\[［](平常|開心|驚訝|思考|冷淡)([\/／][^\]］]{0,2})?[\]］]/g, "").trim();
    if (!sentence) return;
    const first = said === 0;
    if (first) { trace.first = Date.now() - t0; console.log("first sentence", trace.first, "ms", JSON.stringify(trace)); }
    said++;
    if (first) await sendMood(remember);
    if (TEST) {   // 測試：螢幕不顯示她的回答，也不念
      if (first) await frame("T", enc.encode(`劇情測試 第 ${TEST.line + 1} 題`));
      if (first && env.DEV_INFO === "1") await frame("I", enc.encode(`${VERSION} stt=- chat=${trace.chat || "-"} first_sentence=${trace.first}ms` +
        (trace.err ? ` err=${trace.err}` : "")));
      return;
    }
    await frame("T", enc.encode(sentence));
    if (first && env.DEV_INFO === "1") {
      // 一開口就把這一輪用了哪些服務、各花多久送給工牌記下來（被打斷也記得到）
      await frame("I", enc.encode(`${VERSION} stt=${trace.stt || "-"} chat=${trace.chat || "-"}` +
        (trace.gem ? ` gemini=${trace.gem}` : "") + ` first_sentence=${trace.first}ms` +
        (trace.err ? ` err=${trace.err}` : "")));
    }
    speaker.add(sentence, remember ? () => spoken.push(sentence) : null, route && route.story ? null : tag && tag.mood);   // v37：心情影響聲音
  };
  let heard = "", hist = [], answer = "";
  // 好感度、劇情進度：跟聽寫／讀對話紀錄同時讀出來（今天第一次聊天會抽今天的心情）
  let aff = null;
  const affP = !id || env.AFF === "0" ? Promise.resolve(null)
    : TEST ? affGet(env, id).then((a) => (a && typeof a.score === "number" ? a : affNew(Date.now()))).catch(() => null)
    : affLoad(env, id).catch(() => null);
  const stP = !id || env.STORY === "0" ? Promise.resolve(null)
    : TEST ? Promise.resolve(stFix(TEST.st)) : stGet(env, id).catch(() => null);
  // v26：冒險存檔（她會偶爾聊戰況；劇情模式提到冒險撿到的關鍵字＝問到線索；曖昧腳本可以加「到第幾區」的條件）
  let game = null, gameQ = null, gameHit = [];
  const gameP = !id || TEST || env.GAME === "0" ? Promise.resolve(null) : gamePeek(env, id);
  // v37：葬的長期筆記（燒機測試、設定關掉時不讀；網頁按了「忘記聊天筆記」先清掉）
  let notes = null;
  const notesP = !id || TEST || env.NOTES === "0" ? Promise.resolve(null)
    : env.NOTES_RESET === "1" ? notesPut(env, id, { n: [], s: [] }).then(() => ({ n: [], s: [] })).catch(() => ({ n: [], s: [] }))
    : notesGet(env, id).catch(() => ({ n: [], s: [] }));
  // v37：聊天小遊戲的狀態
  let mg = null, mgBefore = "null";
  // v38：命盤（燒機測試不讀；環境變數 CHART=0 整個關掉）
  let chart = null;
  const chartOn = !!id && !TEST && env.CHART !== "0";
  const chartP = chartOn ? chartGet(env, id) : Promise.resolve(null);
  const pages = !!id && !TEST && !!env.STORE && env.PAGES === "1";
  let pod = null;
  const podP = pages ? podGet(env.STORE, id).catch(() => ({ subs: [], prog: {} })) : Promise.resolve(null);
  const mgP = !id || TEST ? Promise.resolve(null) : storeGet(env, "mg:" + id).then((v) => (v ? JSON.parse(v) : null)).catch(() => null);
  const affReady = async () => { aff = await affP; st = await stP; game = await gameP; notes = await notesP; mg = await mgP; chart = await chartP; pod = await podP; mgBefore = JSON.stringify(mg); if (st) stBefore = JSON.stringify(st); };
  // 知道問了什麼之後：決定這一輪是一般模式還是劇情模式，把語氣、劇情寫進系統提示
  const sm = env.STORY_SM === "1" ? 1 : env.STORY_SM === "0" ? 0 : undefined;
  let quiet = false;   // v41 叫出 Podcast、日記的這一輪：不丟選擇題、不說「等我一下」
  let choice = null;   // v38 選項對話：{ ev, i } 他選了第 i 個；{ ev } 他說要玩，出一題
  const choiceOn = () => aff && !TEST && env.CHOICE !== "0" && !(st && st.mode) && sm !== 1;
  const heardNote = () => (choice && choice.i != null ? `（你剛剛問我：${choice.ev.line}）我選：${choice.ev.opts[choice.i].t}` : heard);
  const choiceTurn = async () => {   // 不用問 AI：直接說寫好的回應，回傳要記進對話的文字
    if (choice.page != null) {   // v40 叫出命盤頁（工牌要等新韌體，開了會帶 cp=1）
      const t = !chart ? "[思考]你還沒填出生資料，我排不出來。先去網頁的命盤頁填一下。"
        : !env.CHART_VIEW ? "[思考]工牌這邊還看不到圖，先用網頁看。想聽的話，問我今天運勢怎樣就好。" : PAGE_SAY[choice.page][Math.floor(Math.random() * 2)];
      for (const x of sentences(t)) await say(x);
      if (chart && env.CHART_VIEW) await frame("V", enc.encode(env.WEB_CHAT ? String(choice.page) : chartBadge(chart, choice.page)));
      return t.replace(/^\[[^\]]*\]/, "");
    }
    if (choice.pc) {   // v45 語音輸入、呼叫器
      quiet = true;
      if (choice.pc === "notice") {
        const n = env.PC && (await env.PC.takeNotice());
        if (n) { for (const x of sentences(n.say)) await say(x); await frame("T", enc.encode(n.show)); }
        return "";
      }
      const o = env.PC ? await env.PC.openPage() : { t: env.WEB_CHAT ? "[平常]這個要在工牌上用。" : "[思考]工牌要更新才有這個。" };
      if (o.page) await frame("V", enc.encode(o.page));
      for (const x of sentences(o.t)) await say(x);
      return "";
    }
    if (choice.pod || choice.diary) {   // v41 Podcast、日記
      const io = {
        badge: !env.WEB_CHAT, key: env.PODCAST_KEY, secret: env.PODCAST_SECRET, cancelled, say: async (t) => { for (const x of sentences(t)) await say(x); },
        text: async (t) => { await sendMood(false); await frame("T", enc.encode(t)); },
        page: async (t, extra) => { await sendMood(false); await frame("V", enc.encode(env.WEB_CHAT ? JSON.stringify({ s: t, ...extra }) : t)); },
        audio: (b) => frame("A", b),
      };
      quiet = true;
      if (choice.pod) return podRun(choice.pod, env.STORE, id, io);
      return diaryRun(choice.diary, env.STORE, id, io, (a, b, m) => longText(env, a, b, m), systemPrompt(env), aff ? aff.score : 0);
    }
    if (choice.i == null) return choiceOffer(choice.ev);
    const o = choice.ev.opts[choice.i];
    const add = affBonus(aff, o.n);
    console.log("choice", choice.ev.id, choice.i + 1, "+" + add);
    for (const x of sentences(o.r)) await say(x);
    return o.r.replace(/^\[[^\]]*\]/, "");
  };
  const choiceOffer = async (ev) => {
    for (const x of sentences(ev.line)) await say(x);
    aff.cq = { id: ev.id, t: Date.now() };
    hintChanged = true;
    await frame("T", enc.encode("\n" + ev.opts.map((o, i) => `${i + 1} ${o.t}`).join("\n") + (env.WEB_CHAT ? "" : "\n（說第幾個）")));
    if (env.WEB_CHAT) await frame("C", enc.encode(JSON.stringify(ev.opts.map((o) => o.t))));
    return ev.line;
  };
  const choiceAuto = async () => {   // 一天一次：聊到第三句以後，回答完順便丟一題
    const today = twDay(Date.now());
    if (quiet || choice || !choiceOn() || mg || svcFail || !answer || cancelled() || (aff.chats | 0) < 3 || aff.cday === today) return;
    aff.cday = today;
    hintChanged = true;
    await frame("T", enc.encode("\n"));
    await choiceOffer(choicePick(aff.score, aff.cu || (aff.cu = [])));
  };
  const choiceFind = (q) => {
    const cq = aff.cq, ev = cq && Date.now() - cq.t < CHOICE_TTL ? choiceById(cq.id) : null;
    if (cq && q) { aff.cq = null; hintChanged = true; }   // 沒有選就算了，照常聊天
    const i = ev ? choiceMatch(ev, q) : -1;
    if (i >= 0) return { ev, i };
    return CHOICE_ASK_RE.test(q) && String(q).length <= 14 ? { ev: choicePick(aff.score, aff.cu || (aff.cu = [])) } : null;
  };
  const storyReady = (q) => {
    env = Object.create(env);
    if (pages) {   // v41：日記、Podcast（要畫得出這些畫面的韌體才開）
      if (q === "#notice" || pcCmd(q)) { choice = { pc: q === "#notice" ? "notice" : "open" }; mg = null; return; }   // v45
      const dy = diaryCmd(q), pc = dy ? null : podCmd(q, pod);
      if (dy || pc) { choice = dy ? { diary: dy } : { pod: pc }; mg = null; return; }
    }
    const page = chartOn ? chartPage(q) : -1;
    if (page >= 0) { choice = { page }; mg = null; return; }
    if (choiceOn() && (choice = choiceFind(q))) { mg = null; return; }
    if (st) {
      route = storyRoute(st, q, aff ? aff.score : 0, sm, game && game.want);
      env.STORY_PROMPT = route.prompt;
    }
    if (aff) env.AFF_PROMPT = affPrompt(aff, !!(route && route.story));
    env._story = !!(route && route.story);   // v50：海龜湯這回合，讓回答端鎖強模型、不要上網查
    if (game && !(route && route.story) && game.prompt) env.GAME_PROMPT = game.prompt;
    if (!(route && route.story) && !TEST) {   // v37：一般模式才帶葬的筆記、她今天的小事、時間、小遊戲
      const np = notes ? notesPrompt(notes) : "";
      const parts = [np, `【你今天的小事】${dailyBit()}。偶爾自然地提一下就好（例如他問你在幹嘛，或話題剛好有關），不要每句都講。`];
      if (aff) {
        if (!aff.since) { aff.since = twDay(Date.now()); hintChanged = true; }   // 第一次聊天的日子（v37 之前的從這天開始算）
        const ms0 = aff.ms, tn = timeNote(aff, hist.length === 0);
        if (aff.ms !== ms0) hintChanged = true;
        if (tn) parts.push(tn);
      }
      if (id) {
        const r = miniGame(mg, q, Date.now());
        mg = r.g;
        if (r.p) parts.push(r.p);
      }
      if (chartOn) {
        const fz0 = aff && aff.fz, prev = hist.length ? String(hist[hist.length - 1].u || "") : "";
        parts.push(chartPrompt(chart, q, aff, prev, !!mg));
        if (aff && aff.fz !== fz0) hintChanged = true;
      }
      env.NOTES_PROMPT = parts.filter(Boolean).join("\n");
    } else if (mg) mg = null;   // 進了劇情模式：小遊戲結束
    if (game && route && route.story && st && st.q && !st.fresh) {   // v50：新題開場先給完整湯面，這一回合不確認線索
      gameQ = st.q;
      gameHit = gameHits(game, st, q);
      if (gameHit.length) {
        const n = gameHit.map((i) => i + 1);
        env.STORY_PROMPT += `\n葬這一問用上了冒險裡撿到的情報，剛好問到關鍵線索 ${n.join("、")}：標籤用 [是#${n.join(",")}]，用一句白話說出這個線索的意思（不能說出湯底），再說他現在找到幾個線索。`;
      }
    }
    if (aff && route && route.story) {   // v24：劇情模式才讀葬自己寫的曖昧腳本（Cloudflare 後台的 ROMANCE_SCRIPT）
      const r = romancePrompt(env, aff, game ? game.region | 0 : 0);
      if (r) {
        env.AFF_PROMPT += "\n" + r.text;
        if (r.fired != null && !TEST) { aff.ev = [...(aff.ev || []), r.fired]; hintChanged = true; }   // 事件只演一次：記下來，這一輪最後存
      }
    }
    if (aff && !TEST && !(route && route.story)) {   // 劇情模式要先放標籤：提示留到下一次一般聊天
      const h = hintNote(env, aff, groqAllOut(env));
      if (h) { env.HINT_PROMPT = h; hintChanged = true; }
    }
  };
  // v41：記下今天聊了什麼（寫日記用）；換日的第一句，在背景把昨天的日記寫完
  const dayLog = (u, a) => diaryLog(env.STORE, id, u, a).then((old) => old && diaryWrite(env.STORE, id, old, (x, y, m) => longText(env, x, y, m), systemPrompt(env)))
    .catch((e) => console.log("diary failed:", String(e.message || e).slice(0, 80)));
  // Groq 這一輪失敗、改問 Gemini：今天第一次換備援就讓她說一句頭更暈
  const fallbackHint = () => {
    if (!aff || TEST || (route && route.story)) return;
    const u = useToday(aff);
    if (u.qfb) return;
    u.qfb = 1;
    hintChanged = true;
    env.HINT_PROMPT = (env.HINT_PROMPT ? env.HINT_PROMPT + "\n" : "") + HINT_FALLBACK;
  };
  try {
    if (groqAllOut(env)) {
      const t1 = Date.now();
      [hist] = await Promise.all([loadHistory(env, hid), affReady()]);
      storyReady(text || "");
      const fillerMs = parseInt(env.FILLER_MS || "2500", 10);
      const filler = env.FILLER === "0" || env.SPEAK_OFF === "1" ? null : setTimeout(() => {
        if (said === 0 && !quiet && !cancelled()) speaker.add(env.FILLER_TEXT || "等我一下。");
      }, fillerMs);
      const started = { v: false };
      let shown = "";
      // 回來的文字：第一行「問：…」是聽到的話（先顯示），後面「答：…」邊收邊念
      // v36：Gemini 有時把心情標籤放在整段最前面（「[平常]問：…」）、把問和答寫在同一行、或乾脆不寫「問：」。
      //       先拿掉開頭的標籤；同一行有「答：」就從那裡切開；沒有「問：」就整行當回答（聽到的話不知道，這輪不存紀錄）
      let heardBad = false;
      const makeSink = () => {
        let head = "", pre = "", mode = 0;   // 0 還在收第一行、1 剛進回答、2 回答中
        heardBad = false;
        const feed = sentenceFeeder((x) => { answer += x; return say(x); }, started);
        const showHeard = async (line) => {
          heard = line.replace(/^\s*問[:：]\s*/, "").trim();
          if (!heard && line.trim()) heard = "…";
          trace.stt = `gemini(listen+answer) ${Date.now() - t1}ms`;
          trace.chat = "gemini(same call)";
          console.log("gemini heard", Date.now() - t1, "ms:", heard.slice(0, 60));
          if (heard && heard !== shown) { shown = heard; await frame("T", enc.encode("你問：" + heard.slice(0, 60) + "\n")); }
        };
        return {
          async push(t) {
            if (mode === 0) {
              head += t;
              head = head.replace(/^\s*\[[^\]\n]{1,12}\]\s*/, "");   // 開頭的心情標籤不算聽到的話
              const nl = head.indexOf("\n");
              if (nl < 0 && !/答[:：]/.test(head)) {
                if (head.length >= 4 && !/^\s*問[:：]?/.test(head) && !/^\s*\[/.test(head)) {   // 沒寫「問：」：整段當回答
                  heardBad = true;
                  await showHeard("問：…");
                  t = head; mode = 2; head = "";
                  if (t) await feed.push(t);
                }
                return;
              }
              const a = head.search(/答[:：]/), cut = nl < 0 || (a >= 0 && a < nl) ? a : nl;
              const line = head.slice(0, cut);
              if (/[\[\]]/.test(line) || /答[:：]/.test(line)) heardBad = true;
              await showHeard(line);
              t = head.slice(cut + (cut === nl ? 1 : 0));
              mode = 1;
            }
            if (!heard) return;
            if (mode === 1) {
              pre += t;
              const p = pre.replace(/^\s+/, "");
              if (p.length < 2) return;
              t = p.replace(/^(\[[^\]\n]{1,12}\])?\s*答[:：]\s*/, "$1");   // 「答：」前面放了標籤也照樣拿掉「答：」
              mode = 2;
            }
            if (t) await feed.push(t);
          },
          async end() {
            if (mode === 0) { if (/^\s*問[:：]/.test(head) || !head.trim()) await showHeard(head); else { heardBad = true; await showHeard("問：…"); await feed.push(head); } }
            if (mode === 1 && heard) { const t = pre.trim().replace(/^(\[[^\]\n]{1,12}\])?\s*答[:：]\s*/, "$1"); if (t) await feed.push(t); }
            if (heard) await feed.end();
          },
        };
      };
      try {
        if (text) {   // 網頁打字：不用聽，直接回答
          heard = text;
          if (choice) answer = await choiceTurn();
          else await geminiRun(env, answerBody(heard, hist, env),
            () => { answer = ""; return sentenceFeeder((x) => { answer += x; return say(x); }, started); }, trace, started);
        } else {
          await geminiRun(env, listenAnswerBody(wavBytes, hist, env), () => { answer = ""; heard = ""; return makeSink(); }, trace, started);
        }
      } catch (e) {
        if (cancelled()) throw e;
        throw svcErr("回答", e);
      } finally {
        if (filler) clearTimeout(filler);
      }
      if (cancelled()) throw new Error(CANCELLED);
      if (!heard) {
        await say("沒聽清楚，可以再說一次嗎？", false);
      } else {
        if (!answer.trim() && !quiet) await say("嗯，我想不到要說什麼。", false);
        if (answer && !cancelled() && !heardBad && heard !== "…" && pages && !quiet) dayLog(heardNote(), answer);
        if (answer && !cancelled() && !heardBad && heard !== "…" && !heard.startsWith("#")) await saveHistory(env, hid, hist, heardNote(), answer);   // v36：切壞的不存，免得把下一題帶歪
        if (!heardBad && heard !== "…") await choiceAuto();
      }
    } else {
    [heard, hist] = await Promise.all([text ? text : podP.then((p) => { if (pages) trace.names = podNames(p); return transcribe(env, wavBytes, trace); }), loadHistory(env, hid), affReady()]);
    console.log(text ? "web text" : "stt ok", Date.now() - t0, "ms:", heard.slice(0, 60), "| history", hist.length);
    storyReady(heard);
    if (cancelled()) throw new Error(CANCELLED);
    if (!heard) {
      await say("沒聽清楚，可以再說一次嗎？", false);
    } else {
      // AI 超過 FILLER_MS 還沒說出第一句（通常是在上網查）：先念一句「我查一下喔」，不要讓人乾等。
      // 只念不顯示，也不記進對話紀錄。設 FILLER=0 可關掉。
      const fillerMs = parseInt(env.FILLER_MS || "2500", 10);
      const filler = env.FILLER === "0" || env.SPEAK_OFF === "1" ? null : setTimeout(() => {
        if (said === 0 && !quiet && !cancelled()) { speaker.add(env.FILLER_TEXT || "等我一下。"); console.log("filler", Date.now() - t0, "ms"); }
      }, fillerMs);
      try {
        // 先把聽到的問題顯示在螢幕上（不念出來，免得拖慢），聽錯了一眼就看得出來（網頁打字的就不用）
        if (!text) await frame("T", enc.encode("你問：" + heard.slice(0, 60) + "\n"));
        try {
          answer = choice ? await choiceTurn() : await groqStream(env, heard, hist, say, trace);
        } catch (e) {
          if (cancelled() || choice) throw e;
          console.log("groq stream failed:", String(e.message || e).slice(0, 120));
          if (said === 0) {
            trace.chat = "gemini";
            answer = "";
            fallbackHint();
            const started = { v: false };
            try {
              await geminiRun(env, answerBody(heard, hist, env),
                () => { answer = ""; return sentenceFeeder((x) => { answer += x; return say(x); }, started); }, trace, started);
            } catch (e2) {
              if (cancelled()) throw e2;
              throw svcErr("回答", e2);
            }
          }
        }
      } finally {
        if (filler) clearTimeout(filler);
      }
      console.log("answer ok", Date.now() - t0, "ms");
      if (answer && !cancelled() && !heard.startsWith("#")) await saveHistory(env, hid, hist, heardNote(), answer);
      if (answer && !cancelled() && pages && !quiet) dayLog(heardNote(), answer);
      await choiceAuto();
    }
    }
  } catch (e) {
    if (!cancelled()) {
      console.log("answer failed", Date.now() - t0, "ms:", String(e.message || e));
      svcFail = true;
      if (said === 0) await say(dizzyLine(e), false);
    }
  }
  if (aff && !TEST && (trace.gtok || trace.gm || hintChanged)) {   // 今天用了多少額度、提示說過了沒（下一輪要讀）
    const u = useToday(aff);
    u.gt += trace.gtok || 0;
    u.gm += trace.gm || 0;
    await affPut(env, id, aff);
  }
  if (st && gameQ && !TEST) {   // 冒險的關鍵字：這一輪提到了就算問到（她忘了加標籤也算），關鍵字用掉
    const more = heard ? gameHits(game, { ...st, q: gameQ }, heard) : [];
    const ids = [...new Set([...gameHit, ...more])];
    if (ids.length) {
      const have = new Set(st.clues[gameQ] || []);
      for (const i of ids) have.add(i);
      st.clues[gameQ] = [...have].sort((a, b) => a - b);
      st.miss = 0; st.hl = 0;
      await gameCall(env, id, "/game/usekey", { ids: ids.map((i) => gameQ + ":" + i) }).catch(() => {});
    }
  }
  if (id && !TEST && JSON.stringify(mg) !== mgBefore) await storePut(env, "mg:" + id, JSON.stringify(mg), 3600).catch(() => {});   // v37 小遊戲
  if (st) {   // 劇情進度、模式有變才存（打斷也存：模式切換要算數）
    if (TEST) TEST.st = st;
    else if (JSON.stringify(st) !== stBefore) await stPut(env, id, st);
  }
  if (cancelled()) {
    // 被打斷：只記工牌真的有收到語音的句子，下一題才接得上「講到哪」（馬上記，下一題讀得到）
    console.log("turn cancelled after", spoken.length, "sentences,", Date.now() - t0, "ms");
    if (heard && spoken.length) await saveHistory(env, hid, hist, heard, spoken.join("") + "（被打斷）");
    await speaker.finish();
    return;
  }
  await speaker.finish();
  if (cancelled()) return;
  console.log("all done", Date.now() - t0, "ms", "tts azure", speaker.stats.azure, "edge", speaker.stats.edge);
  if (TEST) {
    const j = testJudge(TEST.item, sTag ? sTag.verdict : "", st ? st.mode : -1, answer.replace(STORY_TAG_STRIP, ""));
    TEST.result = j;
    if (!said) await frame("T", enc.encode(`劇情測試 第 ${TEST.line + 1} 題`));
    // 服務沒回應（額度、太忙）不是劇情答錯：標成「忙」，不算分（ok=2）
    await frame("T", enc.encode(svcFail ? "：服務忙，這題不算" : `：${j.ok ? "對" : "錯"}，模式${j.modeOk ? "對" : "錯"}`));
    await frame("I", enc.encode(`story r=${TEST.round} n=${TEST.line + 1}/${TEST.total} ok=${svcFail ? 2 : j.ok ? 1 : 0} mode=${j.modeOk ? 1 : 0} ms=${trace.first || 0} d=${j.d}`));
  }
  if (env.DEV_INFO === "1") {
    const info = `${VERSION} end first_audio=${firstAudio}ms total=${Date.now() - t0}ms tts azure=${speaker.stats.azure} edge=${speaker.stats.edge}` +
      (env.TTS_FORCE_EDGE === "1" ? " (forced edge)" : "");
    await frame("I", enc.encode(info));
  }
  await frame("E", new Uint8Array(0));
  // v37：回應都送完了，才看這一句要不要記進葬的筆記（不拖慢回答）
  if (notes && !quiet && heard && heard !== "…" && answer && !svcFail && !TEST && !(route && route.story))
    await notesLearn(env, id, heard, notes, answer).catch((e) => console.log("notes failed:", String(e.message || e).slice(0, 80)));
}

// ---- 好感度（像女朋友一樣忽冷忽熱、隨分數慢慢靠近與曖昧）----
// 0～100，從 20（陌生）開始。每 10 分一顆心，拿到的整顆心不會再掉（保底）。
// 每天第一次聊天：先算冷落扣分，再隨機一次（多半不變、有時往下掉、偶爾小漲），再 +3。
// v23：每次正常聊天 +1（一天最多 8 次）；道謝、稱讚（包括繞圈的稱讚、喜歡才開的玩笑）+2（一天最多 +6）；
// 鬥嘴抬槓好玩、幽默、好好接她的話 +2（一天最多 +6）；認真爭論時她承認你有道理 +1（一天最多 +3）；
// 一天最多漲 18（含第一次來的 +3）；80 分以上加分減半、一天最多再漲 6。真的罵人才 -3。
// 好感度只影響語氣與互動親密程度（維持在非露骨範圍內），回答一定要完整正確。分數用工牌 ID 記（不是房間名稱），換房間、重刷韌體都不會不見。
const AFF_START = 20;
const AFF_CHATS = 8, AFF_THANKS = 6, AFF_FUN = 6, AFF_AGREE = 3, AFF_DAY = 18;   // 一天：聊天次數、稱讚、鬥嘴、爭論被認同的分數上限，總共最多漲多少
const twDay = (ms) => new Date(ms + 8 * 3600 * 1000).toISOString().slice(0, 10);
const dayDiff = (a, b) => Math.round((Date.parse(b) - Date.parse(a)) / 86400000);
const affFloor10 = (x) => Math.floor(x / 10) * 10;
// 18 歲成年設定：隨好感度升高逐步開啟曖昧與心動拉扯（非露骨範圍）
const affStage = (x) => (x < 25 ? "陌生（嘴硬戒心）" : x < 50 ? "熟絡（鬥嘴試探）" : x < 75 ? "曖昧（心動拉扯、偶爾撩人）" : "戀人未滿／曖昧深處（嘴硬心軟、願意貼近）");
const randInt = (a, b) => a + Math.floor(Math.random() * (b - a + 1));

function affFix(a) {
  a.floor = Math.max(a.floor | 0, affFloor10(a.score));
  a.score = Math.max(a.floor, Math.min(100, Math.round(a.score)));
  a.floor = Math.min(a.floor, a.score);
  return a;
}

// ---- 額度快用完、電量低：讓晞亞用自己的話說「頭暈」「想睡」（每個門檻只說一次）----
// 用量是估的：Groq 每個回答模型每天約 20 萬字詞（GROQ_TPD），Gemini 每天約 1000 次（GEMINI_RPD）。
// 存在好感度那一份裡（aff.use 每天歸零；aff.bh 電量門檻，充電或回到 30% 以上就重來）。
const HINT_RULE = "說法每次都要不一樣，不要照抄例句，一句就好，說完照常把問題回答完。不要提到額度、API、伺服器、模型或電池百分比。心情標籤照樣放最前面。";
const HINT_Q80 = "【這一輪】你今天想太多事了，腦袋有點昏：在回答最前面先用你自己的話說一句頭有點暈、現在不太能思考（例如「我頭有點暈…現在不太能思考…」）。" + HINT_RULE;
const HINT_FALLBACK = "【這一輪】你的頭比剛剛更暈了，腦袋轉得很慢：在回答最前面先用你自己的話說一句頭很暈、快想不動了（例如「頭好暈…腦袋快轉不動了…」）。" + HINT_RULE;
const HINT_B20 = "【這一輪】你的身體快沒電了：在回答最前面先用你自己的話說一句有點累、想睡一下（例如「有點累…想睡一下…」）。" + HINT_RULE;
const HINT_B10 = "【這一輪】你快撐不住了，非常想睡：在回答最前面先用你自己的話很急地說一句真的要睡著了、叫葬快幫你充電（例如「不行了…快讓我充電…我要睡著了…」）。" + HINT_RULE;

function useToday(a) {
  const today = twDay(Date.now());
  if (!a.use || a.use.d !== today) a.use = { d: today, gt: 0, gm: 0, q80: 0, qfb: 0 };
  return a.use;
}

function hintNote(env, a, groqOut) {
  const u = useToday(a);
  const notes = [];
  const gLimit = (parseInt(env.GROQ_TPD || "200000", 10) || 200000) * chatModels(env).length;
  const mLimit = parseInt(env.GEMINI_RPD || "1000", 10) || 1000;
  if (!u.qfb && (groqOut || u.gm >= mLimit * 0.8)) { u.qfb = 1; u.q80 = 1; notes.push(HINT_FALLBACK); }
  else if (!u.q80 && u.gt >= gLimit * 0.8) { u.q80 = 1; notes.push(HINT_Q80); }
  const bat = typeof env.BAT === "number" ? env.BAT : -1;
  if (bat > 0) {   // 0 多半是電量計剛醒來的假讀數，不算
    const b = a.bh || (a.bh = { b20: 0, b10: 0 });
    if (env.CHG || bat >= 30) { b.b20 = 0; b.b10 = 0; }
    else if (bat <= 10 && !b.b10) { b.b10 = 1; b.b20 = 1; notes.push(HINT_B10); }
    else if (bat <= 20 && !b.b20) { b.b20 = 1; notes.push(HINT_B20); }
  }
  return notes.join("\n");
}

// Groq、Gemini 都沒回應：不跳「AI 沒有回應」，改成她頭暈（括號裡留一點讓葬看得懂是什麼問題）
const DIZZY = ["我頭好暈…腦袋一片空白…", "嗚…頭好暈，現在什麼都想不出來…", "等等…我頭暈到轉不動了…", "頭…好暈…剛剛想到一半就斷掉了…", "我現在頭昏昏的…讓我休息一下啦…"];
function dizzyLine(e) {
  const m = String((e && e.message) || e);
  const pick = DIZZY[Math.floor(Math.random() * DIZZY.length)];
  if (/^429|RESOURCE_EXHAUSTED|rate.?limit|quota/i.test(m)) return pick + "（今天的免費額度用完了，等一下再問我）";
  return pick + "（AI 服務沒回應，再問我一次）";
}

function affNew(now) {
  return { score: AFF_START, floor: AFF_START, day: twDay(now), last: now, gain: 0, chats: 0, thanks: 0, fun: 0, agree: 0, cold: false, sulked: false, idle: 0 };
}

// 存放位置：房間就是工牌 ID 本身（TALK_WHERE=off）用自己的儲存；否則問工牌 ID 那一個 Durable Object；都沒有才用 KV
async function affGet(env, id) {
  try {
    if (env.AFF_LOCAL && env.STORE) return (await env.STORE.get("aff")) || null;
    if (env.TALK) {
      const r = await env.TALK.get(env.TALK.idFromName(id)).fetch(new Request("https://room/aff"));
      return r.ok ? await r.json() : null;
    }
    if (env.MEM) return JSON.parse((await env.MEM.get("aff:" + id)) || "null");
  } catch (e) {
    console.log("aff load failed:", String(e.message || e).slice(0, 80));
  }
  return null;
}
async function affPut(env, id, a) {
  try {
    if (env.AFF_LOCAL && env.STORE) return await env.STORE.put("aff", a);
    if (env.TALK) return await env.TALK.get(env.TALK.idFromName(id)).fetch(new Request("https://room/aff", { method: "PUT", body: JSON.stringify(a) }));
    if (env.MEM) return await env.MEM.put("aff:" + id, JSON.stringify(a));
  } catch (e) {
    console.log("aff save failed:", String(e.message || e).slice(0, 80));
  }
}

// 讀出來，必要時做「今天第一次聊天」的變化（馬上存，免得一直重抽）
async function affLoad(env, id) {
  const now = Date.now();
  let a = env.AFF_RESET === "1" ? null : await affGet(env, id);
  if (!a || typeof a.score !== "number") {
    a = affNew(now);
    await affPut(env, id, a);
    console.log("aff new/reset", a.score);
    return a;
  }
  const today = twDay(now);
  if (a.day !== today) {
    const d = Math.max(1, dayDiff(a.day || today, today));
    const before = a.score;
    if (d > 2) a.score -= 2 * (d - 2);   // 超過兩天沒來：每天 -2
    affFix(a);
    const afterIdle = a.score;
    const r = Math.random();
    let roll = "same";
    if (r < 0.40) roll = "same";
    else if (r < 0.65) { a.score -= randInt(1, 10); roll = "drop"; }
    else if (r < 0.80) { a.score -= randInt(10, 30); roll = "bigdrop"; }
    else if (r < 0.85) { a.score = a.floor; roll = "floor"; }
    else { a.score += randInt(1, 5); roll = "up"; }
    affFix(a);
    // 掉到保底（或想掉更多被保底接住）的那天比較冷淡
    a.cold = (roll === "floor" || roll === "bigdrop") && afterIdle > a.floor;
    a.idle = d - 1;
    a.sulked = false;
    a.gain = 0; a.chats = 0; a.thanks = 0; a.fun = 0; a.agree = 0; a.hgain = 0; a.chp = 0;
    a.score += 3; a.gain = 3;   // 今天第一次來聊天
    affFix(a);
    a.day = today;
    await affPut(env, id, a);
    console.log("aff morning", before, "->", a.score, roll, "floor", a.floor, a.cold ? "cold" : "", "idle", a.idle);
  }
  return a;
}

function affPrompt(a, story = false) {
  // 一般模式：保留個性、會在意他，但不撩、不曖昧；劇情模式才開曖昧語氣（再加上葬寫的腳本）
  const plain = {
    "曖昧（心動拉扯、偶爾撩人）": "你們很熟了：還是嘴硬，但看得出在意他，偶爾不小心關心一下又馬上否認，也比較願意聊自己的小事。這是一般聊天：不撩人、不說曖昧的話。",
    "戀人未滿／曖昧深處（嘴硬心軟、願意貼近）": "你們很親近：照樣嘴硬好勝，但很信任他、會護著他，吐槽變得比較溫和，會主動跟他分享自己的事。這是一般聊天：不撩人、不說曖昧或親密的話，那些留到劇情模式。",
  };
  const tone = (!story && plain[affStage(a.score)]) || {
    "陌生（嘴硬戒心）": "你們還不熟：語氣冷淡、帶刺、有距離感，他問蠢問題可以直接嫌他；但還是要正面回答、接他的話，不要閃躲或只丟一句敷衍。",
    "熟絡（鬥嘴試探）": "你們開始熟絡：嘴上愛嘲弄、愛吐槽、互虧，偶爾帶一點試探和玩笑，但還是會好好幫忙。",
    "曖昧（心動拉扯、偶爾撩人）": "你們處於曖昧階段：還是嘴硬好勝，但看得出很在意他，遇到撩人或貼近的話會偷偷心動、害羞或嘴硬回嘴，偶爾反撩一下，不過互動維持在健康、非露骨的範圍內。",
    "戀人未滿／曖昧深處（嘴硬心軟、願意貼近）": "你們是戀人未滿、曖昧很深的關係：照樣嘴硬好勝，但很信任他、會護著他，也願意展現心軟、黏人或浪漫曖昧的一面，不過互動依舊維持在健康、非露骨的範圍內。",
  }[affStage(a.score)];
  let p = `【好感度】你對葬的好感度是 ${a.score}/100。${tone}`;
  if (a.cold) p += "今天你心情很差：更冷、更兇、話更少，有點愛理不理。";
  if (!a.sulked && (a.cold || a.idle >= 2)) {
    p += a.idle >= 2 ? `這是今天第一次聊天，葬已經 ${a.idle} 天沒理你，` : "這是今天第一次聊天，你今天心情不太好，";
    p += "開頭先用一句很短的話鬧一下彆扭，然後照常回答。";
  }
  p += "\n不管好感度高低、心情好不好，都一定要完整、正確地回答葬的問題；態度只影響語氣，不影響內容，也不能拒絕回答。";
  if (story) return p;
  // v37：不要每句都用反問收尾（燒機時幾乎每句都是「還想聊什麼？」，像客服）
  p += "\n說話像你自己，不要像客服。回答完不一定要接話：大概三次裡一次就好。要接的話，只能接他話裡具體的東西（例如他說在加班、很晚還沒睡、剛下班），或順口吐槽一句；" +
    "他沒透露什麼就直接結束。絕對不要用「還想聊什麼」「還想知道什麼」「還有別的嗎」「今天還有什麼要問的」「需要幫忙嗎」這種空話收尾。" +
    "語氣照好感度：低的時候嘴硬（例如「這麼晚還不睡，白痴喔～」），越高越溫和。整個回答還是要在字數限制內。";
  p += "\n知識題、算數、常識：內容一定要正確完整，但用你的口氣講，開頭或結尾帶一點你的個性，例如「這也要問？二啦。」「玉山啦，這你也不知道喔～」，不要變成正經的課本口吻。";
  p += "\n下面是你平常說話的樣子（照這個感覺，不要照抄句子）：\n" + EXAMPLES.map(([q, a]) => `葬：${q}\n晞亞：${a}`).join("\n");
  p += "\n回答的最前面一定要加一個心情標籤（不會被念出來）：[平常]、[開心]、[驚訝]、[思考]、[冷淡] 其中一個，括號裡直接寫心情，不要寫「心情」兩個字。" +
    "心情後面可以再加一個斜線標記，判斷葬這句話的真正意思：\n" +
    "/謝：他道謝、稱讚你，或是繞圈的稱讚：像很熟的朋友互虧那樣，嘴上損你其實是在誇你（例如「笨蛋晞亞，這麼聰明怎麼還住在工牌裡」「守財奴今天也很可靠嘛」「妳很煩欸，可是沒妳不行」）。這種你可以傲嬌地回嘴、有點慌，但心裡是開心的。\n" +
    "/笑：不是認真講道理的抬槓都算：鬥嘴抬槓聊得好玩、他說的笑話有梗、他好好接你的話或回答你的問題、跟你一來一往聊得起來（例如你嫌他笨，他回「最好是，上次是誰算錯」）。\n" +
    "/認：只有在葬認真跟你爭論、講道理的時候才用。你有自己的立場（" + STANCES.join("；") + "），不會輕易被說服，不要為了討好他假裝同意；" +
    "他的理由真的有道理，你才嘴硬地承認一部分（例如「…好啦，這點算你對」），這時加 /認。事實對錯的問題一律照事實講，跟立場無關。\n" +
    "/兇：只有他真的在罵你、想傷害你（例如「廢物閉嘴」「妳去死啦」「誰想跟妳講話」，而且語氣是認真的）。帶著笑的嫌棄、吐槽、互虧都不算兇。分不出來的時候當成開玩笑。\n" +
    "例如 [開心/謝]這還用說。、[開心/笑]最好是啦。、[冷淡/兇]隨便你。沒有特別的就不用加。";
  return p;
}


// ---- v24：劇情模式的曖昧腳本 ----
// 放在 Cloudflare 後台 Workers → passport-relay → 設定 → 變數和祕密，名稱 ROMANCE_SCRIPT（文字）。
// 一個變數最多 5 KB，太長就接著放 ROMANCE_SCRIPT_2、ROMANCE_SCRIPT_3…（最多到 _9），會照順序接起來。
// 格式：[通用] 這段每次劇情模式都用；[50] [75] [90] [100]…：好感度到了，就用分數最接近（不超過）的那一段。
// v26：[75@2] 這種寫法＝好感度 75 而且冒險到了第 2 區（灰燼港）才用；沒寫 @ 就不管冒險進度。
// 段落裡以「事件：」開頭的部分只演一次（演過的記在好感度資料裡）；分數一次跳過好幾段時，從低的事件開始一個一個演。
// 後台改了就生效，不用重新部署。沒設這個變數就照原本內建的語氣。
function romanceSections(env) {
  let s = (env && env.ROMANCE_SCRIPT) || "";
  for (let i = 2; i <= 9; i++) if (env && env["ROMANCE_SCRIPT_" + i]) s += "\n" + env["ROMANCE_SCRIPT_" + i];
  const all = [], lv = [];
  let cur = null;
  for (const line of s.replace(/\r/g, "").split("\n")) {
    const h = /^\s*[\[［]\s*(通用|\d{1,3})\s*(?:[@＠]\s*(\d))?\s*[\]］]\s*$/.exec(line);
    if (h) {
      cur = { n: h[1] === "通用" ? -1 : +h[1], r: h[2] ? +h[2] : 0, body: [], ev: [] };
      (cur.n < 0 ? all : lv).push(cur);
      continue;
    }
    if (!cur) continue;
    if (/^\s*事件\s*[：:]/.test(line)) { cur.inEv = true; cur.ev.push(line.replace(/^\s*事件\s*[：:]\s*/, "")); continue; }
    if (cur.inEv && /^\s*(語氣|台詞|規則|備註)\s*[：:]/.test(line)) cur.inEv = false;   // 下一個「語氣：」「台詞：」開始，事件結束
    (cur.inEv ? cur.ev : cur.body).push(line);
  }
  lv.sort((x, y) => x.n - y.n || x.r - y.r);
  const txt = (arr) => arr.join("\n").trim();
  return { all: all.map((x) => txt(x.body)).filter(Boolean).join("\n"), lv: lv.map((x) => ({ n: x.n, r: x.r, body: txt(x.body), ev: txt(x.ev) })) };
}

function romancePrompt(env, a, region = 0) {
  const { all, lv: lv0 } = romanceSections(env);
  const lv = lv0.filter((x) => x.r <= region);   // 有寫 @區域 的段落：冒險要先到那一區
  const score = a.score | 0;
  const cur = lv.filter((x) => x.n <= score).pop();
  if (!all && !cur) return null;
  const done = a.ev || [];
  const key = (x) => (x.r ? x.n + "@" + x.r : x.n);   // 演過的事件：沒有 @ 的照舊記分數
  const ev = lv.find((x) => x.n <= score && x.ev && !done.includes(key(x)));
  let p = `【劇情模式的親密設定：葬寫的腳本，照著演（現在好感度 ${score}）】`;
  if (all) p += "\n" + all;
  if (cur && cur.body) p += "\n" + cur.body;
  p += "\n台詞是參考：可以照說，也可以改成意思相近的話，不要每次都說同一句。";
  if (ev) p += `\n【這一輪先演這個事件（只演這一次）：用幾句短短的話演完，再回到原本的謎題】\n${ev.ev}`;
  return { text: p, fired: ev ? key(ev) : null };
}


// 回答開頭的標籤：[開心] [開心/謝] [冷淡/兇]（全形括號也可以）
const TAG_RE = /^\s*[\[［]([^\]］\n]{1,8})[\]］]\s*/;
function parseTag(sentence) {
  const m = TAG_RE.exec(sentence);
  if (!m) return null;
  const [mood, att] = m[1].split(/[\/／]/).map((x) => x.trim());
  return { mood, att: att || "", rest: sentence.slice(m[0].length) };
}

// 一輪正常回答完成：加減分（呼叫的地方負責存）
function affApply(a, att) {
  const before = a.score;
  if (att === "兇") {
    a.score -= 3;
  } else {
    let add = 0;
    if ((a.chats | 0) < AFF_CHATS) { a.chats = (a.chats | 0) + 1; add += 1; }
    if (att === "謝" && (a.thanks | 0) < AFF_THANKS) { const t = Math.min(2, AFF_THANKS - (a.thanks | 0)); a.thanks = (a.thanks | 0) + t; add += t; }
    if (att === "笑" && (a.fun | 0) < AFF_FUN) { const t = Math.min(2, AFF_FUN - (a.fun | 0)); a.fun = (a.fun | 0) + t; add += t; }
    if (att === "認" && (a.agree | 0) < AFF_AGREE) { a.agree = (a.agree | 0) + 1; add += 1; }
    const high = a.score >= 80;   // 80 分以上變難：加分減半，這段一天最多漲 6
    if (high) add = Math.min(Math.floor(add / 2), 6 - (a.hgain | 0));
    add = Math.max(0, Math.min(add, AFF_DAY - (a.gain | 0)));
    if (high) a.hgain = (a.hgain | 0) + add;
    a.gain = (a.gain | 0) + add;
    a.score += add;
  }
  a.sulked = true;
  a.last = Date.now();
  affFix(a);
  return a.score - before;
}

// v38：選項對話加的分數。一天最多 6 分，也算在一天的總上限裡；80 分以上一樣減半
const AFF_CHOICE = 6;
function affBonus(a, n) {
  const high = a.score >= 80;
  let add = Math.min(n, AFF_CHOICE - (a.chp | 0));
  if (high) add = Math.min(Math.floor(add / 2), 6 - (a.hgain | 0));
  add = Math.max(0, Math.min(add, AFF_DAY - (a.gain | 0)));
  a.chp = (a.chp | 0) + add;
  if (high) a.hgain = (a.hgain | 0) + add;
  a.gain = (a.gain | 0) + add;
  a.score += add;
  affFix(a);
  return add;
}

function moodCode(tag, a) {
  const m = tag ? tag.mood : "";
  if (m === "開心") return a.score >= 75 ? "wink" : "happy";
  if (m === "驚訝") return "surprised";
  if (m === "思考" || m === "冷淡") return "think";
  return "normal";
}

// 舊入口（/chat）：一題一個 HTTP 請求，回應是 "PPT2" 加上一格一格的 frame
function streamAnswer(env, ctx, wavBytes, id) {
  const { readable, writable } = new TransformStream();
  const w = writable.getWriter();
  const frame = (type, data) => {
    const out = new Uint8Array(5 + data.length);
    out[0] = type.charCodeAt(0);
    new DataView(out.buffer).setUint32(1, data.length, true);
    out.set(data, 5);
    return w.write(out);
  };
  const pump = (async () => {
    try {
      await w.write(new TextEncoder().encode("PPT2"));
      await runAnswer(env, wavBytes, id, frame);
    } catch (e) {
      console.log("stream failed:", String(e.message || e));
    }
    try { await w.close(); } catch (e) {}
  })();
  if (ctx && ctx.waitUntil) ctx.waitUntil(pump);
  return new Response(readable, { headers: { "content-type": "application/octet-stream" } });
}

// ---- 常開對話入口（/ws）：對話期間一條 WebSocket 一直開著 ----
// 工牌 → 伺服器：
//   文字 {"t":"start","n":輪號,"v":聲音,"p":音調,"r":語速,"dev":0/1,"edge":0/1,"ar":0/1}  開始新的一輪（上一輪沒講完就當作打斷；ar=1 重設好感度）
//        v0.0.50 起多 "vo":0/1（0 = 語音關掉，只回文字）、"sm":-1/0/1（剛在設定切了劇情模式；-1 = 沒切）
//   二進位：這一輪的錄音（16kHz μ-law）
//   文字 {"t":"end","n":輪號}      錄完了，開始想答案
//   文字 {"t":"cancel","n":輪號}   打斷：停止這一輪
//   文字 {"t":"log","n":長度}      下一個二進位訊息是系統紀錄
//   文字 {"t":"p"}                 保持連線（伺服器回 [0][P]）
// 伺服器 → 工牌：二進位 [輪號 & 255][種類 T/A/I/E][內容]，語音切成 1KB 以下；一連上先送 [0][I]"S:好感度,保底,劇情模式"
//   每輪第一句前送 I "M:表情,好感度,保底,劇情模式"
// 有綁 Durable Object（TALK）就交給它（每則訊息各自計 CPU，免費方案也撐得住），沒有就在這裡直接處理。
// v45：知道工牌 ID 還不夠，要有工牌自己的鑰匙（韌體 0.0.59 起自動產生，見 pclink.js 的 keyOk）
async function badgeOk(request, env, id) {
  if (!env.TALK) return true;
  const r = await talkRoom(env, id).fetch(new Request("https://room/key", { headers: { "x-badge-key": request.headers.get("x-badge-key") || "" } }));
  return r.status === 200;
}
async function handleWs(request, env, url) {
  if (request.headers.get("Upgrade") !== "websocket") return new Response("Expected WebSocket\n", { status: 426 });
  const id = (url.searchParams.get("id") || "").toLowerCase();
  if (!deviceAllowed(env, id)) return new Response("Forbidden\n", { status: 403 });
  if (env.TALK) return (await badgeOk(request, env, id)) ? talkRoom(env, id).fetch(request) : new Response("Forbidden\n", { status: 403 });
  return wsSession(env, id);
}

// ---- v33 工牌冒險的美術包：工牌開冒險時看版本代號不同，就從同一條連線整包下載（{"t":"gart"}），寫進自己的快閃記憶體 ----
// 美術包只在打包的電腦上產生（gameart.js 的 GAME_BADGE，base64），不進 GitHub。沒有美術包時工牌用程式畫的暫代圖
let BADGE_BIN = null;
function badgeArt() {
  if (!GA.GAME_BADGE) return null;
  if (!BADGE_BIN) BADGE_BIN = new Uint8Array(Buffer.from(GA.GAME_BADGE, "base64"));
  return BADGE_BIN;
}
const badgeArtTag = () => { const b = badgeArt(); return b ? (GA.GAME_BADGE_HASH || "-") + "\t" + b.length : "-"; };

// ---- 網頁版（/web）：密碼登入後打字聊天、看進度。跟工牌共用好感度、劇情進度、對話記憶 ----
const webDevice = (env) => (env.WEB_DEVICE || (env.DEVICE_IDS || "").split(",")[0] || "").trim().toLowerCase();
async function webToken(env, id) {
  const k = await crypto.subtle.importKey("raw", new TextEncoder().encode(env.WEB_PASSWORD), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  const sig = await crypto.subtle.sign("HMAC", k, new TextEncoder().encode("passport-web-v1|" + id));
  return [...new Uint8Array(sig)].map((b) => b.toString(16).padStart(2, "0")).join("");
}
function sameStr(a, b) {
  if (typeof a !== "string" || typeof b !== "string" || a.length !== b.length) return false;
  let d = 0;
  for (let i = 0; i < a.length; i++) d |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return d === 0;
}
async function webAuthed(request, env, id) {
  const m = /(?:^|;\s*)pw=([0-9a-f]{64})/.exec(request.headers.get("cookie") || "");
  return !!m && sameStr(m[1], await webToken(env, id));
}
const json = (o, status = 200, extra = {}) => new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-store", ...extra } });

async function webState(env, id) {
  const [a, st] = await Promise.all([affGet(env, id), stGet(env, id)]);
  const score = a && typeof a.score === "number" ? a.score : AFF_START;
  const floor = a && typeof a.score === "number" ? (a.floor | 0) : AFF_START;
  const q = storyProgress(st, score);
  const strip = (l) => (l || []).map(({ title, ...r }) => r);   // 網頁只顯示章節和狀態，不送標題
  return { score, floor, mode: st.mode, quests: { main: strip(q.main), side: strip(q.side) } };
}

async function handleWeb(request, env, url) {
  const id = webDevice(env);
  if (request.method === "GET" && (url.pathname === "/web" || url.pathname === "/web/")) {
    return new Response(WEB_HTML.replaceAll("__VER__", VERSION), { headers: { "content-type": "text/html; charset=utf-8", "cache-control": "no-store", "x-frame-options": "DENY" } });
  }
  // 網頁版的程式和工牌的圖、字型：網址帶版本號，瀏覽器存著用，省免費額度
  const forever = { "cache-control": "public, max-age=31536000, immutable" };
  if (request.method === "GET" && url.pathname === "/web/app.js") {
    return new Response(WEB_APP.replaceAll("__VER__", VERSION), { headers: { "content-type": "text/javascript; charset=utf-8", ...forever } });
  }
  if (request.method === "GET" && url.pathname === "/web/pc") {   // v45 連接電腦：頁面本身沒有資料，動作要登入
    return new Response(PC_HTML, { headers: { "content-type": "text/html; charset=utf-8", "cache-control": "no-store", "x-frame-options": "DENY" } });
  }
  if (request.method === "GET" && url.pathname === "/web/crt.js") {   // v39：三頁共用的 CRT 效果
    return new Response(WEB_CRT, { headers: { "content-type": "text/javascript; charset=utf-8", ...forever } });
  }
  if (request.method === "GET" && url.pathname === "/web/assets.json") {
    return new Response(WEB_ASSETS, { headers: { "content-type": "application/json; charset=utf-8", ...forever } });
  }
  // v26 冒險：頁面和美術設定表誰都可以開（裡面沒有資料），存檔要登入
  if (request.method === "GET" && (url.pathname === "/web/game" || url.pathname === "/web/game/")) {
    return new Response(GAME_HTML.replaceAll("__VER__", VERSION), { headers: { "content-type": "text/html; charset=utf-8", "cache-control": "no-cache", "x-frame-options": "DENY" } });
  }
  if (request.method === "GET" && url.pathname === "/web/game/art.json") {
    return new Response(JSON.stringify(GAME_ART || {}), { headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-cache" } });
  }
  if (request.method === "GET" && (url.pathname === "/web/chart" || url.pathname === "/web/chart/")) {   // v38 命盤頁：頁面本身沒有資料，資料要登入
    return new Response(CHART_HTML.replaceAll("__VER__", VERSION), { headers: { "content-type": "text/html; charset=utf-8", "cache-control": "no-cache", "x-frame-options": "DENY" } });
  }
  if (!env.WEB_PASSWORD) return json({ error: "WEB_PASSWORD not set" }, 503);
  if (!deviceAllowed(env, id) || !env.TALK) return json({ error: "no device" }, 500);
  if (request.method === "POST" && url.pathname === "/web/login") {
    let pw = "";
    try { pw = String((await request.json()).pw || ""); } catch (e) {}
    if (!sameStr(pw, env.WEB_PASSWORD)) { await sleep(1000); return json({ ok: false }, 403); }
    return json({ ok: true }, 200, { "set-cookie": `pw=${await webToken(env, id)}; Path=/web; Max-Age=2592000; HttpOnly; Secure; SameSite=Strict` });
  }
  if (!(await webAuthed(request, env, id))) return json({ error: "login" }, 401);
  const pcOp = request.method === "POST" && /^\/web\/pc\/(list|add|del|rekey|pager|auto)$/.exec(url.pathname);
  if (pcOp) return talkRoom(env, id).fetch(new Request("https://room/pcweb?op=" + pcOp[1], { method: "POST", body: await request.text() }));
  if (request.method === "GET" && url.pathname === "/web/log") return readLog(env, id);
  if (request.method === "GET" && url.pathname === "/web/heard") return handleHeard(env, id);
  if (url.pathname === "/web/chart/data") {   // v38 命盤：跟聊天同一個房間，她聊天時直接讀得到
    if (!["GET", "PUT", "DELETE"].includes(request.method)) return json({ error: "method" }, 405);
    let body;
    if (request.method === "PUT") {
      if (+(request.headers.get("content-length") || 0) > CHART_MAX) return json({ error: "too big" }, 413);
      body = await request.text();
      const bad = chartBad(body);
      if (bad) return json({ error: bad === 413 ? "too big" : "bad chart" }, bad);
    }
    return talkRoom(env, id).fetch(new Request(`https://room/chart?id=${encodeURIComponent(id)}`, { method: request.method, body }));
  }
  if (url.pathname === "/web/chart/read" && (request.method === "GET" || request.method === "POST")) {   // v40 晞亞的解讀
    return talkRoom(env, id).fetch(new Request(`https://room/chartread?id=${encodeURIComponent(id)}`, { method: request.method }));
  }
  if (request.method === "GET" && url.pathname === "/web/state") return json(await webState(env, id));
  if (url.pathname === "/web/game/state" && request.method === "GET") {   // v36：附上版本，開著的舊網頁看到就自己重新載入
    const r = await gameCall(env, id, "/game/state");
    const h = new Headers(r.headers); h.set("x-ver", VERSION); h.set("cache-control", "no-store");
    return new Response(r.body, { status: r.status, headers: h });
  }
  if (url.pathname === "/web/game/save" && request.method === "GET") return gameCall(env, id, "/game/save");
  if (url.pathname === "/web/game/act" && request.method === "POST") {
    let a = {};
    try { a = await request.json(); } catch (e) {}
    return gameCall(env, id, "/game/act", a);
  }
  if (request.method === "POST" && url.pathname === "/web/mode") {
    let sm = 0;
    try { sm = (await request.json()).sm ? 1 : 0; } catch (e) {}
    const [a, st, gm] = await Promise.all([affGet(env, id), stGet(env, id), sm && env.GAME !== "0" ? gamePeek(env, id) : null]);
    storyRoute(st, "", a && typeof a.score === "number" ? a.score : AFF_START, sm, gm && gm.want);
    await stPut(env, id, st);
    return json(await webState(env, id));
  }
  if (request.method === "POST" && url.pathname === "/web/chat") {
    // 打字送 JSON {text}，按住說話送 16kHz WAV；設定（語音、聲音、劇情模式…）放在網址參數
    const ct = request.headers.get("content-type") || "";
    const body = await request.arrayBuffer();
    if (body.byteLength > 44 + MAX_UPLOAD) return json({ error: "too long" }, 413);
    const q = new URLSearchParams(url.search);
    q.set("id", id);
    return talkRoom(env, id).fetch(new Request(`https://room/webchat?${q}`, { method: "POST", body, headers: { "content-type": ct } }));
  }
  return json({ error: "not found" }, 404);
}

// ---- v26 冒險：存檔放在工牌 ID 那一個 Durable Object（跟好感度、劇情進度同一個），一次只處理一個請求 ----
function gameCall(env, id, path, body) {
  const req = new Request("https://room" + path, body ? { method: "POST", body: JSON.stringify(body), headers: { "content-type": "application/json" } } : {});
  if (env.AFF_LOCAL && env.STORE) return gameRoom(env.STORE, path, req);
  return env.TALK.get(env.TALK.idFromName(id)).fetch(req);
}
async function gamePeek(env, id) {   // 聊天前讀一下：戰況（給她聊）、在第幾區、手上還沒用的關鍵字
  if (!env.TALK && !(env.AFF_LOCAL && env.STORE)) return null;
  try {
    const r = await gameCall(env, id, "/game/peek");
    return r.ok ? await r.json() : null;
  } catch (e) {
    console.log("game peek failed:", String(e.message || e).slice(0, 80));
    return null;
  }
}
// 劇情模式：他說的話裡提到了手上（還沒用過）的關鍵字 → 這一題的線索編號（從 0 開始）
function gameHits(game, st, q) {
  if (!game || !game.keys || !st || !st.q || !q) return [];
  const norm = (x) => String(x).replace(/\s+/g, "").toLowerCase();
  const K = gameKeys()[st.q] || [], h = norm(q), got = (st.clues && st.clues[st.q]) || [];
  return game.keys.filter((k) => k.startsWith(st.q + ":")).map((k) => +k.split(":")[1])
    .filter((i) => K[i] && h.includes(norm(K[i])) && !got.includes(i));
}

// 在工牌的房間裡回答網頁打的字（對話記憶跟工牌共用）。回傳一行一個 JSON：T 文字、M 表情、A 語音（base64）、E 結束
function webChat(env, id, state, request) {
  const { readable, writable } = new TransformStream();
  const w = writable.getWriter();
  const enc = new TextEncoder(), dec = new TextDecoder();
  let gone = false;   // 網頁那邊關掉或打斷了：不用再想、再念
  const line = (o) => (gone ? Promise.resolve() : w.write(enc.encode(JSON.stringify(o) + "\n")).catch(() => { gone = true; }));
  (async () => {
    try {
      const q = new URL(request.url).searchParams;
      let text = null, wavBytes = null;
      if ((request.headers.get("content-type") || "").startsWith("audio/wav")) {
        // 網頁錄的音：只收 16kHz 單聲道 16-bit，拿掉檔頭重新包（跟工牌錄音走同一條路）
        const u8 = new Uint8Array(await request.arrayBuffer());
        const dv = new DataView(u8.buffer);
        const okWav = u8.length > 44 && dv.getUint32(0) === 0x52494646 && dv.getUint16(22, true) === 1 &&
          dv.getUint32(24, true) === 16000 && dv.getUint16(34, true) === 16;
        const pcm = okWav ? u8.subarray(44, 44 + ((u8.length - 44) & ~1)) : new Uint8Array(0);
        if (pcm.length < 16000 * 2 * 0.3) { await line({ t: "T", s: okWav ? "太短了，按住再說一次。" : "錄音格式不對。" }); await line({ t: "E" }); return; }
        wavBytes = wav(pcm, 16000);
      } else {
        let o = {};
        try { o = JSON.parse(await request.text()); } catch (e) {}
        text = String(o.text || "").replace(/\s+/g, " ").trim();
        text = text.slice(0, text.startsWith("#pod got ") ? 3000 : 200);   // v42：瀏覽器找到的節目清單比較長
        if (!text) { await line({ t: "T", s: "你要說什麼？" }); await line({ t: "E" }); return; }
        if (o.vo === 0) q.set("vo", "0");
      }
      const tenv = voiceFrom(env, { v: q.get("v"), p: q.get("p"), r: q.get("r") });
      tenv.STORE = state.storage;
      tenv.CHART_VIEW = "1";   // v40：網頁可以叫出命盤頁
      tenv.PAGES = "1";        // v41：日記、Podcast
      tenv.WEB_CHAT = "1";   // v38：網頁可以顯示選項按鈕
      if (env.TALK_WHERE === "off") tenv.AFF_LOCAL = true;
      if (q.get("vo") === "0") tenv.SPEAK_OFF = "1";   // 網頁設定「語音」關掉：只回文字
      if (q.get("ar") === "1") tenv.AFF_RESET = "1";   // 網頁設定裡按了重設好感度
      if (q.get("nr") === "1") tenv.NOTES_RESET = "1";   // v37：網頁設定裡按了忘記聊天筆記
      const sm = q.get("sm");
      if (sm === "0" || sm === "1") tenv.STORY_SM = sm;   // 網頁切了劇情模式但當時沒送到
      const frame = async (type, data) => {
        if (type === "T") return line({ t: "T", s: dec.decode(data) });
        if (type === "A") return line({ t: "A", b: Buffer.from(data).toString("base64") });
        if (type === "E") return line({ t: "E" });
        if (type === "V") { const v = dec.decode(data); return line(v[0] === "{" ? { t: "V", ...JSON.parse(v) } : { t: "V", p: +v }); }   // v40 命盤頁
        if (type === "C") return line({ t: "C", o: JSON.parse(dec.decode(data)) });   // v38 選項按鈕
        const m = dec.decode(data);
        if (m.startsWith("M:")) return line({ t: "M", m: m.slice(2) });
      };
      await runAnswer(tenv, wavBytes, id, frame, () => gone, text);
    } catch (e) {
      console.log("web chat failed:", String(e.message || e));
      try { await line({ t: "T", s: "出錯了：" + shortErr(e) }); } catch (e2) {}
    } finally {
      try { await w.close(); } catch (e) {}   // 提早結束（太短、沒字）也要關，不然網頁一直等
    }
  })();
  return new Response(readable, { headers: { "content-type": "application/x-ndjson; charset=utf-8", "cache-control": "no-store" } });
}

// 每台工牌一個房間。預設放在美西（wnam）：Groq 在美國比較近，Google 也不會擋，
// Gemini 就不用繞 Apps Script。設 TALK_WHERE=off 回到舊的（離工牌最近的）房間。
function talkRoom(env, id) {
  const where = env.TALK_WHERE === "off" ? "" : (env.TALK_WHERE || "wnam");
  const oid = env.TALK.idFromName(where ? `${id}@${where}` : id);
  return where ? env.TALK.get(oid, { locationHint: where }) : env.TALK.get(oid);
}

// ---- 劇情模式燒機測試（badge_test.py --story）----
// POST /storytest?id=工牌ID&on=1 開始（從第 1 題、全新的測試進度開始），on=0 結束並回傳成績。
// 開著的時候，這台工牌在開發者模式下問的每一題都換成測試題（見 storytest.js），最多 TEST_MINUTES 分鐘。
async function handleStoryTest(request, env, url) {
  const id = (url.searchParams.get("id") || "").toLowerCase();
  if (request.method !== "POST") return new Response("POST only\n", { status: 405 });
  if (!deviceAllowed(env, id)) return new Response("Forbidden\n", { status: 403 });
  if (!env.TALK) return new Response("需要 Durable Object（TALK）\n", { status: 500 });
  if (!(await webAuthed(request, env, id)) && !(await badgeOk(request, env, id))) return new Response("Forbidden\n", { status: 403 });
  return talkRoom(env, id).fetch(new Request(`https://room/stest?id=${encodeURIComponent(id)}&on=${url.searchParams.get("on") === "1" ? 1 : 0}`, { method: "POST" }));
}
async function storyTestSet(state, id, on) {
  const prev = (await state.storage.get("stest")) || null;
  await state.storage.delete("h:test:" + id);
  if (on) await state.storage.put("stest", { until: Date.now() + TEST_MINUTES * 60000, i: 0, st: null, done: 0, ok: 0, mode: 0 });
  else await state.storage.delete("stest");
  const r = prev ? { done: prev.done | 0, ok: prev.ok | 0, mode: prev.mode | 0 } : { done: 0, ok: 0, mode: 0 };
  return new Response(JSON.stringify({ on, ...r }), { headers: { "content-type": "application/json" } });
}
// 下一題（每 12 題一輪，每輪從全新的測試進度開始）；沒開或過期就回 null
async function storyTestNext(state, id) {
  const t = await state.storage.get("stest");
  if (!t) return null;
  if (Date.now() > t.until) { await state.storage.delete("stest"); return null; }
  const list = testItems();
  const line = t.i % list.length;
  if (line === 0) { t.st = null; await state.storage.delete("h:test:" + id); }
  t.i++;
  await state.storage.put("stest", t);
  return { line, round: Math.floor((t.i - 1) / list.length) + 1, total: list.length, item: list[line], st: t.st, result: null };
}
async function storyTestDone(state, test) {
  const t = await state.storage.get("stest");
  if (!t) return;
  t.st = test.st;
  if (test.result) { t.done++; if (test.result.ok) t.ok++; if (test.result.modeOk) t.mode++; }
  await state.storage.put("stest", t);
}

// 開發者模式：伺服器收到的最後一段錄音，登入網頁後開 /web/heard 就能聽（判斷是麥克風還是辨識的問題）
async function handleHeard(env, id) {
  if (!env.TALK) return new Response("需要 Durable Object（TALK）\n", { status: 500 });
  return talkRoom(env, id).fetch(new Request("https://room/heard"));
}

export class TalkRoom {
  constructor(state, env) {
    this.env = env; this.state = state; this.pc = new PcLink(state); this.sess = new Map();
    // 工牌、電腦定時送的「我還在」由 Cloudflare 直接回，不用叫醒這個房間（閒著的連線才不會一直吃免費額度）
    if (state.setWebSocketAutoResponse) state.setWebSocketAutoResponse(new WebSocketRequestResponsePair('{"t":"p"}', "p"));
  }
  session(ws) {   // 休眠醒來時，連線還在、記憶體沒了：重建一個空的
    let s = this.sess.get(ws);
    if (!s) this.sess.set(ws, (s = badgeSession(this.env, (ws.deserializeAttachment() || {}).id || "", this.state, ws, this.pc)));
    return s;
  }
  async webSocketMessage(ws, data) {
    if (data instanceof Blob) data = await data.arrayBuffer();
    if ((ws.deserializeAttachment() || {}).pc) return typeof data === "string" ? this.pc.onPc(ws, data) : undefined;
    return this.session(ws).message(data);
  }
  webSocketClose(ws, code) {
    const s = this.sess.get(ws);
    if (s) { s.close(); this.sess.delete(ws); }
    try { ws.close(code === 1005 || code === 1006 ? 1000 : code); } catch (e) { /* 已經關了 */ }
  }
  webSocketError(ws) { this.webSocketClose(ws, 1000); }
  async fetch(request) {
    if (!this.v44) {   // v44：以前只靠 ID 就聽得到的那段錄音，刪掉一次
      this.v44 = true;
      if (!(await this.state.storage.get("wiped44"))) { await this.state.storage.delete("lastwav"); await this.state.storage.put("wiped44", 1); }
    }
    const url = new URL(request.url);
    if (url.pathname === "/key") return new Response(null, { status: (await keyOk(this.state, request.headers.get("x-badge-key"))) ? 200 : 403 });
    if (url.pathname === "/pc") return this.pc.accept(request);
    if (url.pathname === "/pcweb") { let o = {}; try { o = await request.json(); } catch (e) { /* 沒有內容 */ } return json(await this.pc.web(url.searchParams.get("op"), o)); }
    if (url.pathname === "/log") {
      const env = { ...this.env, STORE: this.state.storage };
      if (request.method === "POST") { await appendLog(env, "dev", await request.text()); return new Response("ok\n"); }
      return new Response((await storeGet(env, "log:dev")) || "", { headers: { "content-type": "text/plain; charset=utf-8" } });
    }
    if (url.pathname === "/aff" || url.pathname === "/st") {   // 好感度、劇情進度（這個物件的名稱就是工牌 ID）
      const k = url.pathname.slice(1);
      if (request.method === "PUT") { await this.state.storage.put(k, await request.json()); return new Response("ok\n"); }
      return new Response(JSON.stringify((await this.state.storage.get(k)) || null), { headers: { "content-type": "application/json" } });
    }
    if (url.pathname === "/chart") {   // v38 命盤
      const k = "chart:" + (url.searchParams.get("id") || "").toLowerCase();
      const rk = "cread:" + k.slice(6);
      if (request.method === "PUT") {
        const next = await request.text(), birth = (t) => { try { return JSON.stringify(JSON.parse(t).birth); } catch (e) { return ""; } };
        const old = await this.state.storage.get(k);
        if (old && birth(old) !== birth(next)) await this.state.storage.delete(rk);   // 換了出生資料：舊的解讀不能用
        await this.state.storage.put(k, next);
        return json({ ok: true });
      }
      if (request.method === "DELETE") { await this.state.storage.delete(k); await this.state.storage.delete(rk); return json({ ok: true }); }
      return new Response((await this.state.storage.get(k)) || "null", { headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-store" } });
    }
    if (url.pathname === "/chartread") {   // v40 晞亞的解讀：GET 讀存著的，POST 重新講一次
      const id = (url.searchParams.get("id") || "").toLowerCase(), k = "cread:" + id;
      if (request.method === "GET") return json({ t: (await this.state.storage.get(k)) || "" });
      const raw = await this.state.storage.get("chart:" + id);
      if (!raw) return json({ error: "no chart" }, 404);
      if (this.reading) return json({ error: "busy" }, 429);
      this.reading = true;
      try {
        const t = await chartRead(this.env, JSON.parse(raw));
        if (!t) return json({ error: "ai busy" }, 503);
        const now = await this.state.storage.get("chart:" + id);   // 講的時候盤被刪掉或換掉：不存
        if (now && JSON.stringify(JSON.parse(now).birth) === JSON.stringify(JSON.parse(raw).birth)) await this.state.storage.put(k, t);
        return json({ t });
      } finally { this.reading = false; }
    }
    if (url.pathname.startsWith("/game/")) return gameRoom(this.state.storage, url.pathname, request);   // v26 冒險存檔
    if (url.pathname === "/stest") return storyTestSet(this.state, (url.searchParams.get("id") || "").toLowerCase(), url.searchParams.get("on") === "1");
    if (url.pathname === "/webchat") return webChat(this.env, (url.searchParams.get("id") || "").toLowerCase(), this.state, request);
    if (url.pathname === "/heard") {
      const w = await this.state.storage.get("lastwav");
      if (!w) return new Response("還沒有錄音（要在工牌開發者模式下問一題）\n", { status: 404, headers: { "content-type": "text/plain; charset=utf-8" } });
      return new Response(w, { headers: { "content-type": "audio/wav", "cache-control": "no-store" } });
    }
    const id = (url.searchParams.get("id") || "").toLowerCase();
    if (!this.state.acceptWebSocket) return wsSession(this.env, id, this.state);
    for (const old of this.state.getWebSockets("badge")) try { old.close(4000, "replaced"); } catch (e) { /* 已經斷了 */ }   // 同一台只留最新的一條
    const [client, server] = Object.values(new WebSocketPair());
    this.state.acceptWebSocket(server, ["badge"]);
    server.serializeAttachment({ id });
    const s = this.session(server);
    this.state.waitUntil(s.hello().then(() => this.pc.tellBadge(server)));
    return new Response(null, { status: 101, webSocket: client });
  }
}

function wsSession(env, id, state = null) {   // 沒有休眠功能時的舊接法（測試用）
  const [client, server] = Object.values(new WebSocketPair());
  // 2026-03-17 之後的相容日期，二進位訊息預設變成 Blob：一定要在 accept() 之前改回 ArrayBuffer
  server.binaryType = "arraybuffer";
  server.accept();
  const s = badgeSession(env, id, state, server, null);
  server.addEventListener("message", (ev) => s.message(ev.data));
  server.addEventListener("close", s.close);
  server.addEventListener("error", s.close);
  s.hello();
  return new Response(null, { status: 101, webSocket: client });
}

function badgeSession(env, id, state, server, pc) {
  let cur = null;        // 正在收錄音的這一輪
  let running = null;    // 正在回答的那一輪
  let logNext = 0;       // 下一個二進位訊息是系統紀錄
  const send = (turn, type, data) => {
    if (turn.cancelled) return;
    const MAX = 1024;
    for (let off = 0; off === 0 || off < data.length; off += MAX) {
      const piece = data.subarray(off, off + MAX);
      const out = new Uint8Array(2 + piece.length);
      out[0] = turn.n & 255;
      out[1] = type.charCodeAt(0);
      out.set(piece, 2);
      try { server.send(out); } catch (e) { turn.cancelled = true; return; }
      if (data.length === 0) break;
    }
  };
  const cancel = (t) => { if (t && !t.cancelled) { t.cancelled = true; console.log("ws cancel turn", t.n); } };
  const message = (data) => {   // 回傳 promise 的話，等它做完房間才能休眠
    if (typeof data !== "string") {
      if (!(data instanceof ArrayBuffer)) { console.log("ws: unexpected binary type", Object.prototype.toString.call(data)); return; }
      const u8 = new Uint8Array(data);
      if (logNext) {
        logNext = 0;
        appendLog(state ? { ...env, STORE: state.storage } : env, state ? "dev" : id, new TextDecoder().decode(u8))
          .catch((e) => console.log("log save failed:", String(e.message || e)));
        return;
      }
      if (cur && !cur.ended && cur.bytes + u8.length <= (cur.opts.pc ? PC_UPLOAD : MAX_UPLOAD) / 2) { cur.chunks.push(u8); cur.bytes += u8.length; }
      return;
    }
    let m;
    try { m = JSON.parse(data); } catch (e) { return; }
    if (m.t === "start") {
      cancel(cur); cancel(running);
      cur = { n: m.n | 0, chunks: [], bytes: 0, ended: false, cancelled: false, opts: m };
    } else if (m.t === "end" && cur && cur.n === (m.n | 0) && !cur.ended) {
      const turn = cur;
      turn.ended = true;
      running = turn;
      const ulaw = new Uint8Array(turn.bytes);
      let off = 0;
      for (const c of turn.chunks) { ulaw.set(c, off); off += c.length; }
      turn.chunks = null;
      const pcm = ulawToPcm(ulaw);
      const tenv = voiceFrom(env, turn.opts);
      if (state) tenv.STORE = state.storage;   // 對話記憶存在這台工牌自己的儲存，不用 KV 額度
      if (state && env.TALK_WHERE === "off") tenv.AFF_LOCAL = true;   // 這個房間就是工牌 ID 本身
      const frame = async (type, data) => send(turn, type, data);
      return (async () => {
        // v28：記下工牌是不是開著開發者模式（冒險的測試加速只有開著時能用）；有變才寫
        if (state && GDEV.get(id) !== !!turn.opts.dev) { GDEV.set(id, !!turn.opts.dev); state.storage.put("gdev", { on: !!turn.opts.dev, t: Date.now() }).catch(() => {}); if (env.TALK_WHERE !== "off") gameCall(env, id, "/game/gdev", { on: !!turn.opts.dev }).catch(() => {}); }   // v34：冒險存檔那個物件也要知道
        // 劇情燒機測試開著（電腦叫的）、工牌又在開發者模式：這一題換成測試題，不動真的進度
        const test = state && turn.opts.dev ? await storyTestNext(state, id) : null;
        if (test) {
          tenv.TEST = test;
          tenv.SPEAK_OFF = "1";
        } else {
          if (turn.opts.ar) tenv.AFF_RESET = "1";   // 工牌設定裡按了重設好感度
          if (turn.opts.vo === 0) tenv.SPEAK_OFF = "1";   // 工牌設定「語音」關掉：只回文字
          if (turn.opts.sm === 0 || turn.opts.sm === 1) tenv.STORY_SM = String(turn.opts.sm);   // 工牌設定剛切了劇情模式
          if (turn.opts.cp >= 3) tenv.PC = pc;   // 韌體 0.0.59 起：語音輸入、呼叫器
          if (turn.opts.cp >= 2) tenv.PAGES = "1";   // 韌體 0.0.58 起：日記、Podcast
          if (turn.opts.cp) tenv.CHART_VIEW = "1";   // 韌體 0.0.57 起：畫得出命盤頁
          if (typeof turn.opts.bat === "number") { tenv.BAT = turn.opts.bat; tenv.CHG = turn.opts.chg ? 1 : 0; }   // v0.0.51 起：電量（她會說想睡）
        }
        if (test) {
          await runAnswer(tenv, null, id, frame, () => turn.cancelled);
          await storyTestDone(state, test);
          return;
        }
        const ask = String(turn.opts.q || "").replace(/\s+/g, " ").trim().slice(0, 60);   // 命盤頁的「聽她說」：直接問一句話，沒有錄音
        if (turn.opts.pc && pc) {   // v45 語音輸入：聽寫完打進電腦，不經過晞亞
          let t;
          try {
            t = ask === "#enter" ? await pc.enter() : pcm.length < 16000 * 2 * 0.3 ? "太短了，按住再說一次\n"
              : await pc.type(() => transcribe(tenv, wav(pcm, 16000), { type: true }), () => turn.cancelled);
          } catch (e) { console.log("pc type failed:", String(e.message || e)); t = "聽寫失敗，再說一次\n"; }
          send(turn, "T", new TextEncoder().encode(t));
          send(turn, "E", new Uint8Array(0));
          return;
        }
        if (ask) {
          await runAnswer(tenv, null, id, frame, () => turn.cancelled, ask);
          return;
        }
        if (pcm.length < 16000 * 2 * 0.3) {
          send(turn, "T", new TextEncoder().encode("太短了，按一下再說一次。"));
          send(turn, "E", new Uint8Array(0));
          return;
        }
        const wavBytes = wav(pcm, 16000);
        if (state && tenv.DEV_INFO === "1") {
          state.storage.put("lastwav", wavBytes).catch((e) => console.log("lastwav save failed:", String(e.message || e)));
        }
        await runAnswer(tenv, wavBytes, id, frame, () => turn.cancelled);
      })().catch((e) => console.log("ws turn failed:", String(e.message || e)));
    } else if (m.t === "cancel") {
      if (running && running.n === (m.n | 0)) cancel(running);
      if (cur && cur.n === (m.n | 0)) cancel(cur);
    } else if (m.t === "log") {
      logNext = 1;
    } else if (m.t === "g" || m.t === "ga") {
      // v33 工牌冒險：{"t":"g","since":時間} 讀狀態、{"t":"ga","a":{動作},"since":時間} 做一個動作
      // 回：輪號 0、種類 G 的文字（可能切成好幾段），最後一個空的 H 表示結束
      const bturn = { n: 0, cancelled: false };
      return (async () => {
        const path = m.t === "ga" ? "/game/act" : "/game/state";
        const body = m.t === "ga" && m.a && typeof m.a === "object" ? m.a : null;
        const req = new Request("https://room" + path, body ? { method: "POST", body: JSON.stringify(body), headers: { "content-type": "application/json" } } : {});
        let txt;
        if (env.GAME === "0") txt = "t\tr\t-\t冒險目前關閉";
        else {
          // 跟網頁同一份存檔：放在工牌 ID 那個物件。對話房間就是它本身（TALK_WHERE=off）時直接讀自己的儲存，不然問那個物件
          const res = state && env.TALK_WHERE === "off" ? await gameRoom(state.storage, path, req) : await gameCall(env, id, path, body || undefined);
          const j = await res.json();
          txt = j.s ? gameBadge(j.s, j.r || null, +m.since || 0, badgeArtTag()) : "t\tr\t-\t" + String(j.error || (j.r && j.r.msg) || "冒險讀取失敗").replace(/[\t\n]/g, " ");
        }
        send(bturn, "G", new TextEncoder().encode(txt));
        send(bturn, "H", new Uint8Array(0));
      })().catch((e) => {
        console.log("ws game failed:", String(e.message || e).slice(0, 120));
        send(bturn, "G", new TextEncoder().encode("t\tr\t-\t冒險讀取失敗，等一下再試"));
        send(bturn, "H", new Uint8Array(0));
      });
    } else if (m.t === "gart") {
      // v33：工牌要美術包。回：輪號 0、種類 A 的資料（每段 1024 bytes），最後一個空的 H 表示結束；沒有美術包就只回 H
      const bturn = { n: 0, cancelled: false }, b = badgeArt();
      if (b) send(bturn, "A", b);
      send(bturn, "H", new Uint8Array(0));
    } else if (m.t === "p") {
      // 回一聲讓工牌知道連線還活著（輪號 0、種類 P）
      try { server.send(new Uint8Array([0, 80])); } catch (e) { /* 已經斷了 */ }
    }
  };
  // 一連上就先送目前的好感度和劇情模式（輪號 0、I "S:分數,保底,模式"），工牌開機就能畫出愛心、切對顏色。
  // 只讀：不抽當天的心情、不寫入（每天的變化等第一次聊天才算）。還沒有分數就不送。
  const hello = async () => {
    if (!id || env.AFF === "0") return;
    const aenv = Object.create(env);
    if (state) { aenv.STORE = state.storage; if (env.TALK_WHERE === "off") aenv.AFF_LOCAL = true; }
    await Promise.all([affGet(aenv, id), env.STORY !== "0" ? stGet(aenv, id) : null]).then(([a, st]) => {
      if (!a || typeof a.score !== "number") return;
      const t = new TextEncoder().encode(`S:${a.score},${a.floor | 0},${st && st.mode ? 1 : 0}`);
      const out = new Uint8Array(2 + t.length);
      out[0] = 0; out[1] = 73;   // 'I'
      out.set(t, 2);
      try { server.send(out); } catch (e) { /* 已經斷了 */ }
    }).catch((e) => console.log("aff sync failed:", String(e.message || e).slice(0, 80)));
  };
  const closeAll = () => { cancel(cur); cancel(running); if (BUDGET) azureBudgetSave(env, BUDGET.b, true); };
  return { message, hello, close: closeAll };
}

// 常開連線送來的語音設定（跟 x-voice 等標頭同樣的檢查）
function voiceFrom(env, o) {
  const ok = (v, re) => (typeof v === "string" && re.test(v) ? v : null);
  const e = Object.create(env);
  e.TTS_VOICE = ok(o.v, /^[a-z]{2}-[A-Z]{2}-[A-Za-z]+Neural$/) || env.TTS_VOICE;
  e.TTS_PITCH = ok(o.p, /^[+-]\d{1,2}Hz$/) || env.TTS_PITCH;
  e.TTS_RATE = ok(o.r, /^[+-]\d{1,2}%$/) || env.TTS_RATE;
  if (o.edge) e.TTS_FORCE_EDGE = "1";
  e.DEV_INFO = o.dev ? "1" : "";
  return lazyProsody(e);
}

// 工牌設定選單選的聲音／音調／語速（x-voice、x-pitch、x-rate），格式不對就用預設
function withVoice(request, env) {
  const pick = (name, re) => {
    const v = request.headers.get(name);
    return v && re.test(v) ? v : null;
  };
  const e = Object.create(env);   // 保留 env 裡的金鑰和 KV，只蓋掉語音設定
  e.TTS_VOICE = pick("x-voice", /^[a-z]{2}-[A-Z]{2}-[A-Za-z]+Neural$/) || env.TTS_VOICE;
  e.TTS_PITCH = pick("x-pitch", /^[+-]\d{1,2}Hz$/) || env.TTS_PITCH;
  e.TTS_RATE = pick("x-rate", /^[+-]\d{1,2}%$/) || env.TTS_RATE;
  // 工牌開發者模式：x-tts: edge = 這次只用 Edge（比較 Azure／Edge 用）；x-dev: 1 = 結尾多送一格除錯資訊
  if (request.headers.get("x-tts") === "edge") e.TTS_FORCE_EDGE = "1";
  e.DEV_INFO = request.headers.get("x-dev") === "1" ? "1" : "";
  if (request.headers.get("x-aff-reset") === "1") e.AFF_RESET = "1";   // 工牌設定裡按了重設好感度
  if (request.headers.get("x-speak") === "0") e.SPEAK_OFF = "1";        // 工牌設定「語音」關掉
  const sm = request.headers.get("x-story");
  if (sm === "0" || sm === "1") e.STORY_SM = sm;                         // 工牌設定剛切了劇情模式
  return lazyProsody(e);
}

// 慵懶語氣：語速再慢一點、音調再低一點（加在工牌設定的值上面）
function lazyProsody(env) {
  const e = Object.create(env);
  const dr = parseInt(env.LAZY_RATE ?? "-8", 10) || 0;
  const dp = parseInt(env.LAZY_PITCH ?? "-10", 10) || 0;
  const r = parseInt(env.TTS_RATE || "+10%", 10) + dr;
  const p = parseInt(env.TTS_PITCH || "+25Hz", 10) + dp;
  const sign = (n) => (n >= 0 ? "+" : "") + n;
  e.TTS_RATE = sign(Math.max(-50, Math.min(50, r))) + "%";
  e.TTS_PITCH = sign(Math.max(-50, Math.min(50, p))) + "Hz";
  return e;
}

// 語音關掉時用：不合成，只照順序通知「這句送出去了」（被打斷時記得講到哪）
function silentSpeaker() {
  return { stats: { azure: 0, edge: 0 }, add(text, onStart = null) { if (onStart) onStart(); }, async finish() {} };
}

// 語音合成排隊：最多同時合成 2 句（先把下一句準備好），但一定照順序送出
function makeSpeaker(env, write, cancelled = () => false) {
  let chain = Promise.resolve();
  let active = 0;
  // 有設 Azure：先把這個月用了多少字讀出來（跟聽寫同時進行，不拖慢）
  const budget = azureEnabled(env) && env.TTS_FORCE_EDGE !== "1" ? azureBudgetLoad(env) : null;
  const stats = { azure: 0, edge: 0 };
  // 沒有 Azure：第一句的 Edge 語音連線現在就先開（跟聽寫、AI 回答同時進行），第一句好了就不用再等連線
  let warm = budget ? null : edgeOpen().catch((e) => { console.log("edge preopen failed:", String(e.message || e).slice(0, 80)); return null; });
  const waiters = [];
  const acquire = () => (active < 2 ? (active++, Promise.resolve()) : new Promise((r) => waiters.push(r)));
  const release = () => {
    const next = waiters.shift();
    if (next) next();
    else active--;
  };
  return {
    stats,
    add(text, onStart = null, mood = null) {
      const job = { buf: [], live: false };
      const se = mood ? moodProsody(env, mood) : env;   // v37：這一句的語速、音調（照她的心情）
      // 第一段語音真的送出去時通知（被打斷時用來知道講到哪一句）
      const out = (c) => {
        if (cancelled()) return;
        if (onStart) { onStart(); onStart = null; }
        return write(c);
      };
      job.done = acquire()
        .then(async () => {
          if (cancelled()) return;   // 被打斷了：後面的句子不用再合成
          let got = 0;
          const onChunk = (c) => { got++; return job.live ? out(c) : void job.buf.push(c); };
          if (budget) {
            const b = await budget;
            try {
              if (await azureSpeak(se, b, text, onChunk)) { stats.azure++; return; }
            } catch (e) {
              if (got) throw e;   // 已經念出一部分就不重來
              console.log("azure failed, using edge:", String(e.message || e).slice(0, 80));
            }
          }
          const pre = warm ? await warm : null;
          warm = null;
          if (pre) {
            try {
              const r = await edgeSpeak(se, pre, text, null, onChunk);
              stats.edge++;
              return r;
            } catch (e) {
              if (got) throw e;   // 已經念出一部分就不重來
              console.log("edge preopened conn failed, retry:", String(e.message || e).slice(0, 80));
            }
          }
          const r = await edgeTts(se, text, null, onChunk);
          stats.edge++;
          return r;
        })
        .catch((e) => console.log("tts failed:", String(e.message || e).slice(0, 80)))
        .finally(release);
      chain = chain.then(async () => {
        for (const c of job.buf) await out(c);     // 先送已經合成好的部分
        job.buf = [];
        job.live = true;                            // 之後收到的直接送
        await job.done;
      });
    },
    async finish() {
      if (warm) warm.then((c) => { try { c && c.ws.close(); } catch (e) {} });   // 沒用到的預開連線關掉
      warm = null;
      await chain;
      if (budget) await azureBudgetSave(env, await budget);
    },
  };
}

// Groq 串流回答：每湊滿一句（。！？或換行）就交給 onSentence；回傳完整回答
// 先用大模型（準），額度用完或出錯就自動改用小模型（快）
async function groqStream(env, heard, hist, onSentence, trace = {}) {
  const started = { v: false };   // 已經開始講了就不能換模型重講
  let last = null;
  for (const m of chatModels(env)) {
    if (groqCooling(m)) continue;
    try {
      trace.chat = `groq:${shortModel(m)}`;
      return await groqStreamWith(env, m, heard, hist, onSentence, started, trace);
    } catch (e) {
      last = e;
      noteErr(trace, shortModel(m), e);
      if (started.v) throw e;
      console.log("groq chat", m, "failed:", String(e.message || e).slice(0, 120));
    }
  }
  throw last || new Error("all groq chat models cooling");
}

// 一點一點收到的文字切成句子：一句完整了就交出去合成語音（第一句太長就在逗號先切）
function sentenceFeeder(onSentence, started) {
  let buf = "", n = 0;
  const flush = async (force) => {
    for (;;) {
      let idx = -1;
      const m = /[。！？!?；;\n]/.exec(buf);
      if (m) idx = m.index;
      else if (n === 0 && buf.length >= 14) {
        const c = buf.search(/[，,、：]/);
        if (c >= 6) idx = c;
      }
      if (idx < 0) break;
      const piece = buf.slice(0, idx + 1).trim();
      buf = buf.slice(idx + 1);
      if (piece) { n++; started.v = true; await onSentence(piece); }
    }
    if (force && buf.trim()) { n++; started.v = true; await onSentence(buf.trim()); buf = ""; }
  };
  return { push: (t) => { buf += t; return flush(false); }, end: () => flush(true) };
}

async function groqStreamWith(env, model, heard, hist, onSentence, started, trace) {
  const body = {
    model,
    stream: true,
    messages: [
      { role: "system", content: systemPrompt(env) },
      ...hist.flatMap((h) => [{ role: "user", content: h.u }, { role: "assistant", content: h.a }]),
      { role: "user", content: heard },
    ],
    max_completion_tokens: 600,
    temperature: 0.3,
  };
  if (model.startsWith("qwen/")) {
    body.reasoning_effort = "none";      // 不要先想，直接回答
    body.reasoning_format = "hidden";
  }
  if (model.startsWith("openai/gpt-oss")) {
    body.reasoning_effort = env.REASONING || "low";   // low：先想一下就開口，比 medium 快很多
    // Groq 內建的上網搜尋（只有 gpt-oss 系列支援）；設 WEB_SEARCH=0 可關掉
    if (env.WEB_SEARCH !== "0" && !env._story) {
      body.tools = [{ type: "browser_search" }];
      body.tool_choice = "auto";
    }
  }
  const res = await fetch("https://api.groq.com/openai/v1/chat/completions", {
    method: "POST",
    headers: { "content-type": "application/json", authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: JSON.stringify(body),
    signal: AbortSignal.timeout(15000),
  });
  if (res.status === 429) groqCoolDown(model, res);
  if (!res.ok) throw new Error(`${res.status} chat ${(await res.text()).slice(0, 160)}`);
  const reader = res.body.getReader();
  const dec = new TextDecoder();
  let pending = "", full = "";
  const feed = sentenceFeeder(onSentence, started);
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    pending += dec.decode(value, { stream: true });
    let nl;
    while ((nl = pending.indexOf("\n")) >= 0) {
      const line = pending.slice(0, nl).trim();
      pending = pending.slice(nl + 1);
      if (!line.startsWith("data:")) continue;
      const data = line.slice(5).trim();
      if (data === "[DONE]") continue;
      let c = "";
      try {
        const j = JSON.parse(data);
        c = j?.choices?.[0]?.delta?.content || "";
        const tok = j?.x_groq?.usage?.total_tokens || j?.usage?.total_tokens;
        if (tok && trace) trace.gtok = (trace.gtok || 0) + tok;
      } catch (e) {}
      if (c) { full += c; await feed.push(c); }
    }
  }
  await feed.end();
  if (!full.trim()) throw new Error("empty groq answer");
  console.log("model", model);
  return full.trim();
}

// Groq 每個模型各自有每天的免費次數。某個模型回 429（今天額度用完）就記住，
// 冷卻期間直接跳過，不要每題都先白問一次。冷卻時間照 Groq 給的 retry-after，沒給就 10 分鐘。
const GROQ_COOL = new Map();
function groqCooling(model) {
  const until = GROQ_COOL.get(model) || 0;
  return Date.now() < until;
}
function groqCoolDown(model, res) {
  const ra = parseFloat(res.headers.get("retry-after") || "");
  const sec = Math.min(6 * 3600, Math.max(30, Number.isFinite(ra) ? ra : 600));
  GROQ_COOL.set(model, Date.now() + sec * 1000);
  console.log("groq", model, "quota out, skip for", Math.round(sec), "s");
}
const shortModel = (m) => String(m).replace(/^.*\//, "");
const sttModels = (env) => [...new Set([env.GROQ_STT_MODEL || "whisper-large-v3-turbo", "whisper-large-v3"])];
// 三個模型的免費額度各算各的（每分鐘 8K 字詞、每天 20 萬字詞），一個用完換下一個。
// gpt-oss 會上網查，查一次就吃掉好幾千字詞，連問幾題就到每分鐘上限；Qwen 不上網，但很快、額度另外算。
const chatModels = (env) => [...new Set([env.GROQ_MODEL_MAIN || "openai/gpt-oss-120b", env.GROQ_MODEL || "openai/gpt-oss-20b",
  env.GROQ_MODEL_3 || "qwen/qwen3.8-27b"].filter((m) => m !== "off"))];
// Gemini 的備用：第一個太忙（503）或太慢，馬上換下一個，不在同一個模型上重試
const geminiModels = (env) => [...new Set([env.CHAT_MODEL || "gemini-flash-lite-latest", env.GEMINI_BACKUP || "gemini-flash-latest"].filter((m) => m !== "off"))];
// Groq 的聽寫和回答今天都用完了：改用 Gemini 一次「聽＋答」，省掉一趟來回（約少等一半）
// （聽寫用完就整個交給 Gemini：一次聽＋答比「Gemini 聽、再請別人答」少一趟）
const groqAllOut = (env) => sttModels(env).every(groqCooling);
const noteErr = (trace, what, e) => {
  const code = (String(e?.message || e).match(/^\d{3}/) || ["err"])[0];
  const w = what.replace("whisper-large-v3-turbo", "turbo").replace("whisper-large-v3", "v3").replace("gpt-oss-", "").replace("-latest", "").replace("qwen3.8-", "qwen");
  trace.err = (trace.err ? trace.err + "," : "") + `${w}:${code}`;
};

async function groqTranscribe(env, wavBytes, model, trace) {
  const fd = new FormData();
  fd.append("file", new Blob([wavBytes], { type: "audio/wav" }), "audio.wav");
  fd.append("model", model);
  fd.append("language", "zh");
  fd.append("prompt", "以下是台灣人用繁體中文說的話。" + (trace && trace.type ? "會夾雜英文，例如 Claude、GitHub、Podcast，句子有標點。" : "") + (trace && trace.names && trace.names.length ? `常聽的節目有${trace.names.join("、")}。` : ""));
  fd.append("response_format", "json");
  const res = await fetch("https://api.groq.com/openai/v1/audio/transcriptions", {
    method: "POST",
    headers: { authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: fd,
    signal: AbortSignal.timeout(trace && trace.type ? 15000 : budgetMs(trace, 6000)),
  });
  if (res.status === 429) groqCoolDown(model, res);
  if (!res.ok) throw new Error(`${res.status} stt ${(await res.text()).slice(0, 160)}`);
  const j = await res.json();
  return String(j.text || "").trim();
}

// 語音辨識：先用 Groq（快）。兩個 Whisper 模型各有每天的次數，一個用完換另一個；
// 都用完或出錯，才改請 Gemini 聽錄音、逐字寫下來（慢很多）
async function transcribe(env, wavBytes, trace = {}) {
  const t0 = Date.now();
  let last = null;
  for (const m of sttModels(env)) {
    if (groqCooling(m)) continue;
    try {
      const heard = await groqTranscribe(env, wavBytes, m, trace);
      trace.stt = `groq:${shortModel(m)} ${Date.now() - t0}ms`;
      return heard;
    } catch (e) {
      last = e;
      noteErr(trace, shortModel(m), e);
      console.log("groq stt", m, "failed:", String(e.message || e).slice(0, 120));
    }
  }
  {
    const e = last || new Error("all groq stt models cooling");
    console.log("groq stt unavailable, trying gemini:", String(e.message || e).slice(0, 120));
    try {
      const heard = await geminiTranscribe(env, wavBytes, trace);
      trace.stt = `gemini ${Date.now() - t0}ms`;
      console.log("gemini stt ok:", heard.slice(0, 60));
      return heard;
    } catch (e2) {
      console.log("gemini stt failed:", String(e2.message || e2).slice(0, 120));
      throw svcErr("語音辨識", e2);
    }
  }
}

async function geminiTranscribe(env, wavBytes, trace) {
  let last = null;
  const models = env.STT_GEMINI_MODEL ? [env.STT_GEMINI_MODEL] : geminiModels(env);
  for (const model of models) {
    try {
      return await geminiTranscribeWith(env, wavBytes, trace, model);
    } catch (e) {
      last = e;
      noteErr(trace, "gem-" + shortModel(model).replace("gemini-", ""), e);
      console.log("gemini stt", model, "failed:", String(e.message || e).slice(0, 100));
    }
  }
  throw last;
}

async function geminiTranscribeWith(env, wavBytes, trace, model) {
  const body = {
    contents: [{
      role: "user",
      parts: [
        { inlineData: { mimeType: "audio/wav", data: b64(wavBytes) } },
        { text: "把錄音裡的人說的話逐字寫成繁體中文（台灣用語）。只輸出聽到的話，不要回答、不要加說明或標點以外的符號。完全聽不到人說話就什麼都不輸出。" },
      ],
    }],
    generationConfig: { maxOutputTokens: 200, temperature: 0 },
  };
  const data = await gemini(env, model, body, 6000, trace);
  const parts = data?.candidates?.[0]?.content?.parts || [];
  return parts.map((p) => (p.thought ? "" : p.text || "")).join("").trim();
}

// Gemini 串流（只有直接連得到才行，Apps Script 不能串流）：邊產生邊交出文字。
// 第一段文字 firstMs 內沒來就放棄（換下一個模型），不要乾等。
async function geminiStreamDirect(env, model, body, onText, trace, firstMs = 6000) {
  const first = new AbortController();
  const timer = setTimeout(() => first.abort(new Error("timeout (gemini first words)")), budgetMs(trace, firstMs));
  try {
    const res = await fetch(`https://generativelanguage.googleapis.com/v1beta/models/${model}:streamGenerateContent?alt=sse`, {
      method: "POST",
      headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_API_KEY },
      body: JSON.stringify(body),
      signal: AbortSignal.any([first.signal, AbortSignal.timeout(budgetMs(trace, 20000))]),
    });
    if (!res.ok) throw new Error(`${res.status} ${(await res.text()).slice(0, 200)}`);
    const reader = res.body.getReader();
    const dec = new TextDecoder();
    let pending = "", got = false;
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      pending += dec.decode(value, { stream: true });
      let nl;
      while ((nl = pending.indexOf("\n")) >= 0) {
        const line = pending.slice(0, nl).trim();
        pending = pending.slice(nl + 1);
        if (!line.startsWith("data:")) continue;
        let t = "";
        try {
          t = (JSON.parse(line.slice(5))?.candidates?.[0]?.content?.parts || []).map((p) => (p.thought ? "" : p.text || "")).join("");
        } catch (e) {}
        if (!t) continue;
        if (!got) { got = true; clearTimeout(timer); }
        await onText(t);
      }
    }
    if (!got) throw new Error("empty gemini answer");
  } finally {
    clearTimeout(timer);
  }
}

// 請 Gemini 回答：能直接連就串流（第一句一好就先念），不行才走 Apps Script 一次拿整段。
// 一個模型太忙（503）、逾時或額度用完，還沒開口就馬上換下一個模型。
// makeSink() 每次嘗試給一個新的 { push(文字), end() }
async function geminiRun(env, body, makeSink, trace, started) {
  let last = null;
  for (const model of geminiModels(env)) {
    const sink = makeSink();
    try {
      let streamed = false;
      if (!env.GAS_URL || (GEMINI_DIRECT_OK !== false && env.GEMINI_DIRECT !== "0")) {
        try {
          trace.gem = `stream:${shortModel(model)}`;
          await geminiStreamDirect(env, model, body, (t) => sink.push(t), trace);
          GEMINI_DIRECT_OK = true;
          streamed = true;
        } catch (e) {
          const m = String(e.message || e);
          if (started.v || m === CANCELLED || !env.GAS_URL || !/location|FAILED_PRECONDITION|^403/i.test(m)) throw e;
          GEMINI_DIRECT_OK = false;
          console.log("gemini direct blocked here, using Apps Script:", m.slice(0, 100));
        }
      }
      if (!streamed) {
        trace.gem = `gas:${shortModel(model)}`;
        const data = await gemini(env, model, body, 8000, trace);
        const t = (data?.candidates?.[0]?.content?.parts || []).map((p) => (p.thought ? "" : p.text || "")).join("");
        if (!t.trim()) throw new Error("empty gemini answer");
        await sink.push(t);
      }
      await sink.end();
      trace.gm = (trace.gm || 0) + 1;
      return;
    } catch (e) {
      last = e;
      const m = String(e.message || e);
      if (started.v || m === CANCELLED) throw e;
      noteErr(trace, "gem-" + shortModel(model).replace("gemini-", ""), e);
      console.log("gemini", model, "failed:", m.slice(0, 120));
    }
  }
  throw last || new Error("no gemini model");
}

const answerBody = (heard, hist, env) => ({
  systemInstruction: { parts: [{ text: systemPrompt(env) }] },
  contents: [
    ...hist.flatMap((h) => [{ role: "user", parts: [{ text: h.u }] }, { role: "model", parts: [{ text: h.a }] }]),
    { role: "user", parts: [{ text: heard }] },
  ],
  generationConfig: { maxOutputTokens: 400, temperature: 0.7 },
});

const listenAnswerBody = (wavBytes, hist, env) => ({
  systemInstruction: { parts: [{ text: systemPrompt(env) }] },
  contents: [
    ...hist.flatMap((h) => [{ role: "user", parts: [{ text: h.u }] }, { role: "model", parts: [{ text: h.a }] }]),
    {
      role: "user",
      parts: [
        { inlineData: { mimeType: "audio/wav", data: b64(wavBytes) } },
        { text: "第一行寫「問：」加上錄音裡的人說的話（逐字、繁體中文），這一行不要加心情標籤。第二行開始寫「答：」，心情標籤放在「答：」後面，再接你對這句話的回答。完全聽不到人說話就只寫「問：」。" },
      ],
    },
  ],
  generationConfig: { maxOutputTokens: 500, temperature: 0.5 },
});

// Gemini 一次聽錄音＋回答（Groq 今天額度都用完時用）。回傳 { heard, answer }
async function geminiListenAnswer(env, wavBytes, hist = [], trace) {
  const model = env.CHAT_MODEL || "gemini-flash-lite-latest";
  const body = {
    systemInstruction: { parts: [{ text: systemPrompt(env) }] },
    contents: [
      ...hist.flatMap((h) => [{ role: "user", parts: [{ text: h.u }] }, { role: "model", parts: [{ text: h.a }] }]),
      {
        role: "user",
        parts: [
          { inlineData: { mimeType: "audio/wav", data: b64(wavBytes) } },
          { text: "第一行寫「問：」加上錄音裡的人說的話（逐字、繁體中文），這一行不要加心情標籤。第二行開始寫「答：」，心情標籤放在「答：」後面，再接你對這句話的回答。完全聽不到人說話就只寫「問：」。" },
        ],
      },
    ],
    generationConfig: { maxOutputTokens: 400, temperature: 0.5 },
  };
  const data = await retry(() => gemini(env, model, body, 10000, trace));
  const t = (data?.candidates?.[0]?.content?.parts || []).map((p) => p.text || "").join("").trim();
  const m = /問[:：]\s*([^\n]*)\n?([\s\S]*)/.exec(t);
  if (!m) return { heard: "", answer: "" };
  const heard = m[1].trim();
  const answer = m[2].replace(/^\s*答[:：]\s*/, "").trim();
  return { heard, answer };
}

async function groqChat(env, heard, hist = []) {
  const model = env.GROQ_MODEL || "openai/gpt-oss-20b";
  const body = {
    model,
    messages: [
      { role: "system", content: systemPrompt(env) },
      ...hist.flatMap((h) => [{ role: "user", content: h.u }, { role: "assistant", content: h.a }]),
      { role: "user", content: heard },
    ],
    max_completion_tokens: 600,
    temperature: 0.3,
  };
  if (model.startsWith("qwen/")) {
    body.reasoning_effort = "none";      // 不要先想，直接回答
    body.reasoning_format = "hidden";
  }
  if (model.startsWith("openai/gpt-oss")) {
    body.reasoning_effort = env.REASONING || "low";   // low：先想一下就開口，比 medium 快很多
    // Groq 內建的上網搜尋（只有 gpt-oss 系列支援）；設 WEB_SEARCH=0 可關掉
    if (env.WEB_SEARCH !== "0" && !env._story) {
      body.tools = [{ type: "browser_search" }];
      body.tool_choice = "auto";
    }
  }
  const res = await fetch("https://api.groq.com/openai/v1/chat/completions", {
    method: "POST",
    headers: { "content-type": "application/json", authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: JSON.stringify(body),
    signal: AbortSignal.timeout(12000),
  });
  if (!res.ok) throw new Error(`${res.status} chat ${(await res.text()).slice(0, 160)}`);
  const j = await res.json();
  const t = String(j?.choices?.[0]?.message?.content || "").trim();
  if (!t) throw new Error("empty groq answer");
  return t;
}

async function geminiText(env, heard, hist = [], trace) {
  const model = env.CHAT_MODEL || "gemini-flash-lite-latest";
  const body = {
    systemInstruction: { parts: [{ text: systemPrompt(env) }] },
    contents: [
      ...hist.flatMap((h) => [{ role: "user", parts: [{ text: h.u }] }, { role: "model", parts: [{ text: h.a }] }]),
      { role: "user", parts: [{ text: heard }] },
    ],
    generationConfig: { maxOutputTokens: 300, temperature: 0.7 },
  };
  const data = await retry(() => gemini(env, model, body, 7000, trace));
  const parts = data?.candidates?.[0]?.content?.parts || [];
  const t = parts.map((p) => p.text || "").join("").trim();
  if (!t) throw new Error("empty gemini answer");
  return t;
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

// ---- 微軟 Edge 線上語音（免費、非官方介面，微軟改規則時可能失效）----
// 協定與 Sec-MS-GEC 金鑰演算法參考 github.com/rany2/edge-tts（drm.py / communicate.py）。

const EDGE_TOKEN = "6A5AA1D4EAFF4E9FB37E23D68491D6F4";
const EDGE_VERSION = "143.0.3650.75";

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
  const data = new TextEncoder().encode(ticks.toString() + EDGE_TOKEN);
  const dg = sha(data);
  const [c0, c1] = cs64(data, dg);
  const cb = new Uint8Array(8); const cv = new DataView(cb.buffer);
  cv.setUint32(0, c0, true); cv.setUint32(4, c1, true);
  return hex(cb) + "-" + hex(dg);
}



// ---- 微軟 Azure 官方語音（有設金鑰才用）＋防扣款上限 ----
function azureEnabled(env) {
  return !!(env.AZURE_SPEECH_KEY && env.AZURE_SPEECH_REGION && env.MEM);   // 沒有 KV 就沒辦法記字數，乾脆不用
}

// Azure 計費：中日韓文字一個算 2 個字
function azureChars(text) {
  let n = 0;
  for (const ch of text) n += ch.codePointAt(0) >= 0x2e80 ? 2 : 1;
  return n;
}

function azureMonthKey() {
  return "azure:chars:" + new Date(Date.now() + 8 * 3600 * 1000).toISOString().slice(0, 7);   // 台灣時間的年-月
}

// 這個月用了多少字：記在記憶體裡，最多 10 分鐘才寫回 KV 一次（連線關掉、額度用完時馬上寫）。
// 以前每題都寫，燒機一天就用掉 KV 免費寫入額度（每天 1000 次）的一半。
// 程式被雲端回收時最多少記 10 分鐘的字數；上限 45 萬字比免費 50 萬字留了 5 萬字的空間。
let BUDGET = null;   // { b, loadedAt, savedAt }
const BUDGET_SAVE_MS = 10 * 60 * 1000;

async function azureBudgetLoad(env) {
  const key = azureMonthKey();
  if (BUDGET && BUDGET.b.key === key && Date.now() - BUDGET.loadedAt < 3600 * 1000) return BUDGET.b;
  if (BUDGET && BUDGET.b.dirty) await azureBudgetSave(env, BUDGET.b, true);   // 換月或太久沒讀：先把還沒寫的存起來
  const b = { key, used: 0, off: false, dirty: false };
  let ok = true;
  try {
    const v = await env.MEM.get(b.key, "json");
    if (v) { b.used = v.used || 0; b.off = !!v.off; }
  } catch (e) {
    console.log("azure budget read failed:", String(e.message || e).slice(0, 80));
    b.off = true;   // 讀不到用量就不用 Azure，免得超過
    ok = false;
  }
  if (ok) BUDGET = { b, loadedAt: Date.now(), savedAt: Date.now() };   // 讀失敗不記住，下一題再讀一次
  return b;
}

async function azureBudgetSave(env, b, force = false) {
  if (!b || !b.dirty) return;
  const mine = BUDGET && BUDGET.b === b;
  if (mine && !force && !b.off && Date.now() - BUDGET.savedAt < BUDGET_SAVE_MS) return;
  try {
    b.dirty = false;
    if (mine) BUDGET.savedAt = Date.now();
    await env.MEM.put(b.key, JSON.stringify({ used: b.used, off: b.off }), { expirationTtl: 40 * 86400 });
    console.log("azure month", b.key, "used", b.used, b.off ? "(off)" : "");
  } catch (e) {
    b.dirty = true;
    console.log("azure budget save failed:", String(e.message || e).slice(0, 80));
  }
}

// 用 Azure 念一句，邊收邊交出 MP3。回傳 true = 念好了；false = 這個月額度到了，請改用 Edge
const AZURE_PIECE = 1024;
async function azureSpeak(env, b, text, onChunk) {
  const cap = parseInt(env.AZURE_MONTH_CAP || "450000", 10);
  const cost = azureChars(text);
  if (b.off || b.used + cost > cap) {
    if (!b.off) { b.off = true; b.dirty = true; console.log("azure monthly cap reached:", b.used); }
    return false;
  }
  const voice = env.TTS_VOICE || "zh-TW-HsiaoChenNeural";
  const safe = text.replace(/[<>&]/g, " ");
  const ssml = "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='zh-TW'>" +
    `<voice name='${voice}'><prosody pitch='${env.TTS_PITCH || "+25Hz"}' rate='${env.TTS_RATE || "+10%"}'>${safe}</prosody></voice></speak>`;
  const region = String(env.AZURE_SPEECH_REGION).toLowerCase().replace(/[^a-z0-9]/g, "");
  const res = await fetch(`https://${region}.tts.speech.microsoft.com/cognitiveservices/v1`, {
    method: "POST",
    headers: {
      "Ocp-Apim-Subscription-Key": env.AZURE_SPEECH_KEY,
      "Content-Type": "application/ssml+xml",
      "X-Microsoft-OutputFormat": "audio-24khz-48kbitrate-mono-mp3",
      "User-Agent": "passport-relay",
    },
    body: ssml,
    signal: AbortSignal.timeout(8000),
  });
  if (!res.ok) {
    // 403：免費額度用完或訂閱有問題 → 這個月都不用 Azure；401 金鑰錯、429 太頻繁、其他錯誤 → 這句改用 Edge
    if (res.status === 403) { b.off = true; b.dirty = true; }
    throw new Error(`azure ${res.status}`);
  }
  b.used += cost;   // 微軟收下了才算
  b.dirty = true;
  const reader = res.body.getReader();
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    // 切成小段再送：一次送一大塊，Cloudflare 會包成 16KB 的加密封包，工牌（沒有 PSRAM）要一次配 16KB 才解得開
    for (let i = 0; value && i < value.length; i += AZURE_PIECE) {
      const piece = value.subarray(i, i + AZURE_PIECE);
      total += piece.length;
      await onChunk(piece);
    }
  }
  if (!total) throw new Error("azure no audio");
  return true;
}

function edgeVoiceName(v) {
  // "zh-TW-HsiaoChenNeural" → "Microsoft Server Speech Text to Speech Voice (zh-TW, HsiaoChenNeural)"
  const m = /^([a-z]{2,3}-[A-Z]{2,4})-(.+)$/.exec(v);
  return m ? `Microsoft Server Speech Text to Speech Voice (${m[1]}, ${m[2]})` : v;
}

// onChunk 有給：每收到一段 MP3 就交出去，回傳總長度；沒給：回傳整段 MP3
async function edgeTts(env, text, voiceOverride, onChunk) {
  return edgeSpeak(env, await edgeOpen(), text, voiceOverride, onChunk);
}

// 先把連到微軟語音的連線開好（約 0.2～0.4 秒），等第一句文字出來就直接送去念
async function edgeOpen() {
  const id = crypto.randomUUID().replace(/-/g, "");
  const url = "https://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1" +
    `?TrustedClientToken=${EDGE_TOKEN}&ConnectionId=${id}&Sec-MS-GEC=${secMsGec()}&Sec-MS-GEC-Version=2-${EDGE_VERSION}`;
  const major = EDGE_VERSION.split(".")[0];
  const res = await fetch(url, {
    headers: {
      Upgrade: "websocket",
      Origin: "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold",
      "User-Agent": `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/${major}.0.0.0 Safari/537.36 Edg/${major}.0.0.0`,
      Pragma: "no-cache",
      "Cache-Control": "no-cache",
      Cookie: `muid=${id.toUpperCase()};`,
    },
  });
  const ws = res.webSocket;
  if (!ws) throw new Error(`edge ${res.status}`);
  ws.accept();
  return { ws, id };
}

async function edgeSpeak(env, conn, text, voiceOverride, onChunk) {
  const voice = edgeVoiceName(voiceOverride || env.TTS_VOICE || "zh-TW-HsiaoChenNeural");
  const { ws, id } = conn;

  // 每個音訊封包：前 2 bytes 是標頭長度，後面才是 MP3。封包可能是 ArrayBuffer 或 Blob，
  // 用 chain 依序處理，順序不會亂。
  const chunks = [];
  let total = 0;
  let chain = Promise.resolve();
  const done = new Promise((ok, bad) => {
    const timer = setTimeout(() => { try { ws.close(); } catch (e) {} bad(new Error("edge timeout")); }, 8000);
    ws.addEventListener("message", (m) => {
      if (typeof m.data === "string") {
        if (m.data.includes("Path:turn.end")) { clearTimeout(timer); try { ws.close(); } catch (e) {} ok(); }
        return;
      }
      const data = m.data;
      chain = chain.then(async () => {
        const b = new Uint8Array(data instanceof ArrayBuffer ? data : await data.arrayBuffer());
        const hl = (b[0] << 8) | b[1];
        if (b.length <= 2 + hl) return;
        const mp3 = b.subarray(2 + hl);
        total += mp3.length;
        if (onChunk) await onChunk(mp3);
        else chunks.push(mp3);
      });
    });
    ws.addEventListener("close", () => { clearTimeout(timer); ok(); });
  });

  const ts = new Date().toString();
  ws.send(`X-Timestamp:${ts}\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n` +
    '{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false","wordBoundaryEnabled":"false"},' +
    '"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}}\r\n');
  const safe = text.replace(/[<>&]/g, " ");
  const rate = env.TTS_RATE || "+10%";
  const pitch = env.TTS_PITCH || "+25Hz";
  ws.send(`X-RequestId:${id}\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:${ts}Z\r\nPath:ssml\r\n\r\n` +
    "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'>" +
    `<voice name='${voice}'><prosody pitch='${pitch}' rate='${rate}' volume='+0%'>${safe}</prosody></voice></speak>`);
  await done;

  await chain;
  if (!total) throw new Error("edge no audio");
  if (onChunk) return total;
  const out = new Uint8Array(total);
  let o = 0;
  for (const c of chunks) { out.set(c, o); o += c.length; }
  return out;
}
