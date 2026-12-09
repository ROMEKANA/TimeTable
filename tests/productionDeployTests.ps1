# 本番設定やアプリを使わず、実ファイルで差分反映と復旧を検証する。
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../scripts/deploy-production.ps1')
$project = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('timetable-deploy-test-' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
$checks = @{ Count = 0 }
$console = @{ Answer = 'DEPLOY'; VersionAllowed = $true; Confirmed = 0; Version = [version]'0.3.47'; Fail = ''; FailRollback = $false }
$originalWrite = ${function:Set-DeploymentFile}
$originalVersion = ${function:Get-InstalledVersion}

function Assert-Deploy([bool]$condition, [string]$message) {
    if (!$condition) { throw $message }
    $checks.Count++
}

function Assert-DeployFailure([scriptblock]$operation, [string]$expected) {
    $failure = ''
    try { & $operation } catch { $failure = $_.Exception.Message }
    Assert-Deploy ($failure.Contains($expected)) "Expected failure [$expected], got [$failure]"
}

function Read-Host { return $console.Answer }

function Get-InstalledVersion([string]$exe) {
    if ($exe -like '*\extract\*') { return (& $originalVersion $exe) }
    return $console.Version
}

function Confirm-DeploymentVersion([version]$version, [version]$installed) {
    if (!$installed -or $version -lt $installed) {
        $console.Confirmed++
        return $console.VersionAllowed
    }
    return $true
}

function Set-DeploymentFile([string]$source, [string]$target, [string]$temporary, [string]$hash, [bool]$replace) {
    if ($console.Fail -and $target.EndsWith($console.Fail) -and $source -notlike '*original-app*') { throw 'Injected file write failure' }
    if ($console.FailRollback -and $source -like '*original-app*') { throw 'Injected rollback failure' }
    & $originalWrite @PSBoundParameters
}

function Write-FixtureFile([string]$root, [string]$relative, [string]$data) {
    $path = Join-Path $root $relative
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    [IO.File]::WriteAllText($path, $data)
}

$protected = @('data/manual.md', 'data/master.json', 'schedules/week.schedule', 'backups/old.json',
    'schedulePDF/old.pdf', 'guidanceReportPDF/old.pdf', 'salaryPDF/old.pdf', 'settings.ini', 'archive/custom.pdf', 'Qt6Unused.dll')
$payload = [ordered]@{}
foreach ($file in (Get-CoreReleaseFiles) + @('qpdf12.3.2/bin/qpdf.exe', 'qpdf12.3.2/bin/qpdf30.dll', 'qpdf12.3.2/license.txt')) {
    $payload[$file] = 'new'
}
$payload['Qt6Core.dll'] = 'same'
$payload['defaults/manual.md'] = 'new manual'
$payload['plugins/extra/new.dll'] = 'new dll'

function New-TestZip([string]$folder, [string]$version, [string]$extra, [switch]$Legacy) {
    [IO.Directory]::CreateDirectory($folder) | Out-Null
    $path = Join-Path $folder "TimeTable-v$version-win64.zip"
    $zip = [IO.Compression.ZipFile]::Open($path, 'Create')
    try {
        $entries = [ordered]@{}
        foreach ($name in $payload.Keys) { $entries[$name] = $payload[$name] }
        if (!$Legacy) {
            $entries['timetable-release.json'] = @{ Version = $version; Commit = 'a' * 40; Dirty = $false } | ConvertTo-Json -Compress
        }
        if ($extra) { $entries[$extra] = 'fixture' }
        foreach ($name in $entries.Keys) {
            $writer = [IO.StreamWriter]::new($zip.CreateEntry($name).Open())
            try { $writer.Write($entries[$name]) } finally { $writer.Dispose() }
        }
    } finally {
        $zip.Dispose()
    }
    if (!$Legacy) { [IO.File]::WriteAllText("$path.sha256", "$(Get-PackageHash $path)  $([IO.Path]::GetFileName($path))`n") }
    return $path
}

function New-DeployFixture([string]$name) {
    $root = Join-Path $testRoot "$name/install"
    $work = Join-Path $testRoot "$name/work"
    [IO.Directory]::CreateDirectory($work) | Out-Null
    foreach ($file in (Get-RequiredInstalledFiles) + @('defaults/manual.md') + $protected) { Write-FixtureFile $root $file 'old' }
    Write-FixtureFile $root 'Qt6Core.dll' 'same'
    return @{ Root = (Get-ProductionRoot $root $project); Work = $work; State = @{ KeepWork = $false } }
}

function Invoke-Fixture($fixture, [string]$archive, [switch]$DryRun) {
    Invoke-ProductionDeployment $fixture.Root $project $fixture.Work $archive -DryRun:$DryRun -state $fixture.State
}

function Assert-Unchanged($fixture) {
    Assert-Deploy ([IO.File]::ReadAllText((Join-Path $fixture.Root 'TimeTable.exe')) -eq 'old') 'Original app changed'
    Assert-Deploy ([IO.File]::ReadAllText((Join-Path $fixture.Root 'defaults/manual.md')) -eq 'old') 'Original manual changed'
    Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $fixture.Root 'plugins'))) 'An added directory was left behind'
    Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $fixture.Root '.timetable-update.lock'))) 'An update lock was left behind'
}

$zip = New-TestZip (Join-Path $testRoot 'saved') '0.3.48'
$success = New-DeployFixture 'success'
$unchangedDll = Join-Path $success.Root 'Qt6Core.dll'
[IO.File]::SetLastWriteTimeUtc($unchangedDll, [datetime]'2020-01-01')
$stamp = [IO.File]::GetLastWriteTimeUtc($unchangedDll)
$userFileHashes = @{}
foreach ($file in $protected) { $userFileHashes[$file] = Get-PackageHash (Join-Path $success.Root $file) }
Invoke-Fixture $success $zip
foreach ($file in $payload.Keys) {
    Assert-Deploy ([IO.File]::ReadAllText((Join-Path $success.Root $file)) -ceq $payload[$file]) "Wrong deployed content: $file"
}
Assert-Deploy ([IO.File]::GetLastWriteTimeUtc($unchangedDll) -eq $stamp) 'Unchanged file was overwritten'
foreach ($file in $protected) {
    Assert-Deploy ((Get-PackageHash (Join-Path $success.Root $file)) -eq $userFileHashes[$file]) "User file changed: $file"
}
Assert-Deploy (([IO.File]::ReadAllText((Join-Path $success.Work 'original-app/TimeTable.exe'))) -eq 'old') 'Missing verified backup'
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $success.Root '.timetable-update.lock'))) 'Success left a lock behind'
$repeatWork = Join-Path $testRoot 'repeat'
[IO.Directory]::CreateDirectory($repeatWork) | Out-Null
$success.Work = $repeatWork
Invoke-Fixture $success $zip
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $repeatWork 'recovery.json'))) 'No-op deployment created a journal'

$preview = New-DeployFixture 'preview'
Invoke-Fixture $preview $zip -DryRun
Assert-Unchanged $preview
$cancel = New-DeployFixture 'cancel'
$console.Answer = ''
Invoke-Fixture $cancel $zip
Assert-Unchanged $cancel
$console.Answer = 'DEPLOY'

Assert-DeployFailure { Get-ProductionRoot $project $project } '開発フォルダー'
Assert-DeployFailure { Get-ProductionRoot (Join-Path $testRoot 'unknown') $project } 'フォルダーがありません'
Assert-DeployFailure { Get-ProductionRoot $testRoot $project } 'インストール先'
$badRoot = New-DeployFixture 'bad-target'
Write-FixtureFile $badRoot.Root 'CMakeCache.txt' 'build'
Assert-DeployFailure { Get-ProductionRoot $badRoot.Root $project } '開発用フォルダー'
$link = Join-Path $preview.Root 'alias'
$createdLink = $false
try {
    New-Item -ItemType Junction -Path $link -Target $success.Root | Out-Null
    $createdLink = $true
} catch [System.ComponentModel.Win32Exception] {
    if ($_.Exception.NativeErrorCode -ne 5) { throw }
    # 制限付き環境では、ジャンクションの属性を返して拒否判定を確認する。
    function Get-Item {
        param([string]$LiteralPath, [switch]$Force, [string]$ErrorAction)
        if ($LiteralPath -eq $link) { return @{ Attributes = [IO.FileAttributes]::ReparsePoint; PSIsContainer = $true } }
        Microsoft.PowerShell.Management\Get-Item -LiteralPath $LiteralPath -Force:$Force -ErrorAction $ErrorAction
    }
    Write-Host 'Junction creation denied; testing with simulated reparse attributes.'
}
try {
    Assert-DeployFailure { Get-ProductionRoot $link $project } '再解析ポイント'
    Assert-DeployFailure { Get-DeploymentTarget $preview.Root 'alias/Qt6Core.dll' } '再解析ポイント'
} finally {
    if ($createdLink) { [IO.Directory]::Delete($link, $false) }
    else { Remove-Item Function:Get-Item }
}

# Google Driveのような登録済みマウントは、配布先より上にある場合だけ受け入れる。
$mockMount = [IO.Path]::GetDirectoryName($preview.Root)
$mockMountVolume = '\\?\Volume{01234567-1234-1234-1234-0123456789ab}\'
$realMountLookup = ${function:Get-DeploymentMountVolume}
function Get-DeploymentMountVolume([string]$path) {
    if ($path -eq $mockMount) { return $mockMountVolume }
    & $realMountLookup $path
}
function Get-Item {
    param([string]$LiteralPath, [switch]$Force, [string]$ErrorAction)
    if ($LiteralPath -eq $mockMount) { return @{ Attributes = [IO.FileAttributes]::ReparsePoint; PSIsContainer = $true } }
    Microsoft.PowerShell.Management\Get-Item -LiteralPath $LiteralPath -Force:$Force -ErrorAction $ErrorAction
}
try {
    Assert-Deploy ((Get-ProductionRoot $preview.Root $project) -eq $preview.Root) 'Install folder under a volume mount was rejected'
    Assert-DeployFailure { Get-ProductionRoot $mockMount $project } '再解析ポイント'
    Assert-DeployFailure { Get-DeploymentItem $mockMount } '再解析ポイント'
} finally {
    Remove-Item Function:Get-Item
    ${function:Get-DeploymentMountVolume} = $realMountLookup
}

foreach ($extra in @('../escape.dll', 'platforms/con.dll', 'a.dll:stream', 'data/custom.dll', 'salaryPDF/pay.dll', 'config.json',
    'Qt6Core.dll/alias.dll', 'PLATFORMS/other.dll')) {
    $badZip = New-TestZip (Join-Path $testRoot ([Guid]::NewGuid().ToString('N'))) '0.3.48' $extra
    Assert-DeployFailure { Read-ReleaseArchive $badZip -CheckChecksum } 'ZIP'
}
$badSum = New-TestZip (Join-Path $testRoot 'bad-checksum') '0.3.48'
[IO.File]::WriteAllText("$badSum.sha256", '0' * 64)
Assert-DeployFailure { Read-ReleaseArchive $badSum -CheckChecksum } 'ZIP SHA256 mismatch'

$busy = New-DeployFixture 'busy'
Write-FixtureFile $busy.Root '.timetable.lock' 'running'
Assert-DeployFailure { Invoke-Fixture $busy $zip } '起動用ロック'
Assert-Unchanged $busy
$updateBusy = New-DeployFixture 'update-busy'
Write-FixtureFile $updateBusy.Root '.timetable-update.lock' 'other update'
Assert-DeployFailure { Invoke-Fixture $updateBusy $zip } '更新ロックを作成できません'
Assert-Deploy ([IO.File]::ReadAllText((Join-Path $updateBusy.Root '.timetable-update.lock')) -eq 'other update') 'Other updater lock was removed'
$inUse = New-DeployFixture 'in-use'
$handle = [IO.File]::Open((Join-Path $inUse.Root 'TimeTable.exe'), 'Open', 'Read', 'Read')
try {
    Assert-DeployFailure { Invoke-Fixture $inUse $zip } '更新前に中止'
} finally {
    $handle.Dispose()
}
Assert-Unchanged $inUse

$rollback = New-DeployFixture 'rollback'
$console.Fail = 'TimeTable.exe'
Assert-DeployFailure { Invoke-Fixture $rollback $zip } '変更をロールバックしました'
Assert-Unchanged $rollback
Assert-Deploy ([IO.File]::ReadAllText((Join-Path $rollback.Root 'TimeTableUpdater.exe')) -eq 'old') 'Previous replacement was not rolled back'
$incomplete = New-DeployFixture 'rollback-failure'
$console.FailRollback = $true
Assert-DeployFailure { Invoke-Fixture $incomplete $zip } '自動復旧に失敗'
Assert-Deploy ($incomplete.State.KeepWork -and (Test-Path -LiteralPath (Join-Path $incomplete.Root '.timetable-update.lock'))) 'Failed rollback did not retain recovery state'
$journal = [IO.File]::ReadAllText((Join-Path $incomplete.Work 'recovery.json')) | ConvertFrom-Json
Assert-Deploy ((Get-PackageHash (Join-Path $journal.Backup 'TimeTableUpdater.exe')) -eq ($journal.Files | Where-Object Path -eq 'TimeTableUpdater.exe').Before) 'Failed rollback has no verified backup'
$console.Fail = ''
$console.FailRollback = $false

$legacy = New-TestZip (Join-Path $testRoot 'legacy') '0.3.29' 'CMakeCache.txt.prev' -Legacy
$downgrade = New-DeployFixture 'downgrade'
$console.VersionAllowed = $false
Invoke-Fixture $downgrade $legacy
Assert-Deploy ($console.Confirmed -eq 1) 'Downgrade confirmation did not run'
Assert-Unchanged $downgrade
$console.VersionAllowed = $true
$downgrade = New-DeployFixture 'approved-downgrade'
Invoke-Fixture $downgrade $legacy
Assert-Deploy ($console.Confirmed -eq 2) 'Approved downgrade was not confirmed'
Assert-Deploy ([IO.File]::ReadAllText((Join-Path $downgrade.Root 'TimeTable.exe')) -eq 'new') 'Saved legacy ZIP was not applied'
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $downgrade.Root 'CMakeCache.txt.prev'))) 'Legacy development file was deployed'

Write-Host "Production deployment tests passed: $($checks.Count) checks."
# 検証が失敗した場合は確認できるように残し、成功時はこの実行の一時領域だけを片付ける。
if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($testRoot)) -eq [IO.Path]::GetTempPath().TrimEnd('\') -and
    [IO.Path]::GetFileName($testRoot) -match '^timetable-deploy-test-[0-9a-f]{32}$') {
    [IO.Directory]::Delete($testRoot, $true)
}
