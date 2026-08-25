$ErrorActionPreference = 'Continue'
$deadline = (Get-Date).AddSeconds(20)
$p = $null
try {
    $p = New-Object System.IO.Ports.SerialPort 'COM17',115200,None,8,One
    $p.DtrEnable = $false
    $p.RtsEnable = $false
    $p.ReadTimeout = 400
    $p.Open()
    Write-Output 'OPENED'
    while ((Get-Date) -lt $deadline) {
        try {
            $l = $p.ReadLine()
            Write-Output ("RAW> " + $l)
        } catch {
            Write-Output 'READERR'
            Start-Sleep -Milliseconds 200
        }
    }
} catch {
    Write-Output ('OPENERR: ' + $_.Exception.Message)
} finally {
    if ($p -and $p.IsOpen) { $p.Close() }
    Write-Output 'DONE'
}
