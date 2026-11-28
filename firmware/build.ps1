# Compile one firmware at below-normal priority, one build at a time across sessions.
# Usage: pwsh -File firmware/build.ps1 <name>.yaml   (from anywhere)
# Output goes to firmware/.build-<name>.log; exit code is esphome's.
param([Parameter(Mandatory)][string]$Yaml, [string]$PcHost)

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$yamlPath = if ([IO.Path]::IsPathRooted($Yaml)) { $Yaml } else { Join-Path $here $Yaml }
$config = Get-Item -LiteralPath $yamlPath
$name = [IO.Path]::GetFileNameWithoutExtension($Yaml)
$lock = Join-Path $here '.build.lock'
$log = Join-Path $here ".build-$name.log"

# Children (python, platformio, gcc) inherit BelowNormal from this process.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'

# An exclusive OS handle also releases on process exit. A build started with
# the older directory lock keeps ownership until that directory disappears.
while ($true) {
    try {
        $lease = [IO.FileStream]::new($lock, 'OpenOrCreate', 'ReadWrite', 'None', 1, [IO.FileOptions]::DeleteOnClose)
        break
    } catch {
        $existing = Get-Item -Force -LiteralPath $lock -ErrorAction SilentlyContinue
        $code = $_.Exception.GetBaseException().HResult -band 0xffff
        if (-not ($existing -and $existing.PSIsContainer) -and $code -notin 32,33,303) { throw }
        Write-Host 'Waiting for another firmware build.'
        Start-Sleep -Seconds 5
    }
}
try {
    if (-not $PcHost) {
        $PcHost = (Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.IPAddress -like '192.168.0.*' } | Select-Object -First 1).IPAddress
        if (-not $PcHost) { $PcHost = '192.168.0.177' }
    }
    $storage = Join-Path $config.DirectoryName '.esphome/storage'
    [IO.Directory]::CreateDirectory($storage) | Out-Null
    $receipt = Join-Path $storage ($config.Name + '.build.json')
    $pending = Join-Path $storage ($config.Name + '.build.tmp')
    [IO.File]::WriteAllText($receipt, '{}')
    $started = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    Push-Location -LiteralPath $config.DirectoryName
    try {
        & esphome -s pc_host $PcHost compile $config.Name *> $log
        $code = $LASTEXITCODE
    } finally { Pop-Location }
    Get-Content $log | Select-String -Pattern 'error|RAM:|Flash:|SUCCESS|FAILED' | Select-Object -Last 25 | ForEach-Object { $_.Line }
    if ($code -eq 0) {
        $meta = Get-Content -Raw -LiteralPath (Join-Path $storage ($config.Name + '.json')) | ConvertFrom-Json
        $image = Get-Item -LiteralPath $meta.firmware_bin_path
        $record = @{ pc_host=$PcHost; started_ms=$started; image_size=$image.Length;
                     image_ms=([DateTimeOffset]$image.LastWriteTimeUtc).ToUnixTimeMilliseconds() }
        [IO.File]::WriteAllText($pending, ($record | ConvertTo-Json -Compress))
        [IO.File]::Replace($pending, $receipt, [System.Management.Automation.Language.NullString]::Value)
    }
    exit $code
}
finally { $lease.Dispose() }
