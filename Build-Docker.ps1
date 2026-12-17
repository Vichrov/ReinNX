param([switch]$Clean)
$ErrorActionPreference = 'Stop'
if (-not (Get-Command docker -ErrorAction SilentlyContinue)) {
    throw 'Install Docker Desktop, select Linux containers and start the WSL2 backend.'
}
$root = (Resolve-Path $PSScriptRoot).Path
Push-Location $root
try {
    $dockerArgs = @('build', '--platform', 'linux/amd64', '--output', 'type=local,dest=dist')
    if ($Clean) { $dockerArgs += '--no-cache' }
    $dockerArgs += '.'
    & docker @dockerArgs
    if ($LASTEXITCODE -ne 0) { throw 'Docker build failed.' }
    Get-FileHash 'dist/rein-nx.nro' -Algorithm SHA256
} finally {
    Pop-Location
}
