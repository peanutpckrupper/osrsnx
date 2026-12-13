# SPDX-License-Identifier: MIT
# osrsnx: receives the console's live stream (deploy.sh starts this).
#   console.log          every log line
#   console-samples.log  the fast sampler's lines
#   console-flight.txt   the latest complete flight recorder snapshot
# Ends when the console's process ends (crash or exit).
param([string]$Dir = $PSScriptRoot, [int]$Port = 28771, [int]$WaitSec = 600)
$ErrorActionPreference = 'Stop'
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Any, $Port)
$listener.Start()
Write-Host "netlog: listening on port $Port (allow PowerShell through the Windows firewall if asked)"
$accept = $listener.AcceptTcpClientAsync()
if (-not $accept.Wait($WaitSec * 1000)) { Write-Host 'netlog: the console never connected'; $listener.Stop(); exit 1 }
$client = $accept.Result
$listener.Stop()
Write-Host "netlog: console connected from $($client.Client.RemoteEndPoint)"
$enc = [System.Text.UTF8Encoding]::new($false)
$reader = [System.IO.StreamReader]::new($client.GetStream(), $enc)
$log = [System.IO.StreamWriter]::new((Join-Path $Dir 'console.log'), $false, $enc); $log.AutoFlush = $true
$smp = [System.IO.StreamWriter]::new((Join-Path $Dir 'console-samples.log'), $false, $enc); $smp.AutoFlush = $true
$flightPath = Join-Path $Dir 'console-flight.txt'
$rs = [char]0x1e
$inFlight = $false
$sb = [System.Text.StringBuilder]::new()
$last = $null
try {
    while ($null -ne ($line = $reader.ReadLine())) {
        if ($line -eq "${rs}FLIGHT-BEGIN") { $inFlight = $true; [void]$sb.Clear(); continue }
        if ($line -eq "${rs}FLIGHT-END") { $inFlight = $false; [System.IO.File]::WriteAllText($flightPath, $sb.ToString(), $enc); continue }
        if ($inFlight) { [void]$sb.AppendLine($line); continue }
        if ($line.StartsWith('S ')) { $smp.WriteLine($line); $last = $line; continue }
        $log.WriteLine($line)
        Write-Host $line
    }
} catch {
    Write-Host "netlog: connection ended: $($_.Exception.Message)"
}
if ($last) { Write-Host "netlog: last sample: $last" }
$log.Close(); $smp.Close(); $client.Close()
Write-Host 'netlog: the run is over'
