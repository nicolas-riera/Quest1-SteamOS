# nicrate.ps1 -Seconds N: bytes sent by the PC's adapter that holds 192.168.137.1 (the router's side), every ~20 ms,
# read-only (test tool). Prints "HH:mm:ss.fff bytes_since_last".
param([int]$Seconds = 300)
$nic = [System.Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces() | Where-Object {
    $_.GetIPProperties().UnicastAddresses | Where-Object { $_.Address.ToString() -eq '192.168.137.1' } }
if (-not $nic) { "no adapter with 192.168.137.1"; exit 1 }
$end = (Get-Date).AddSeconds($Seconds)
$last = $nic.GetIPStatistics().BytesSent
$sb = New-Object System.Text.StringBuilder
while ((Get-Date) -lt $end) {
    Start-Sleep -Milliseconds 20
    $b = $nic.GetIPStatistics().BytesSent
    [void]$sb.AppendLine(("{0} {1}" -f (Get-Date -Format "HH:mm:ss.fff"), ($b - $last)))
    $last = $b
}
$sb.ToString()
