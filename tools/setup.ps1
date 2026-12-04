# One-time setup on the Windows PC: fetch the xNVSE sources the plugin builds against.
# Pinned to a known commit so builds are repeatable. Run from the repo root:
#   powershell -ExecutionPolicy Bypass -File tools\setup.ps1
$ErrorActionPreference = 'Stop'
$root   = Split-Path -Parent $PSScriptRoot
$dest   = Join-Path $root 'extern\xNVSE'
$commit = 'dfb7928077fd86e6498cb90af690547d1dd70de6'

if (-not (Test-Path (Join-Path $dest '.git'))) {
    New-Item -ItemType Directory -Force -Path (Split-Path $dest) | Out-Null
    git clone https://github.com/xNVSE/NVSE $dest
}
git -C $dest fetch --quiet origin
git -C $dest checkout --quiet $commit
Write-Host "xNVSE sources ready at $dest ($commit)"
