# Test automatique de rvfCubaseLayout dans un REAPER à part : ses propres réglages (build\test-reaper), sans toucher
# à ceux de l'utilisateur ni à un REAPER déjà ouvert. Code de sortie 0 = tout est bon.
#   powershell -ExecutionPolicy Bypass -File tools\test\run_tests.ps1 [-Reaper <reaper.exe>] [-Dll <dll>]
param(
    [string]$Reaper = "C:\Program Files\REAPER (x64)\reaper.exe",
    [string]$Dll = "",
    [int]$TimeoutSec = 90
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
if (-not $Dll) { $Dll = "$root\build\Release\reaper_rvfCubaseLayout.dll" }
if (-not (Test-Path $Reaper)) { throw "REAPER not found: $Reaper (use -Reaper)" }
if ((Split-Path $Dll -Leaf) -notlike "reaper_*.dll") { throw "REAPER only loads reaper_*.dll: $Dll" }
if (-not (Test-Path $Dll)) { throw "DLL not found: $Dll (build it first)" }

$dir = "$root\build\test-reaper"
if (Test-Path $dir) {
    if (-not (Test-Path "$dir\rvf_test_marker")) { throw "$dir was not created by this test: remove it by hand" }
    Remove-Item $dir -Recurse -Force
}
New-Item -ItemType Directory -Force "$dir\UserPlugins", "$dir\Scripts", "$dir\no_vst" | Out-Null
Set-Content "$dir\rvf_test_marker" "rvfCubaseLayout test folder, deleted at each run"
Copy-Item $Dll "$dir\UserPlugins\"
Copy-Item "$PSScriptRoot\rvf_tests.lua" "$dir\Scripts\__startup.lua"
# Session Pro Tools synthétique pour l'essai de l'import, si la cible ptx_tests est compilée
$ptxTests = "$root\build\Release\ptx_tests.exe"
if (Test-Path $ptxTests) {
    New-Item -ItemType Directory -Force "$dir\ptx" | Out-Null
    & $ptxTests --sample "$dir\ptx" | Out-Null
    # Fichier absent exprès dans cette session : REAPER ouvrirait sa boîte de recherche et bloquerait le test
    Copy-Item "$dir\ptx\Audio Files\Kick_01.wav" "$dir\ptx\Audio Files\Bass_01.wav"
}
# Réglages minimaux : pas de recherche de mise à jour, pas de dernier projet, dossier VST vide (vstfullstate : REAPER n'y ajoute
# pas les dossiers VST3 de la machine, dont l'analyse prendrait des minutes)
Set-Content "$dir\reaper.ini" -Encoding ascii -Value @"
[REAPER]
verchk=0
loadlastproj=0
splash=0
wnd_x=40
wnd_y=40
wnd_w=1700
wnd_h=1000
wnd_state=0
vstpath64=$dir\no_vst
vstfullstate=49989
[audioconfig]
mode=4
"@

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class RvfWin {
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public struct RECT { public int L, T, R, B; }
}
'@
[void][RvfWin]::SetProcessDPIAware()   # tailles en pixels réels sur un écran agrandi
function Save-Window([IntPtr]$h, [string]$png) {
    $r = New-Object RvfWin+RECT
    [void][RvfWin]::GetWindowRect($h, [ref]$r)
    if ($r.R -le $r.L -or $r.B -le $r.T) { return }
    $bmp = New-Object System.Drawing.Bitmap(($r.R - $r.L), ($r.B - $r.T))
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $dc = $g.GetHdc()
    [void][RvfWin]::PrintWindow($h, $dc, 2)   # la fenêtre seule, même recouverte
    $g.ReleaseHdc($dc); $g.Dispose()
    $bmp.Save($png); $bmp.Dispose()
}

$fail = 0
foreach ($phase in 1, 2) {
    Write-Host "--- REAPER start $phase / 2"
    $p = Start-Process $Reaper -ArgumentList "-cfgfile `"$dir\reaper.ini`" -newinst -nosplash" -PassThru
    $limit = (Get-Date).AddSeconds($TimeoutSec)
    $shot = $false
    while (-not $p.HasExited -and (Get-Date) -lt $limit) {
        Start-Sleep -Milliseconds 300
        if (Test-Path "$dir\dblclick_request") {   # double-clic dans l'arrange de ce REAPER (messages, la souris ne bouge pas)
            $x, $y = (Get-Content "$dir\dblclick_request") -split ' '
            Remove-Item "$dir\dblclick_request"
            $p.Refresh(); $arr = [RvfWin]::GetDlgItem($p.MainWindowHandle, 1000); $at = [IntPtr]([int]$y * 65536 + [int]$x)
            foreach ($m in 0x201, 0x202, 0x203, 0x202) { [void][RvfWin]::PostMessage($arr, $m, [IntPtr]([int]($m -ne 0x202)), $at); Start-Sleep -Milliseconds 40 }
        }
        if (-not $shot -and (Test-Path "$dir\ready_for_screenshot")) {
            $p.Refresh(); Save-Window $p.MainWindowHandle "$dir\screenshot.png"; $shot = $true
            $hub = [RvfWin]::FindWindow([NullString]::Value, "rvfCubaseLayout Hub"); $owner = 0
            [void][RvfWin]::GetWindowThreadProcessId($hub, [ref]$owner)
            if ($owner -eq $p.Id) { Save-Window $hub "$dir\screenshot_hub.png" }
        }
    }
    $report = "$dir\report_$phase.txt"
    $lines = @(if (Test-Path $report) { Get-Content $report -Encoding UTF8 })
    if (-not $p.HasExited) {
        $p.Refresh(); Save-Window $p.MainWindowHandle "$dir\timeout_$phase.png"
        Stop-Process -Id $p.Id -Force   # seulement le REAPER lancé par ce script
        Write-Host "FAIL  REAPER did not finish in $TimeoutSec s (see timeout_$phase.png)"; $fail++
    }
    foreach ($l in $lines) {
        $k, $m = $l -split "`t", 2
        if ($k -eq 'FAIL') { $fail++ }
        if ($k -in 'PASS', 'FAIL', 'INFO') { Write-Host ("{0}  {1}" -f $k, $m) }
    }
    if (-not ($lines -match '^DONE')) {
        Write-Host "FAIL  checks interrupted, last step: $(($lines -match '^STEP' | Select-Object -Last 1) -replace '^STEP\t' -replace '\t', ', at ')"; $fail++
        break
    }
}
foreach ($log in Get-ChildItem $dir -Filter 'rvfCubaseLayout_*.log') {
    if ($log.Length -gt 0) { Write-Host "FAIL  crash or freeze log: $($log.FullName)"; $fail++ }
}
if ($fail) { Write-Host "RESULT: $fail problem(s). Details: $dir"; exit 1 }
Write-Host "RESULT: all checks passed. Details: $dir"
exit 0
