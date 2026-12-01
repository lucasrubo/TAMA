<#
.SYNOPSIS
  Publica uma versão do TAMA nos GitHub Releases (de onde o atualizador do app baixa).

.DESCRIPTION
  1. Lê a versão de project(... VERSION x.y.z) no CMakeLists.txt.
  2. Gera o instalador (scripts\installer2.cmd -> dist\TAMA-Setup.exe), a não ser com -SkipBuild.
  3. Grava dist\TAMA-Setup.exe.sha256 ("<hex>  TAMA-Setup.exe").
  4. Cria a tag v<versão> no commit atual, manda a tag e cria o Release com os dois arquivos.

  Precisa do GitHub CLI logado (gh auth login) e da árvore sem mudanças pendentes.
  As notas vão em inglês, uma mudança por linha.

.EXAMPLE
  .\scripts\release.ps1 -Notes "Colour schemes in Settings`nCompact tray"
#>
param(
    [Parameter(Mandatory = $true)][string]$Notes,
    [switch]$SkipBuild,
    [switch]$Draft
)
# Continue (não Stop): no PowerShell 5 o stderr de programas externos (cmd, git, gh) vira erro
# e pararia o script por um simples aviso; cada passo confere $LASTEXITCODE.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$m = Select-String -Path CMakeLists.txt -Pattern 'project\(\s*\S+\s+VERSION\s+(\d+\.\d+\.\d+)' | Select-Object -First 1
if (-not $m) { throw 'Versão não encontrada no CMakeLists.txt' }
$version = $m.Matches[0].Groups[1].Value
$tag = "v$version"

if (git status --porcelain) { throw 'Há mudanças não commitadas; faça o commit antes de publicar.' }
gh auth status *> $null
if ($LASTEXITCODE -ne 0) { throw 'GitHub CLI sem login: rode "gh auth login".' }
git rev-parse -q --verify "refs/tags/$tag" *> $null
if ($LASTEXITCODE -eq 0) { throw "A tag $tag já existe; suba a versão no CMakeLists.txt." }

if (-not $SkipBuild) {
    cmd /c "scripts\installer2.cmd"
    if ($LASTEXITCODE -ne 0) { throw 'installer2.cmd falhou' }
}
$setup = Join-Path $root 'dist\TAMA-Setup.exe'
if (-not (Test-Path $setup)) { throw "Não achei $setup" }

$built = (Get-Item (Join-Path $root 'dist\TAMA\tamashi2.exe')).VersionInfo.ProductVersion
if ($built -ne $version) { throw "O instalador é da versão $built, não $version; gere de novo." }

$hash = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
$hashFile = "$setup.sha256"
[IO.File]::WriteAllText($hashFile, "$hash  TAMA-Setup.exe`n")

$notesFile = Join-Path $env:TEMP "tama-notes-$version.md"
[IO.File]::WriteAllText($notesFile, ($Notes -replace '\\n', "`n"))

git tag -a $tag -m "TAMA $version"
if ($LASTEXITCODE -ne 0) { throw "git tag $tag falhou" }
# Credencial do gh só neste push (sem mexer na config do git; o git sozinho pede senha).
git -c credential.helper= -c 'credential.helper=!gh auth git-credential' push origin $tag
if ($LASTEXITCODE -ne 0) { throw "git push da tag $tag falhou" }
$args = @('release', 'create', $tag, $setup, $hashFile, '--title', "TAMA $version", '--notes-file', $notesFile)
if ($Draft) { $args += '--draft' }
gh @args
if ($LASTEXITCODE -ne 0) { throw 'gh release create falhou' }
Write-Host "Publicado: TAMA $version (sha256 $hash)"
