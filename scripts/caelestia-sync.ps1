<#
.SYNOPSIS
  Atualiza caelestia/ para um commit do upstream caelestia-dots/shell.
.EXAMPLE
  .\scripts\caelestia-sync.ps1 -Commit e72df8e
#>
param(
    [Parameter(Mandatory = $true)][string]$Commit
)
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $repo 'caelestia'
$tmp  = Join-Path ([IO.Path]::GetTempPath()) ('caelestia-sync-' + [Guid]::NewGuid().ToString('N'))

try {
    New-Item -ItemType Directory -Path $tmp | Out-Null
    $src = Join-Path $tmp 'shell'
    git clone https://github.com/caelestia-dots/shell.git $src
    if ($LASTEXITCODE -ne 0) { throw 'git clone falhou' }
    git -C $src checkout $Commit
    if ($LASTEXITCODE -ne 0) { throw "git checkout $Commit falhou" }
    $full  = (git -C $src rev-parse HEAD).Trim()
    $short = (git -C $src rev-parse --short HEAD).Trim()
    $date  = (git -C $src log -1 --format=%cs).Trim()

    # Preserva arquivos locais que nao existem no upstream.
    $keep = Join-Path $tmp 'keep'
    New-Item -ItemType Directory -Path $keep | Out-Null
    foreach ($f in 'PATCHES.md') {
        $p = Join-Path $dest $f
        if (Test-Path $p) { Copy-Item $p (Join-Path $keep $f) }
    }

    if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
    New-Item -ItemType Directory -Path $dest | Out-Null
    robocopy $src $dest /E /XD .git nix /XF flake.nix flake.lock /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy falhou ($LASTEXITCODE)" }

    if (Test-Path (Join-Path $keep 'PATCHES.md')) { Copy-Item (Join-Path $keep 'PATCHES.md') (Join-Path $dest 'PATCHES.md') }
    Set-Content -Path (Join-Path $dest 'UPSTREAM') -Value "caelestia-dots/shell $short $date" -Encoding ascii

    Write-Host "Upstream atualizado para $full ($date)."
    Write-Host ''
    Write-Host 'Reaplicar a mao os patches de PATCHES.md nestes arquivos:'
    $patches = Get-Content (Join-Path $dest 'PATCHES.md') -Encoding UTF8
    foreach ($line in $patches) {
        if ($line -match '^## (.+?)\s*$') { Write-Host ('  caelestia/' + $Matches[1]) }
    }
}
finally {
    if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
}

