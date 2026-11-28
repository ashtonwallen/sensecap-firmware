# Compile one firmware at below-normal priority, one build at a time across sessions.
# Usage: pwsh -File firmware/build.ps1 <name>.yaml   (from anywhere)
# Output goes to firmware/.build-<name>.log; exit code is esphome's.
param([Parameter(Mandatory)][string]$Yaml)

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$name = [IO.Path]::GetFileNameWithoutExtension($Yaml)
$lock = Join-Path $here '.build.lock'
$log = Join-Path $here ".build-$name.log"

# Children (python, platformio, gcc) inherit BelowNormal from this process.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

while ($true) {
    try { New-Item -ItemType Directory -Path $lock -ErrorAction Stop | Out-Null; break }
    catch {
        $age = (Get-Date) - (Get-Item $lock).CreationTime
        if ($age.TotalMinutes -gt 45) { Remove-Item $lock -Force; continue }  # stale
        Write-Host "waiting for another build ($([int]$age.TotalMinutes) min in)"
        Start-Sleep -Seconds 20
    }
}
try {
    $pc = (Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.IPAddress -like '192.168.0.*' } | Select-Object -First 1).IPAddress
    if (-not $pc) { $pc = '192.168.0.177' }
    Push-Location $here
    & esphome -s pc_host $pc compile (Split-Path $Yaml -Leaf) *> $log
    $code = $LASTEXITCODE
    Pop-Location
    Get-Content $log | Select-String -Pattern 'error|RAM:|Flash:|SUCCESS|FAILED' | Select-Object -Last 25 | ForEach-Object { $_.Line }
    exit $code
}
finally { Remove-Item $lock -Force -ErrorAction SilentlyContinue }
