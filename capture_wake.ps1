# capture_wake.ps1
# 捕获"深睡唤醒→刷新"全程日志：跨深睡持续重开 COM17（USB-Serial/JTAG 深睡时消失，唤醒后重新枚举）。
# 用法：先 Set-ExecutionPolicy -Scope Process Bypass -Force；再 & '.\capture_wake.ps1' -Seconds 300
# 然后等设备进入深睡后按一次 GPIO0 按键，脚本会抓到按键唤醒的完整刷新日志。
$ErrorActionPreference = 'SilentlyContinue'
param([int]$Seconds = 300)

function Open-Port {
    $p = New-Object System.IO.Ports.SerialPort 'COM17',115200,None,8,One
    $p.DtrEnable = $false
    $p.RtsEnable = $false
    $p.ReadTimeout = 400
    $p.Open()
    return $p
}

$deadline = (Get-Date).AddSeconds($Seconds)
$port = $null
$fails = 0
while ((Get-Date) -lt $deadline) {
    if (-not $port) {
        try {
            $port = Open-Port
            $fails = 0
            Write-Output ("== " + (Get-Date -Format 'HH:mm:ss') + " COM17 opened, capturing ==")
        } catch {
            Start-Sleep -Milliseconds 300
            continue
        }
    }
    try {
        $l = $port.ReadLine()
        $fails = 0
        if ($l -and ($l -match 'Stock|Got IP|connected with|FULL refresh|PARTIAL|EPD busy|EPD_Init|RefreshFull|Quote|Alert|NTP|Next wake|deep sleep|Wake|battery|Low|retry|Retry|Boot')) {
            Write-Output $l
        }
    } catch {
        $fails++
        if ($fails -gt 20) {   # ~8s 无数据：视为断连（深睡），关闭后持续重开直到下一次唤醒
            try { $port.Close() } catch {}
            try { $port.Dispose() } catch {}
            $port = $null
            $fails = 0
            Write-Output ("== " + (Get-Date -Format 'HH:mm:ss') + " COM17 lost, waiting for next wake ==")
        } else {
            Start-Sleep -Milliseconds 50
        }
    }
}
if ($port) { try { $port.Close() } catch {} }
Write-Output "== capture done =="
