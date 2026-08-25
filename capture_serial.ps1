$ErrorActionPreference = 'SilentlyContinue'
param([int]$Seconds = 75, [switch]$NoReset)
function Open-Port {
    $p = New-Object System.IO.Ports.SerialPort 'COM17',115200,None,8,One
    if ($NoReset) {
        $p.DtrEnable = $false
        $p.RtsEnable = $false
    } else {
        $p.DtrEnable = $true
        $p.RtsEnable = $true
    }
    $p.ReadTimeout = 400
    $p.Open()
    return $p
}

$port = $null
for ($i = 0; $i -lt 10; $i++) {
    try {
        $port = Open-Port
        break
    } catch {
        Start-Sleep -Milliseconds 500
    }
}
if (-not $port) { Write-Output 'FAILED to open COM17'; exit 1 }

$deadline = (Get-Date).AddSeconds($Seconds)
$fails = 0
try {
    # 打开端口(DTR/RTS 置位)触发 USB-Serial/JTAG 复位，启动一次测试模式循环
    Start-Sleep -Milliseconds 1200
    while ((Get-Date) -lt $deadline) {
        try {
            $l = $port.ReadLine()
            $fails = 0
            if ($l -and ($l -match 'Stock|Got IP|connected with|FULL|PARTIAL|EPD busy|refresh|NTP|Next wake|deep sleep|FONTDBG|DOTDBG')) {
                Write-Output $l
            }
        } catch {
            $fails++
            if ($fails -gt 20) {
                # USB-Serial 复位后枚举断连，重开端口
                try { $port.Close() } catch {}
                try { $port.Dispose() } catch {}
                $reopened = $false
                for ($i = 0; $i -lt 20; $i++) {
                    try {
                        Start-Sleep -Milliseconds 300
                        $port = Open-Port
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
} finally {
    if ($port.IsOpen) { $port.Close() }
}
