# Otomatik baslatma kisayolunu Masaustu\JARVIS Asistan\jarvis_pc konumuna yonlendirir.
$dir = Join-Path ([Environment]::GetFolderPath("Desktop")) "JARVIS Asistan\jarvis_pc"
$lnk = Join-Path ([Environment]::GetFolderPath("Startup")) "JARVIS PC.lnk"
$s = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk)
$s.TargetPath = (Get-Command pyw.exe).Source
$s.Arguments = "`"$dir\jarvis_pc.py`" --gizli"
$s.WorkingDirectory = $dir
$s.WindowStyle = 7
$s.Save()
Write-Host "Kisayol artik su klasoru acar: $dir" -ForegroundColor Green
