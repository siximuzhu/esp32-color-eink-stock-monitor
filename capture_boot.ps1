param([int]$Seconds = 60)
$ErrorActionPreference = 'Continue'

# 1) 用 esptool 复位芯片（与 flash 相同的硬复位路径）
$esptool = "D:\espressif\.espressif\python_env\idf5.5_py3.11_env\Scripts\python.exe"
$esptoolPy = "D:\espressif\esp\v5.5.2\esp-idf\components\esptool_py\esptool\esptool.py"
Write-Output '>>> Resetting chip...'
& $esptool $esptoolPy --chip esp32s3 --port COM17 --before default_reset --after hard_reset chip_id 2>&1 | Out-Null

# 2) 立即打开串口连续读取（覆盖 ROM + 应用启动日志）
$deadline = (Get-Date).AddSeconds($Seconds)
$p = $null
for ($i = 0; $i -lt 30; $i++) {
    try {
        $p = New-Object System.IO.Ports.SerialPort 'COM17',115200,None,8,One
        $p.DtrEnable = $false
        $p.RtsEnable = $false
        $p.ReadTimeout = 400
        $p.Open()
        break
    } catch {
        Start-Sleep -Milliseconds 100
    }
}
if (-not $p) { Write-Output 'FAILED to open'; exit 1 }
Write-Output '>>> Serial opened, capturing...'
$fails = 0
while ((Get-Date) -lt $deadline) {
    try {
        $l = $p.ReadLine()
        $fails = 0
        if ($l -and ($l -match 'Stock|Got IP|connected with|FULL|PARTIAL|EPD busy|refresh|NTP|Next wake|deep sleep|FONTDBG|DOTDBG|ESP-ROM|STKUI|LedTask')) {
            Write-Output $l
        }
    } catch {
        $fails++
        if ($fails -gt 40) {
            # USB-Serial 复位后枚举断连，重开端口
            try { $p.Close() } catch {}
            try { $p.Dispose() } catch {}
            $reopened = $false
            for ($i = 0; $i -lt 30; $i++) {
                try {
                    Start-Sleep -Milliseconds 200
                    $p = New-Object System.IO.Ports.SerialPort 'COM17',115200,None,8,One
                    $p.DtrEnable = $false
                    $p.RtsEnable = $false
                    $p.ReadTimeout = 400
                    $p.Open()
                    $reopened = $true
                    break
                } catch {}
            }
            if (-not $reopened) { break }
            $fails = 0
        } else {
            Start-Sleep -Milliseconds 50
        }
    }
}
try { $p.Close() } catch {}
Write-Output '>>> DONE'
