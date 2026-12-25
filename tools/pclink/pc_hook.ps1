# pc_hook.ps1 —— Claude Code 有事時會執行這支（pc_link.ps1 -Install 加的）。只記下時間、對話編號、資料夾名稱、你說的前 40 個字，
# 交給 pc_link.ps1。不輸出任何東西、永遠回 0：不會影響 Claude Code，也不會幫你按同意。
try {
    $utf8 = New-Object Text.UTF8Encoding($false)
    $j = (New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8)).ReadToEnd() | ConvertFrom-Json
    $root = if ($env:PCLINK_HOME) { $env:PCLINK_HOME } else { Join-Path $env:LOCALAPPDATA "PassportLink" }
    $dir = Join-Path $root "events"
    if (Test-Path $dir) {
        $p = ("$($j.prompt)" -replace "\s+", " ").Trim()
        if ($p.Length -gt 40) { $p = $p.Substring(0, 40) }
        $kind = "$($j.notification_type)"
        if (-not $kind -and "$($j.message)" -match "permission|approval") { $kind = "permission_prompt" }
        $o = @{ ev = "$($j.hook_event_name)"; sid = "$($j.session_id)"; dir = ("$($j.cwd)" -split "[\\/]" | Where-Object { $_ } | Select-Object -Last 1); kind = $kind; tp = "$($j.transcript_path)"; s = $p; t = (Get-Date).ToString("o") }
        $n = Join-Path $dir ("{0}-{1}" -f (Get-Date).Ticks, $PID)
        [IO.File]::WriteAllText("$n.tmp", ($o | ConvertTo-Json -Compress), $utf8)
        Move-Item "$n.tmp" "$n.json"
    }
} catch { }
exit 0
