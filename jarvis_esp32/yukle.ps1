# JARVIS: derle -> karta yukle -> Seri Monitor (acilis logu, kamera satiri dahil)
# Calistirma:  & .\yukle.ps1        Monitorden cikis: Ctrl+C
param([string]$Port = "COM5")
$ErrorActionPreference = "Stop"
$cli   = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$tool  = "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools\esptool_py\5.3.1\esptool.exe"
$fqbn  = "esp32:esp32:XIAO_ESP32S3:PSRAM=opi,PartitionScheme=max_app_8MB"
$build = "$env:TEMP\jarvis_build"
$sketch = $PSScriptRoot

Write-Host "`n=== 1/3 Derleniyor ($sketch) ===" -ForegroundColor Cyan
& $cli compile --fqbn $fqbn --build-path $build $sketch
if ($LASTEXITCODE -ne 0) { Write-Host "DERLEME HATASI" -ForegroundColor Red; exit 1 }

Write-Host "`n=== 2/3 Karta yukleniyor ($Port) ===" -ForegroundColor Cyan
& $tool --chip esp32s3 --port $Port --baud 921600 write-flash -z 0x10000 "$build\jarvis_esp32.ino.bin"
if ($LASTEXITCODE -ne 0) { Write-Host "YUKLEME HATASI: Seri Monitor acik mi? Kapatip tekrar deneyin." -ForegroundColor Red; exit 1 }

Write-Host "`n=== 3/3 Seri Monitor (cikis: Ctrl+C) ===" -ForegroundColor Green
& $cli monitor -p $Port --config baudrate=115200
