$ErrorActionPreference = 'Stop'
$vendorRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../vendor'))
$manifest = Get-Content -LiteralPath (Join-Path $vendorRoot 'SHA256SUMS.json') -Raw | ConvertFrom-Json
foreach ($entry in $manifest) {
    $path = Join-Path $vendorRoot $entry.path
    $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $entry.sha256) { throw "외부 소스 해시 불일치: $($entry.path)" }
}
Write-Output "외부 소스 $($manifest.Count)개 해시 일치"
