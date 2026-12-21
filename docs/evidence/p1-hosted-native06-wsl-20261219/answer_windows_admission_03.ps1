$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$d = 'C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-hosted-native06-643a-01'
$request = $d + '\run-admission-03-request.json'
if (!(Test-Path -LiteralPath $request)) { Write-Output 'REQUEST_PENDING'; exit 0 }
if (Test-Path -LiteralPath ($d + '\run-admission-03.json')) { throw 'Admission response already exists' }
$r = Get-Content -Raw -LiteralPath $request | ConvertFrom-Json
if ($r.supervisor_pid -ne 30771 -or $r.supervisor_starttime -ne '3466011' -or
    $r.plan_sha256 -ne '9937ab8ff80cff239f24058feba9a6c65176d3e520c4f04d4d32324eb7828929' -or
    $r.wsl_boot_id -ne '099d7ab4-fe97-48db-b7f3-46d2128d2af7') { throw 'Unexpected supervisor identity' }
$o = Get-CimInstance Win32_OperatingSystem
$free = [uint64]$o.FreePhysicalMemory * 1024
if ($free -lt 4294967296) {
    [pscustomobject]@{status='WAIT_FOR_MEMORY';free_physical_bytes=$free} | ConvertTo-Json -Compress
    exit 0
}
$r | Add-Member -NotePropertyName free_physical_bytes -NotePropertyValue $free
$r | Add-Member -NotePropertyName free_virtual_bytes -NotePropertyValue ([uint64]$o.FreeVirtualMemory * 1024)
$r | Add-Member -NotePropertyName observed_epoch -NotePropertyValue ([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
$r | Add-Member -NotePropertyName source -NotePropertyValue 'Win32_OperatingSystem'
$json = $r | ConvertTo-Json -Depth 4
[IO.File]::WriteAllText($d + '\run-admission-03.json.partial',$json,(New-Object Text.UTF8Encoding $false))
Move-Item -LiteralPath ($d + '\run-admission-03.json.partial') -Destination ($d + '\run-admission-03.json')
Write-Output $json
