# pc_link.ps1 —— 工牌的電腦小程式（v45）：對工牌講話，字打進這台電腦的輸入框；Claude Code 在等你或做完了，叫工牌通知你。
#   -Install     複製到自己的資料夾、開機自動執行、加上 Claude Code 的通知，然後打開網頁按「連接這台電腦」
#   -Uninstall   全部移除，Claude Code 的設定只拿掉自己加的那幾行
#   -SelfTest    開一個小視窗測試打字
#   -Status      看有沒有在執行、有沒有連上
# 不會幫你按「同意」，也不會讀對話內容：只送資料夾名稱和你那次說的第一句話（最多 40 字）。
param([switch]$Install, [switch]$Uninstall, [switch]$SelfTest, [switch]$Status, [switch]$NoType, [string]$Server = "https://passport-relay.scoxxtt.workers.dev")
$ErrorActionPreference = "Stop"
Remove-TypeData -TypeName System.Array -ErrorAction SilentlyContinue   # Windows PowerShell 5.1 會把陣列存成奇怪的格式，先關掉
$Home1 = if ($env:PCLINK_HOME) { $env:PCLINK_HOME } else { Join-Path $env:LOCALAPPDATA "PassportLink" }
$Events = Join-Path $Home1 "events"; $Conf = Join-Path $Home1 "config.json"; $StatusFile = Join-Path $Home1 "status.txt"; $LogFile = Join-Path $Home1 "log.txt"
$Utf8 = New-Object Text.UTF8Encoding($false)
$PcName = if ($env:COMPUTERNAME) { $env:COMPUTERNAME } else { "test-pc" }
$Lnk = if ($env:APPDATA) { Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\Startup\PassportLink.lnk" } else { "" }
$ClaudeSettings = if ($env:PCLINK_SETTINGS) { $env:PCLINK_SETTINGS } else { Join-Path $HOME ".claude/settings.json" }

function Log([string]$m) {
    try {
        if ((Test-Path $LogFile) -and (Get-Item $LogFile).Length -gt 200KB) { Remove-Item $LogFile }
        [IO.File]::AppendAllText($LogFile, "$(Get-Date -Format 'MM-dd HH:mm:ss') $m`r`n", $Utf8)
    } catch { }
}
function Get-Secret {   # 這台電腦自己的鑰匙，用 Windows 帳號加密存放
    if (Test-Path $Conf) {
        $c = [IO.File]::ReadAllText($Conf, $Utf8) | ConvertFrom-Json
        $ss = ConvertTo-SecureString $c.secret
        return [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($ss))
    }
    $b = New-Object byte[] 32
    $rng = [Security.Cryptography.RandomNumberGenerator]::Create(); $rng.GetBytes($b); $rng.Dispose()
    $s = ($b | ForEach-Object { $_.ToString("x2") }) -join ""
    $enc = ConvertTo-SecureString $s -AsPlainText -Force | ConvertFrom-SecureString
    [IO.File]::WriteAllText($Conf, (@{ secret = $enc } | ConvertTo-Json), $Utf8)
    return $s
}
function Get-Hash([string]$s) {
    $h = [Security.Cryptography.SHA256]::Create()
    return (($h.ComputeHash($Utf8.GetBytes($s)) | ForEach-Object { $_.ToString("x2") }) -join "")
}
function Get-LinkUrl { "$Server/web/pc#h=$(Get-Hash (Get-Secret))&n=$([Uri]::EscapeDataString($PcName))" }

# ---- Claude Code 的通知設定：只加、只拿掉自己的，其他原封不動 ----
$HookEvents = @("Notification", "Stop", "UserPromptSubmit")
function Remove-OurHooks($cfg) {
    if (-not $cfg.PSObject.Properties["hooks"]) { return }
    foreach ($ev in @($cfg.hooks.PSObject.Properties.Name)) {
        $keep = @($cfg.hooks.$ev | Where-Object { -not ($_.hooks | Where-Object { "$($_.command)" -like "*pc_hook.ps1*" }) })
        if ($keep.Count) { $cfg.hooks.$ev = $keep } else { $cfg.hooks.PSObject.Properties.Remove($ev) }
    }
    if (-not @($cfg.hooks.PSObject.Properties).Count) { $cfg.PSObject.Properties.Remove("hooks") }
}
function Set-Hooks([bool]$on) {
    $cfg = New-Object PSObject
    if (Test-Path $ClaudeSettings) {
        $raw = [IO.File]::ReadAllText($ClaudeSettings, $Utf8)
        if ($raw.Trim()) { $cfg = $raw | ConvertFrom-Json }   # 看不懂就停在這裡，不覆蓋
        Copy-Item $ClaudeSettings "$ClaudeSettings.pclink-backup" -Force
    } elseif (-not $on) { return }
    Remove-OurHooks $cfg
    if ($on) {
        $cmd = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$((Join-Path $Home1 'pc_hook.ps1') -replace '\\','/')`""
        if (-not $cfg.PSObject.Properties["hooks"]) { $cfg | Add-Member hooks (New-Object PSObject) }
        foreach ($ev in $HookEvents) {
            $mine = [pscustomobject]@{ hooks = @([pscustomobject]@{ type = "command"; command = $cmd; timeout = 10 }) }
            $all = @(if ($cfg.hooks.PSObject.Properties[$ev]) { $cfg.hooks.$ev }) + @($mine)
            $cfg.hooks | Add-Member $ev $all -Force
        }
    }
    New-Item -ItemType Directory -Force (Split-Path $ClaudeSettings) | Out-Null
    [IO.File]::WriteAllText($ClaudeSettings, ($cfg | ConvertTo-Json -Depth 50), $Utf8)
}
function Stop-Running {
    Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" | Where-Object { $_.CommandLine -like "*PassportLink*pc_link.ps1*" -and $_.ProcessId -ne $PID } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
}

if ($Install) {
    New-Item -ItemType Directory -Force $Events | Out-Null
    if (-not $env:PCLINK_HOME) { Stop-Running }
    foreach ($f in "pc_link.ps1", "pc_hook.ps1") { Copy-Item (Join-Path $PSScriptRoot $f) $Home1 -Force }
    Set-Hooks $true
    if ($Lnk -and -not $env:PCLINK_HOME) {
        $sh = New-Object -ComObject WScript.Shell
        $l = $sh.CreateShortcut($Lnk)
        $l.TargetPath = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
        $l.Arguments = "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$(Join-Path $Home1 'pc_link.ps1')`""
        $l.WindowStyle = 7; $l.Save()
        Start-Process $Lnk
        Start-Process (Get-LinkUrl)
    }
    Write-Output "OK installed. Claude settings backup: $ClaudeSettings.pclink-backup"
    exit 0
}
if ($Uninstall) {
    if (-not $env:PCLINK_HOME) { Stop-Running }
    Set-Hooks $false
    if ($Lnk -and (Test-Path $Lnk)) { Remove-Item $Lnk }
    if (Test-Path $Home1) { Remove-Item $Home1 -Recurse -Force }
    Write-Output "OK removed."
    exit 0
}
if ($Status) {
    if (Test-Path $StatusFile) { [IO.File]::ReadAllText($StatusFile, $Utf8) } else { "not running" }
    exit 0
}

# ---- 打字 ----
if (-not $NoType) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
    Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Threading;
public static class PLink {
  [StructLayout(LayoutKind.Sequential)] struct KI { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Sequential)] struct MI { public int dx, dy; public uint data, flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Explicit)] struct U { [FieldOffset(0)] public MI mi; [FieldOffset(0)] public KI ki; }
  [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public U u; }
  [StructLayout(LayoutKind.Sequential)] struct LII { public uint size, time; }
  [StructLayout(LayoutKind.Sequential)] struct RECT { public int l, t, r, b; }
  [StructLayout(LayoutKind.Sequential)] struct GTI { public int size, flags; public IntPtr active, focus, capture, menu, move, caret; public RECT rc; }
  [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint n, INPUT[] p, int size);
  [DllImport("user32.dll")] static extern bool GetLastInputInfo(ref LII p);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint tid, ref GTI g);
  [DllImport("user32.dll")] static extern short GetAsyncKeyState(int vk);
  [DllImport("imm32.dll")] static extern IntPtr ImmGetDefaultIMEWnd(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint fl, uint ms, out IntPtr r);
  static long Ime(IntPtr w, int cmd, int val) { IntPtr r; return SendMessageTimeout(w, 0x283, (IntPtr)cmd, (IntPtr)val, 2, 500, out r) == IntPtr.Zero ? 0 : r.ToInt64(); }
  // 注音這類輸入法開著時，會扣住全形標點、吃掉 Enter：打字前先關，打完用 ImeBack 還原。回傳 0 表示本來就沒開
  public static IntPtr ImeOff() {
    GTI g = new GTI(); g.size = Marshal.SizeOf(typeof(GTI));
    IntPtr h = GetGUIThreadInfo(0, ref g) && g.focus != IntPtr.Zero ? g.focus : GetForegroundWindow();
    IntPtr w = ImmGetDefaultIMEWnd(h);
    if (w == IntPtr.Zero || Ime(w, 5, 0) == 0) return IntPtr.Zero;
    Ime(w, 6, 0); return w;
  }
  public static void ImeBack(IntPtr w) { if (w != IntPtr.Zero) Ime(w, 6, 1); }
  static INPUT K(ushort vk, ushort scan, uint fl) { INPUT i = new INPUT(); i.type = 1; i.u.ki.vk = vk; i.u.ki.scan = scan; i.u.ki.flags = fl; return i; }
  public static bool ModDown() { foreach (int k in new int[] { 0x10, 0x11, 0x12, 0x5B, 0x5C }) if ((GetAsyncKeyState(k) & 0x8000) != 0) return true; return false; }
  public static bool Type(string s) {
    foreach (char c in s) {
      if (SendInput(2, new INPUT[] { K(0, c, 4), K(0, c, 6) }, Marshal.SizeOf(typeof(INPUT))) != 2) return false;
      Thread.Sleep(3);
    }
    return true;
  }
  public static bool Enter() { return SendInput(2, new INPUT[] { K(13, 28, 0), K(13, 28, 2) }, Marshal.SizeOf(typeof(INPUT))) == 2; }
  public static long IdleMs() { LII l = new LII(); l.size = 8; if (!GetLastInputInfo(ref l)) return 0; return (long)unchecked((uint)Environment.TickCount - l.time); }
  public static uint Pid(IntPtr h) { uint p; GetWindowThreadProcessId(h, out p); return p; }
  public static bool HasCaret(IntPtr h) { uint p; uint t = GetWindowThreadProcessId(h, out p); GTI g = new GTI(); g.size = Marshal.SizeOf(typeof(GTI)); return GetGUIThreadInfo(t, ref g) && g.caret != IntPtr.Zero; }
}
'@
}
function Get-Fg {   # 現在在最前面的視窗、游標在哪個輸入框
    $h = [PLink]::GetForegroundWindow()
    $app = try { (Get-Process -Id ([PLink]::Pid($h))).ProcessName } catch { "" }
    $r = @{ h = $h; app = $app; edit = $false; pw = $false; id = "" }
    for ($i = 0; $i -lt 2; $i++) {   # 瀏覽器類的程式，第一次問才會準備好，所以問兩次
        try {
            $e = [Windows.Automation.AutomationElement]::FocusedElement
            $c = $e.Current
            $r.pw = $c.IsPassword; $r.id = ($e.GetRuntimeId() -join ".")
            $vp = $null; $ro = $false
            if ($e.TryGetCurrentPattern([Windows.Automation.ValuePattern]::Pattern, [ref]$vp)) { $ro = $vp.Current.IsReadOnly }
            $t = $c.ControlType.ProgrammaticName
            $r.edit = $c.IsEnabled -and -not $ro -and ($t -eq "ControlType.Edit" -or ($t -eq "ControlType.ComboBox" -and $vp) -or ($t -eq "ControlType.Document" -and [PLink]::HasCaret($h)) -or ($t -eq "ControlType.Document" -and $vp))
        } catch { Log "focus: $($_.Exception.Message)" }
        if ($r.edit) { break }
        if ($i -eq 0) { Start-Sleep -Milliseconds 250 }
    }
    if (-not $r.edit -and [PLink]::HasCaret($h)) { $r.edit = $true }
    return $r
}
$script:last = $null; $script:asks = @{}
function Send-Keys([scriptblock]$do) {   # 先關輸入法再送；等對方收完才還原，太早還原又會被攔
    $ime = [PLink]::ImeOff()
    try { $ok = & $do; if ($ime -ne [IntPtr]::Zero) { Start-Sleep -Milliseconds 300 }; return $ok } finally { [PLink]::ImeBack($ime) }
}
function Test-Claude { if ($NoType) { return $env:PCLINK_APP -like "claude*" }; return (Get-Fg).app -like "claude*" }
function Do-Say([string]$s, [bool]$auto) {   # 打進去；開了「講完直接送出」而且是 Claude 的視窗，就順便送出
    $r = Do-Type $s
    if (-not $r.ok -or -not $auto -or -not (Test-Claude)) { return $r }
    if (-not $NoType) { Start-Sleep -Milliseconds 250 }
    $e = Do-Enter
    if ($e.ok) { return @{ ok = $true; sent = $true } }
    return @{ ok = $true; why = $e.why }
}
function Do-Type([string]$s) {
    if ($NoType) { $script:last = @{ t = Get-Date }; return @{ ok = $true } }
    $f = Get-Fg
    if ($f.pw) { return @{ ok = $false; why = "這是密碼欄，我不打" } }
    if (-not $f.edit) { return @{ ok = $false; why = "先在電腦點一下輸入框" } }
    if ([PLink]::ModDown()) { return @{ ok = $false; why = "鍵盤有鍵按著，再說一次" } }
    if (-not (Send-Keys { [PLink]::Type($s) })) { return @{ ok = $false; why = "這個視窗不讓我打字" } }
    $script:last = @{ h = $f.h; id = $f.id; t = Get-Date }
    return @{ ok = $true }
}
function Test-Answered($a) {   # 那次同意處理完了沒：看對話紀錄，要求同意之後有新的結果，而且沒有還在等的動作。看不出來就當作還在等
    try {
        if (-not $a.tp -or -not (Test-Path -LiteralPath $a.tp)) { return $false }
        $fs = New-Object IO.FileStream($a.tp, [IO.FileMode]::Open, [IO.FileAccess]::Read, ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
        try {
            $cut = $fs.Length -gt 4MB
            if ($cut) { [void]$fs.Seek(-4MB, [IO.SeekOrigin]::End) }
            $lines = (New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)).ReadToEnd() -split "`n"
        } finally { $fs.Dispose() }
        if ($cut) { $lines = $lines | Select-Object -Skip 1 }
        $open = @{}; $new = $false
        foreach ($l in $lines) {
            if ($l -notmatch '"tool_use"|"tool_result"') { continue }
            $o = $l | ConvertFrom-Json
            foreach ($c in @($o.message.content)) {
                if ($c.type -eq "tool_use") { $open["$($c.id)"] = 1 }
                elseif ($c.type -eq "tool_result") {
                    $open.Remove("$($c.tool_use_id)")
                    if (([datetime]$o.timestamp).ToUniversalTime() -gt $a.t.ToUniversalTime()) { $new = $true }
                }
            }
        }
        return ($new -and $open.Count -eq 0)
    } catch { return $false }
}
function Do-Enter {   # 只送出剛剛打進去的那段：換了視窗、換了輸入框、或 Claude 在等同意，都不按
    if (-not $script:last -or ((Get-Date) - $script:last.t).TotalMinutes -gt 5) { return @{ ok = $false; why = "還沒有輸入東西" } }
    foreach ($k in @($script:asks.Keys)) { if (Test-Answered $script:asks[$k]) { $script:asks.Remove($k) } }
    if ($script:asks.Count) { return @{ ok = $false; why = "Claude 在等你同意，回電腦按" } }
    if (-not $NoType) {
        $f = Get-Fg
        if ($f.h -ne $script:last.h -or $f.id -ne $script:last.id -or -not $f.edit) { return @{ ok = $false; why = "輸入框換了，回電腦按" } }
        if ([PLink]::ModDown()) { return @{ ok = $false; why = "鍵盤有鍵按著，再按一次" } }
        if (-not (Send-Keys { [PLink]::Enter() })) { return @{ ok = $false; why = "這個視窗不讓我按" } }
    }
    $script:last = $null
    return @{ ok = $true }
}
if ($SelfTest) {
    $form = New-Object Windows.Forms.Form; $form.Text = "工牌打字測試"; $form.TopMost = $true; $form.Width = 420; $form.Height = 160
    $box = New-Object Windows.Forms.TextBox; $box.Dock = "Fill"; $form.Controls.Add($box)
    $btn = New-Object Windows.Forms.Button; $btn.Dock = "Bottom"; $btn.Text = "按鈕"; $form.Controls.Add($btn)
    $script:hit = $false; $box.Add_KeyDown({ if ($_.KeyCode -eq "Return") { $script:hit = $true } })
    $wait = { param($ms) $e = (Get-Date).AddMilliseconds($ms); while ((Get-Date) -lt $e) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 10 } }
    $form.Show(); $form.Activate(); [void]$box.Focus(); & $wait 800
    $want = "測試一下，Claude 你好。123"
    if ([PLink]::GetForegroundWindow() -ne $form.Handle) { "FAIL window not in front (click it and run again)"; $form.Close(); exit 1 }
    $ime = [PLink]::ImeOff(); [void][PLink]::Type($want); & $wait 500
    $ok1 = $box.Text -eq $want; [void][PLink]::Enter(); & $wait 300; [PLink]::ImeBack($ime)
    "type: $(if ($ok1) { 'OK' } else { 'FAIL got=' + $box.Text })"; "enter: $(if ($script:hit) { 'OK' } else { 'FAIL' })"
    $form.Close(); exit $(if ($ok1 -and $script:hit) { 0 } else { 1 })
}

# ---- 常駐 ----
New-Item -ItemType Directory -Force $Events | Out-Null
$mtx = New-Object Threading.Mutex($false, "PassportLink-$([Environment]::UserName)")
if (-not $NoType -and -not $mtx.WaitOne(0)) { exit 0 }   # 已經在跑了
$tray = $null; $script:quit = $false
if (-not $NoType) {
    $tray = New-Object Windows.Forms.NotifyIcon
    $tray.Icon = ("System.Drawing.SystemIcons" -as [type])::Information; $tray.Text = "工牌：連線中…"; $tray.Visible = $true
    $menu = New-Object Windows.Forms.ContextMenuStrip
    [void]$menu.Items.Add("連接頁面", $null, { Start-Process (Get-LinkUrl) }); [void]$menu.Items.Add("結束", $null, { $script:quit = $true })
    $tray.ContextMenuStrip = $menu
}
function Set-Status([string]$t) {
    if ($script:st -eq $t) { return }
    $script:st = $t; Log $t
    try { [IO.File]::WriteAllText($StatusFile, $t, $Utf8) } catch { }
    if ($tray) { $tray.Text = "工牌：$t" }
}
function Pump([int]$ms) {
    $e = (Get-Date).AddMilliseconds($ms)
    do { if ($tray) { [Windows.Forms.Application]::DoEvents() }; Start-Sleep -Milliseconds 40 } while ((Get-Date) -lt $e -and -not $script:quit)
}
$ws = $null; $none = [Threading.CancellationToken]::None
function Send-Msg($o) {
    if (-not $ws -or $ws.State -ne "Open") { return $false }
    $b = $Utf8.GetBytes(($o | ConvertTo-Json -Compress))
    try { return $ws.SendAsync((New-Object ArraySegment[byte] (, $b)), "Text", $true, $none).Wait(5000) } catch { return $false }
}
$sess = @{}      # 對話編號 → 開始時間、第一句話
$wait = New-Object Collections.ArrayList   # 等著要叫的
function At-Claude {   # 人就在電腦前、Claude 的視窗在最前面：不用叫
    if ($NoType) { return $false }
    if ([PLink]::IdleMs() -gt 15000) { return $false }
    $app = try { (Get-Process -Id ([PLink]::Pid([PLink]::GetForegroundWindow()))).ProcessName } catch { "" }
    return $app -like "claude*"
}
function Read-Events {
    foreach ($f in @(Get-ChildItem $Events -Filter *.json -ErrorAction SilentlyContinue | Sort-Object Name)) {
        try { $e = [IO.File]::ReadAllText($f.FullName, $Utf8) | ConvertFrom-Json } catch { $e = $null }
        $old = ((Get-Date) - $f.LastWriteTime).TotalMinutes -gt 2
        Remove-Item $f.FullName -Force -ErrorAction SilentlyContinue
        if (-not $e -or -not $e.sid) { continue }
        $sid = "$($e.sid)"
        if (-not $sess[$sid]) { $sess[$sid] = @{ t = $null; s = ""; d = "" } }
        if ($e.dir) { $sess[$sid].d = "$($e.dir)" }
        $drop = { for ($i = $wait.Count - 1; $i -ge 0; $i--) { if ($wait[$i].sid -eq $sid) { $wait.RemoveAt($i) } } }
        if ($e.ev -eq "UserPromptSubmit") {
            $sess[$sid].t = ([datetime]$e.t).ToUniversalTime(); $sess[$sid].s = "$($e.s)"; $script:asks.Remove($sid); & $drop
            [void](Send-Msg @{ t = "clear"; sid = $sid })
        } elseif ($e.ev -eq "Notification" -and $e.kind -match "permission|needs_input|elicitation_(url_)?dialog") {
            $script:asks[$sid] = @{ t = [datetime]$e.t; tp = "$($e.tp)" }; & $drop
            if (-not $old) { [void]$wait.Add(@{ sid = $sid; k = "ask"; t = Get-Date }) }
        } elseif ($e.ev -eq "Stop") {
            $script:asks.Remove($sid); & $drop
            $long = $sess[$sid].t -and (([datetime]$e.t).ToUniversalTime() - $sess[$sid].t).TotalSeconds -ge 60
            if ($long -and -not $old) { [void]$wait.Add(@{ sid = $sid; k = "done"; t = Get-Date }) } else { [void](Send-Msg @{ t = "clear"; sid = $sid }) }
        }
    }
    foreach ($k in @($script:asks.Keys)) { if (((Get-Date).ToUniversalTime() - $script:asks[$k].t.ToUniversalTime()).TotalHours -gt 4) { $script:asks.Remove($k) } }
    for ($i = $wait.Count - 1; $i -ge 0; $i--) {
        $w = $wait[$i]; $x = $sess[$w.sid]
        if (((Get-Date) - $w.t).TotalMinutes -gt 20) { $wait.RemoveAt($i); continue }
        if (At-Claude) { if ($w.k -eq "done") { $wait.RemoveAt($i) }; continue }
        if (Send-Msg @{ t = "notice"; k = $w.k; d = $x.d; s = $x.s; sid = $w.sid }) { $wait.RemoveAt($i) }
    }
}
$secret = Get-Secret; $url = ($Server -replace "^http", "ws") + "/pc"; $back = 2
Log "start $PcName"
try {
    while (-not $script:quit) {
        $ws = New-Object Net.WebSockets.ClientWebSocket
        $ws.Options.SetRequestHeader("Authorization", "Bearer $secret")
        Set-Status "連線中"
        try { [void]$ws.ConnectAsync([Uri]$url, $none).Wait(15000) } catch { }
        if ($ws.State -ne "Open") {
            Set-Status "還沒連上（第一次使用要先到網頁按連接）"
            $ws.Dispose(); $ws = $null
            for ($i = 0; $i -lt $back * 2 -and -not $script:quit; $i++) { Read-Events; Pump 500 }
            $back = [Math]::Min($back * 2, 30); continue
        }
        $back = 2; Set-Status "已連線"
        $buf = New-Object byte[] 8192; $seg = New-Object ArraySegment[byte] (, $buf); $ms = New-Object IO.MemoryStream
        $rx = $ws.ReceiveAsync($seg, $none); $ping = Get-Date; $seen = Get-Date
        while ($ws.State -eq "Open" -and -not $script:quit) {
            Read-Events
            for ($i = 0; $i -lt 8 -and -not $rx.IsCompleted; $i++) { Pump 40 }
            if ($rx.IsCompleted) {
                if ($rx.IsFaulted -or $rx.IsCanceled -or $rx.Result.MessageType -eq "Close") { break }
                $seen = Get-Date
                $ms.Write($buf, 0, $rx.Result.Count)
                if ($rx.Result.EndOfMessage) {
                    $t = $Utf8.GetString($ms.ToArray()); $ms.SetLength(0)
                    if ($t.StartsWith("{")) {
                        $m = $t | ConvertFrom-Json; $r = $null
                        try {
                            if ($m.t -eq "idle") { $r = @{ ms = $(if ($NoType) { [int]$env:PCLINK_IDLE } else { [PLink]::IdleMs() }) } }
                            elseif ($m.t -eq "type") { $r = Do-Say "$($m.s)" ([bool]$m.auto); Log "type $("$($m.s)".Length) chars: $($r.ok) sent=$([bool]$r.sent) $($r.why)" }
                            elseif ($m.t -eq "enter") { $r = Do-Enter; Log "enter: $($r.ok) $($r.why)" }
                        } catch { Log "error: $($_.Exception.Message)"; $r = @{ ok = $false; why = "小程式出錯了，看紀錄" } }
                        if ($r) { $r.t = "re"; $r.id = $m.id; [void](Send-Msg $r) }
                    }
                }
                $rx = $ws.ReceiveAsync($seg, $none)
            }
            if (((Get-Date) - $ping).TotalSeconds -gt 45) {
                $ping = Get-Date
                if (((Get-Date) - $seen).TotalSeconds -gt 120) { break }   # 電腦睡醒後，舊的連線其實已經斷了
                $b = $Utf8.GetBytes('{"t":"p"}')
                try { [void]$ws.SendAsync((New-Object ArraySegment[byte] (, $b)), "Text", $true, $none).Wait(5000) } catch { break }
            }
        }
        try { $ws.Abort(); $ws.Dispose() } catch { }
        $ws = $null; Set-Status "斷線，重新連線中"; Pump 1500
    }
} finally {
    if ($tray) { $tray.Visible = $false; $tray.Dispose() }
    try { [IO.File]::WriteAllText($StatusFile, "not running", $Utf8) } catch { }
}
