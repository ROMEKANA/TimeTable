# 本番設定やアプリを使わず、実ファイルで差分反映と復旧を検証する。
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../scripts/deploy-production.ps1')
$project = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$testParent = [IO.Path]::GetTempPath().TrimEnd('\')
$testRoot = Join-Path $testParent ('td-' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
$checks = @{ Count = 0 }
$console = @{ VersionAllowed = $true; Confirmed = 0; Version = '0.3.51'; ArchiveVersion = ''; Fail = ''; FailRollback = $false
    AfterIdleCheck = $null; OnWrite = $null }
$originalWrite = ${function:Set-DeploymentFile}
$originalIdleCheck = ${function:Assert-ProductionIdle}

function Assert-Deploy([bool]$condition, [string]$message) {
    if (!$condition) { throw $message }
    $checks.Count++
}

function Assert-DeployFailure([scriptblock]$operation, [string]$expected) {
    $failure = ''
    try { & $operation } catch { $failure = $_.Exception.Message }
    Assert-Deploy ($failure.Contains($expected)) "Expected failure [$expected], got [$failure]"
}

# 配布用のソース選別はGitHubや開発中の作業ツリーに触れずに検証する。
& {
    $gitFixture = @{ Commit = 'a' * 40; Remote = 'a' * 40; Dirty = $false; Offline = $false }
    function git {
        $global:LASTEXITCODE = 0
        if ($args -contains 'rev-parse') { return $gitFixture.Commit }
        if ($args -contains 'status') {
            if ($gitFixture.Dirty) { return ' M CMakeLists.txt' }
            return
        }
        if ($args -contains 'ls-remote') {
            if ($gitFixture.Offline) { $global:LASTEXITCODE = 128; return }
            return ($gitFixture.Remote + [char]9 + 'refs/heads/master')
        }
        throw 'Unexpected Git operation'
    }
    Assert-Deploy ((Get-LocalReleaseSource $project) -ceq $gitFixture.Commit) 'Pushed source was rejected'
    $gitFixture.Dirty = $true
    Assert-DeployFailure { Get-LocalReleaseSource $project } '未コミット'
    $gitFixture.Dirty = $false
    $gitFixture.Remote = 'b' * 40
    Assert-DeployFailure { Get-LocalReleaseSource $project } 'push済み'
    $gitFixture.Offline = $true
    Assert-DeployFailure { Get-LocalReleaseSource $project } 'push済み'
}

function Read-Host {
    throw 'Deployment with a selected ZIP must not wait for console input'
}

function Assert-ProductionIdle([string]$root, $lease, $closingApp, $parentUpdater) {
    & $originalIdleCheck @PSBoundParameters
    if ($console.AfterIdleCheck) {
        $afterCheck = $console.AfterIdleCheck
        $console.AfterIdleCheck = $null
        & $afterCheck
    }
}

function Get-InstalledVersion([string]$exe) {
    if ($exe -like '*\extract\*') { return $console.ArchiveVersion }
    return $console.Version
}

function Confirm-DeploymentVersion([string]$version, [string]$installed) {
    if (!$installed -or [version]$version -lt [version]$installed) {
        $console.Confirmed++
        return $console.VersionAllowed
    }
    return $true
}

function Set-DeploymentFile([string]$source, [string]$target, [string]$temporary, [string]$hash, [bool]$replace, [scriptblock]$beforeSwitch) {
    if ($console.Fail -and $target.EndsWith($console.Fail) -and $source -notlike '*original-app*') { throw 'Injected file write failure' }
    if ($console.FailRollback -and $source -like '*original-app*') { throw 'Injected rollback failure' }
    & $originalWrite @PSBoundParameters
    if ($console.OnWrite -and $beforeSwitch) { & $console.OnWrite }
}

function Write-FixtureFile([string]$root, [string]$relative, [string]$data) {
    $path = Join-Path $root $relative
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    [IO.File]::WriteAllText($path, $data)
}

$protected = @('data/manual.md', 'defaults/manual.md', 'TimeTable_ja_JP.qm', 'data/master.json', 'schedules/week.schedule', 'backups/old.json',
    'schedulePDF/old.pdf', 'guidanceReportPDF/old.pdf', 'salaryPDF/old.pdf', 'settings.ini', 'archive/custom.pdf', 'Qt6Unused.dll')
$payload = [ordered]@{}
foreach ($file in (Get-CoreReleaseFiles) + @('qpdf12.3.2/bin/qpdf.exe', 'qpdf12.3.2/bin/qpdf30.dll', 'qpdf12.3.2/license.txt')) {
    $payload[$file] = 'new'
}
$payload['Qt6Core.dll'] = 'same'
$payload['plugins/extra/new.dll'] = 'new dll'

function New-TestZip([string]$folder, [string]$version, [string]$extra, [string]$metadataVersion = $version) {
    [IO.Directory]::CreateDirectory($folder) | Out-Null
    $path = Join-Path $folder "TimeTable-v$version-win64.zip"
    $zip = [IO.Compression.ZipFile]::Open($path, 'Create')
    try {
        $entries = [ordered]@{}
        foreach ($name in $payload.Keys) { $entries[$name] = $payload[$name] }
        $entries['timetable-release.json'] = @{ Version = $metadataVersion; Commit = 'a' * 40; Dirty = $false } | ConvertTo-Json -Compress
        if ($extra) { $entries[$extra] = 'fixture' }
        foreach ($name in $entries.Keys) {
            $writer = [IO.StreamWriter]::new($zip.CreateEntry($name).Open())
            try { $writer.Write($entries[$name]) } finally { $writer.Dispose() }
        }
    } finally {
        $zip.Dispose()
    }
    [IO.File]::WriteAllText("$path.sha256", "$(Get-PackageHash $path)  $([IO.Path]::GetFileName($path))`n")
    return $path
}

function New-DeployFixture([string]$name) {
    $root = Join-Path $testRoot "$name/install"
    $work = Join-Path $testRoot "$name/work"
    [IO.Directory]::CreateDirectory($work) | Out-Null
    foreach ($file in (Get-RequiredInstalledFiles) + $protected) { Write-FixtureFile $root $file 'old' }
    Write-FixtureFile $root 'Qt6Core.dll' 'same'
    $root = Get-ProductionRoot $root $project
    return @{ Root = $root; RootStamp = (Get-DeploymentRootStamp $root); Work = $work; State = @{ KeepWork = $false } }
}

function Invoke-Fixture($fixture, [string]$archive, [switch]$DryRun) {
    $console.ArchiveVersion = [IO.Path]::GetFileName($archive) -replace '^TimeTable-v(.+)-win64\.zip$', '$1'
    Invoke-ProductionDeployment $fixture.Root $project $fixture.Work $archive -rootStamp $fixture.RootStamp -DryRun:$DryRun -state $fixture.State
}

function Assert-Unchanged($fixture) {
    Assert-Deploy ([IO.File]::ReadAllText((Join-Path $fixture.Root 'TimeTable.exe')) -eq 'old') 'Original app changed'
    Assert-Deploy ([IO.File]::ReadAllText((Join-Path $fixture.Root 'defaults/manual.md')) -eq 'old') 'Original manual changed'
    Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $fixture.Root 'plugins'))) 'An added directory was left behind'
    Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $fixture.Root '.timetable-update.lock'))) 'An update lock was left behind'
    Assert-Deploy (!@(Get-SharedSessions $fixture.Root).Count) 'An update session was left behind'
}

$zip = New-TestZip (Join-Path $testRoot 'saved') (Get-ReleaseVersion $project)
$stage = New-DeployFixture 'stage'
$stagedZip = Join-Path $stage.Root ([IO.Path]::GetFileName($zip))
$console.Fail = [IO.Path]::GetFileName($zip)
Assert-DeployFailure { Copy-ReleaseZipToProduction $stage.Root $zip $stage.RootStamp } 'Injected file write failure'
Assert-Deploy (!(Test-Path -LiteralPath $stagedZip)) 'Failed ZIP copy left a visible ZIP'
Assert-Deploy ((Get-PackageHash "$stagedZip.sha256") -eq (Get-PackageHash "$zip.sha256")) 'Failed ZIP copy left an invalid checksum'
$console.Fail = ''
Copy-ReleaseZipToProduction $stage.Root $zip $stage.RootStamp
Copy-ReleaseZipToProduction $stage.Root $zip $stage.RootStamp
Assert-Deploy ((Get-PackageHash $stagedZip) -eq (Get-PackageHash $zip)) 'Staged ZIP differs from the saved ZIP'
Assert-Unchanged $stage

$conflict = New-DeployFixture 'stage-conflict'
$conflictingZip = Join-Path $conflict.Root ([IO.Path]::GetFileName($zip))
[IO.File]::WriteAllText($conflictingZip, 'different')
Assert-DeployFailure { Copy-ReleaseZipToProduction $conflict.Root $zip $conflict.RootStamp } '同名で内容の異なる'
Assert-Deploy ([IO.File]::ReadAllText($conflictingZip) -ceq 'different') 'Conflicting ZIP was overwritten'
Assert-Deploy (!(Test-Path -LiteralPath "$conflictingZip.sha256")) 'A checksum was written for a conflicting ZIP'
Assert-DeployFailure { Copy-ReleaseZipToProduction $conflict.Root $zip 'changed' } '開始時から配布先フォルダーが変わりました'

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
Assert-Deploy (!@(Get-SharedSessions $success.Root).Count) 'Success left a session behind'
$repeatWork = Join-Path $testRoot 'repeat'
[IO.Directory]::CreateDirectory($repeatWork) | Out-Null
$success.Work = $repeatWork
Invoke-Fixture $success $zip
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $repeatWork 'recovery.json'))) 'No-op deployment created a journal'

$preview = New-DeployFixture 'preview'
Invoke-Fixture $preview $zip -DryRun
Assert-Unchanged $preview
$moved = New-DeployFixture 'moved'
[IO.Directory]::SetCreationTimeUtc($moved.Root, [datetime]'2020-01-01T00:00:00Z')
Assert-DeployFailure { Invoke-Fixture $moved $zip } '開始時から配布先フォルダーが変わりました'
Assert-Unchanged $moved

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
    'Qt6Core.dll/alias.dll', 'PLATFORMS/other.dll', '.timetable.lock', '.timetable-update.lock', '.timetable.lock/other.dll',
    '.timetable-update.lock/other.dll', '.timetable.lock.rmlock/other.dll', '.timetable-deploy-fixture.tmp/other.dll',
    '.timetable-status/', '.timetable-status/other.dll', '.timetable-status/running-test.json', 'defaults/manual.md', 'TimeTable_ja_JP.qm')) {
    $badZip = New-TestZip (Join-Path $testRoot ([Guid]::NewGuid().ToString('N'))) '0.4.08' $extra
    Assert-DeployFailure { Read-ReleaseArchive $badZip -CheckChecksum } 'ZIP'
}
$badSum = New-TestZip (Join-Path $testRoot 'bad-checksum') '0.4.08'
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

function Write-RemoteSession([string]$root, [string]$status, [int]$age = 0) {
    $id = [Guid]::NewGuid().ToString()
    $record = @{ schemaVersion = 1; status = $status; hostname = 'OTHER-PC'; pid = $PID; version = '0.3.50'; sessionId = $id
        startedAt = [datetime]::UtcNow.AddMinutes(-30).ToString("yyyy-MM-dd'T'HH:mm:ss'Z'")
        lastHeartbeat = [datetime]::UtcNow.AddSeconds(-$age).ToString("yyyy-MM-dd'T'HH:mm:ss'Z'")
        updateMethod = 'updater'; targetVersion = '0.3.50' }
    $relative = ".timetable-status/$status-$id.json"
    Write-FixtureFile $root $relative ($record | ConvertTo-Json)
    return (Join-Path $root $relative)
}

$remote = New-DeployFixture 'remote'
$remotePath = Write-RemoteSession $remote.Root running
$remoteHash = Get-PackageHash $remotePath
Invoke-Fixture $remote $zip -DryRun
Assert-Deploy ((Get-PackageHash $remotePath) -eq $remoteHash -and ![IO.File]::Exists((Join-Path $remote.Root $updateLockName))) 'Dry-run changed shared state'
$remote.Work = Join-Path $testRoot 'remote-blocked'
Assert-DeployFailure { Invoke-Fixture $remote $zip } 'OTHER-PC'
Assert-Deploy ([IO.File]::Exists($zip) -and [IO.File]::Exists("$zip.sha256")) 'Blocked deployment consumed saved ZIP'
[IO.File]::Delete($remotePath)
$remote.Work = Join-Path $testRoot 'remote-retry'
Invoke-Fixture $remote $zip
Assert-Deploy (([IO.File]::ReadAllText((Join-Path $remote.Root 'TimeTable.exe'))) -eq 'new') 'Saved ZIP retry did not deploy'

$remoteUpdate = New-DeployFixture 'remote-update'
$null = Write-RemoteSession $remoteUpdate.Root updating
Assert-DeployFailure { Invoke-Fixture $remoteUpdate $zip } '更新中 / PC OTHER-PC'
$stale = New-DeployFixture 'stale'
$null = Write-RemoteSession $stale.Root running 360
Assert-DeployFailure { Invoke-Fixture $stale $zip } '状態不明 / PC OTHER-PC'

$late = New-DeployFixture 'late'
$console.AfterIdleCheck = { $null = Write-RemoteSession $late.Root running }
Assert-DeployFailure { Invoke-Fixture $late $zip } 'OTHER-PC'
Assert-Deploy (![IO.File]::Exists((Join-Path $late.Work 'recovery.json'))) 'Late conflict allowed backups or copy'

$during = New-DeployFixture 'during'
$console.OnWrite = {
    Assert-Deploy (@(Get-SharedSessions $during.Root | Where-Object { $_.Active -and $_.Status -eq 'updating' }).Count -eq 1) 'Update lacked an active session'
    $null = Write-RemoteSession $during.Root running
}
Assert-DeployFailure { Invoke-Fixture $during $zip } '変更をロールバックしました'
$console.OnWrite = $null
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $during.Root 'plugins/extra/new.dll'))) 'Late conflict did not roll back the update'
Assert-Deploy (@(Get-SharedSessions $during.Root | Where-Object Hostname -eq 'OTHER-PC').Count -eq 1) 'Rollback removed the other session'

$changed = New-DeployFixture 'changed'
$console.AfterIdleCheck = { Write-FixtureFile $changed.Root 'TimeTable.exe' 'unrelated change' }
Assert-DeployFailure { Invoke-Fixture $changed $zip } '比較後に配布先の内容が変わりました'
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
Assert-Deploy (@(Get-SharedSessions $incomplete.Root).Count -eq 1) 'Failed rollback lost the update status'
$journal = [IO.File]::ReadAllText((Join-Path $incomplete.Work 'recovery.json')) | ConvertFrom-Json
Assert-Deploy ((Get-PackageHash (Join-Path $journal.Backup 'TimeTableUpdater.exe')) -eq ($journal.Files | Where-Object Path -eq 'TimeTableUpdater.exe').Before) 'Failed rollback has no verified backup'
$console.Fail = ''
$console.FailRollback = $false

$oldZip = New-TestZip (Join-Path $testRoot 'old') '0.3.51'
$oldTarget = New-DeployFixture 'rejected-downgrade'
$console.Version = '0.4.00'
Assert-DeployFailure { Invoke-Fixture $oldTarget $oldZip } 'v0.4.00 以降'
Assert-Unchanged $oldTarget
Assert-Deploy (!(Test-Path -LiteralPath (Join-Path $oldTarget.Work 'extract'))) 'Unsupported ZIP was extracted'

$renamedZip = New-TestZip (Join-Path $testRoot 'renamed') '0.4.08' -metadataVersion '0.3.51'
Assert-DeployFailure { Invoke-Fixture $oldTarget $renamedZip } 'v0.4.00 以降'
Assert-Unchanged $oldTarget
$missingSum = New-TestZip (Join-Path $testRoot 'missing-checksum') '0.4.08'
[IO.File]::Delete("$missingSum.sha256")
$noChecksum = New-DeployFixture 'no-checksum'
Assert-DeployFailure { Invoke-Fixture $noChecksum $missingSum } 'SHA256ファイル'
Assert-Unchanged $noChecksum

$lower = New-TestZip (Join-Path $testRoot 'supported-downgrade') '0.4.01'
$console.Version = '0.4.09'
$console.VersionAllowed = $false
$downgrade = New-DeployFixture 'cancelled-downgrade'
Invoke-Fixture $downgrade $lower
Assert-Deploy ($console.Confirmed -eq 1) 'Supported downgrade did not ask for confirmation'
Assert-Unchanged $downgrade
$console.VersionAllowed = $true
$downgrade = New-DeployFixture 'approved-downgrade'
Invoke-Fixture $downgrade $lower
Assert-Deploy ($console.Confirmed -eq 2) 'Supported downgrade was not confirmed'
Assert-Deploy ([IO.File]::ReadAllText((Join-Path $downgrade.Root 'TimeTable.exe')) -eq 'new') 'Supported saved ZIP was not applied'

Write-Host "Production deployment tests passed: $($checks.Count) checks."
# 検証が失敗した場合は確認できるように残し、成功時はこの実行の一時領域だけを片付ける。
if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($testRoot)) -eq $testParent -and
    [IO.Path]::GetFileName($testRoot) -match '^td-[0-9a-f]{32}$') {
    [IO.Directory]::Delete($testRoot, $true)
}
