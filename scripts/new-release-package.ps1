param(
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$QtRoot,
    [Parameter(Mandatory)][string]$QpdfRoot,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '../releases'),
    [ValidatePattern('^[0-9a-f]{40}$')][string]$SourceCommit,
    [switch]$SourceDirty
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'release-package.ps1')
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$config = Get-Content -Raw -LiteralPath (Join-Path $projectRoot 'release-config.json') | ConvertFrom-Json
$version = Get-ReleaseVersion $projectRoot
$buildRoot = (Resolve-Path -LiteralPath $BuildDirectory).Path
$outputRoot = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$zipPath = Join-Path $outputRoot "TimeTable-v$version-win64.zip"
if ((Test-Path -LiteralPath $zipPath) -or (Test-Path -LiteralPath "$zipPath.sha256")) {
    throw "ZIP already exists or its checksum remains; use the saved ZIP or move both files before retrying: $zipPath"
}
$stage = Join-Path $projectRoot ('build/release-stage-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $stage | Out-Null
# 過去のDLL・利用者データ・起動更新の記録を引き継がず、指定した配布物だけを入れる。

foreach ($name in @('TimeTable.exe', 'TimeTableUpdater.exe', 'TimeTable_ja_JP.qm')) {
    Copy-Item -LiteralPath (Join-Path $buildRoot $name) -Destination $stage
}
New-Item -ItemType Directory -Path (Join-Path $stage 'defaults') | Out-Null
Copy-Item -LiteralPath (Join-Path $projectRoot 'defaults/manual.md') -Destination (Join-Path $stage 'defaults/manual.md')

$deploy = Join-Path $QtRoot 'bin/windeployqt.exe'
foreach ($name in @('TimeTable.exe', 'TimeTableUpdater.exe')) {
    & $deploy --release --compiler-runtime (Join-Path $stage $name) | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed: $name" }
}

$qpdfStage = Join-Path $stage "qpdf$($config.qpdfVersion)"
New-Item -ItemType Directory -Path (Join-Path $qpdfStage 'bin') | Out-Null
$qpdfFiles = $config.qpdfRuntimeFiles
foreach ($name in $qpdfFiles) {
    Copy-Item -LiteralPath (Join-Path $QpdfRoot "bin/$name") -Destination (Join-Path $qpdfStage 'bin')
}
# qpdfの配布条件・著作権表示も、新規インストール用ZIPへ同梱する。
foreach ($name in @('Artistic-2.0', 'LICENSE.txt', 'NOTICE', 'README.md')) {
    $path = Join-Path $QpdfRoot $name
    if (Test-Path -LiteralPath $path -PathType Leaf) { Copy-Item -LiteralPath $path -Destination $qpdfStage }
}
$qpdfLicense = Join-Path $QpdfRoot 'share/doc/qpdf/manual-html/_sources/license.rst.txt'
Copy-Item -LiteralPath $qpdfLicense -Destination (Join-Path $qpdfStage 'license.txt')

if ($SourceCommit) {
    $metadata = @{ Version = $version; Commit = $SourceCommit; Dirty = [bool]$SourceDirty } | ConvertTo-Json
    [IO.File]::WriteAllText((Join-Path $stage 'timetable-release.json'), $metadata)
}

# 検証が済むまで正式名を使わず、既存のZIPやチェックサムを置き換えない。
$temporaryZip = Join-Path $outputRoot ('.package-' + [Guid]::NewGuid().ToString('N') + '.tmp')
$temporaryChecksum = "$temporaryZip.sha256"
try {
    [IO.Compression.ZipFile]::CreateFromDirectory($stage, $temporaryZip)
    $package = Read-ReleaseArchive $temporaryZip -required (Get-RequiredReleaseFiles $config)
    foreach ($file in $package.Files) {
        if ((Get-PackageHash (Join-Path $stage $file.Path)) -ne $file.Hash) {
            throw "ZIP content differs from staging: $($file.Path)"
        }
    }
    [IO.File]::WriteAllText($temporaryChecksum, "$($package.Hash.ToLowerInvariant())  $([IO.Path]::GetFileName($zipPath))`n")
    [IO.File]::Move($temporaryChecksum, "$zipPath.sha256")
    [IO.File]::Move($temporaryZip, $zipPath)
} finally {
    [IO.File]::Delete($temporaryZip)
    [IO.File]::Delete($temporaryChecksum)
}
Write-Host "Created and verified: $zipPath"
