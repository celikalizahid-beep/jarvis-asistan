# JARVIS PC'yi Windows acilisinda (oturum acinca) arka planda baslatir.
# Kurmak:  & .\otomatik_baslat.ps1        Kaldirmak:  & .\otomatik_baslat.ps1 -Kaldir
param([switch]$Kaldir)
$lnk = Join-Path ([Environment]::GetFolderPath("Startup")) "JARVIS PC.lnk"
if ($Kaldir) {
    Remove-Item $lnk -ErrorAction SilentlyContinue
    Write-Host "Otomatik baslatma kaldirildi." -ForegroundColor Yellow
    exit
}
$pyw = (Get-Command pyw.exe -ErrorAction SilentlyContinue).Source
if (-not $pyw) { Write-Host "pyw.exe bulunamadi (Python Launcher gerekli)." -ForegroundColor Red; exit 1 }
$sh = New-Object -ComObject WScript.Shell
$s = $sh.CreateShortcut($lnk)
$s.TargetPath = $pyw
$s.Arguments = "`"$PSScriptRoot\jarvis_pc.py`" --gizli"
$s.WorkingDirectory = $PSScriptRoot
$s.Description = "JARVIS PC - masadaki JARVIS ile bilgisayar baglantisi"
$s.WindowStyle = 7
$s.Save()
Write-Host "Tamam: JARVIS PC her oturum acilisinda arka planda baslayacak." -ForegroundColor Green
Write-Host "Kisayol: $lnk"
