// Google Apps Script：把 Gemini API 呼叫轉送到 Google 自家主機執行。
// 部署方式：script.google.com 新專案貼上本檔 → 部署 → 網頁應用程式，
// 執行身分「我」、存取權「所有人」。SECRET 改成自己的亂碼，並填到 Worker 的 GAS_SECRET。
const SECRET = "CHANGE_ME";
function doPost(e) {
  const req = JSON.parse(e.postData.contents);
  if (req.secret !== SECRET) {
    return out({ status: 401, body: "unauthorized" });
  }
  const url = "https://generativelanguage.googleapis.com/v1beta/models/" + req.model + ":generateContent";
  const r = UrlFetchApp.fetch(url, {
    method: "post",
    contentType: "application/json",
    headers: { "x-goog-api-key": req.key },
    payload: JSON.stringify(req.body),
    muteHttpExceptions: true,
  });
  return out({ status: r.getResponseCode(), body: r.getContentText() });
}
function doGet() {
  return out({ status: 200, body: "gemini-proxy OK" });
}
function out(obj) {
  return ContentService.createTextOutput(JSON.stringify(obj)).setMimeType(ContentService.MimeType.JSON);
}
