# gpuspikes.ps1 -Seconds N: GPU load bursts on the PC (an OpenCL nlmeans in ffmpeg, resumed 100-400 ms every 2-3 s,
# suspended otherwise), so that the game running in SteamVR misses frames the way a lagging game does. Test tool; the
# ffmpeg process is killed at the end whatever happens. Logs each burst.
param([int]$Seconds = 600, [int]$MinMs = 100, [int]$MaxMs = 400)
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Gsp {
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
"@
$ffargs = '-hide_banner -loglevel error -init_hw_device opencl=gpu:0.0 -filter_hw_device gpu -f lavfi ' +
        '-i color=gray:s=1920x1080:r=1000 ' +
        '-vf format=yuv420p,hwupload,nlmeans_opencl=s=10:p=7:r=21,hwdownload,format=yuv420p -f null -'
$p = Start-Process ffmpeg -ArgumentList $ffargs -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 300
[void][Gsp]::NtSuspendProcess($p.Handle)
$end = (Get-Date).AddSeconds($Seconds)
$rand = New-Object System.Random
$n = 0
try {
    while ((Get-Date) -lt $end -and -not $p.HasExited) {
        Start-Sleep -Milliseconds (2000 + $rand.Next(1000))
        $ms = $MinMs + $rand.Next($MaxMs - $MinMs + 1)
        $r = [Gsp]::NtResumeProcess($p.Handle)
        Start-Sleep -Milliseconds $ms
        $s = [Gsp]::NtSuspendProcess($p.Handle)
        $n++
        "{0} burst {1} ms (resume 0x{2:X} suspend 0x{3:X})" -f (Get-Date -Format "HH:mm:ss.fff"), $ms, $r, $s
    }
} finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    "bursts: $n"
}
