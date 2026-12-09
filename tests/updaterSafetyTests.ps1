$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../scripts/install-update.ps1')

$testParent = [IO.Path]::GetTempPath().TrimEnd('\')
$testRoot = Join-Path $testParent ('tu-' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
$checks = @{ Count = 0 }

function Assert-Update([bool]$condition, [string]$message) {
    if (!$condition) { throw $message }
    $checks.Count++
}

function Assert-UpdateFailure([scriptblock]$action, [string]$expected) {
    $failure = ''
    try { & $action } catch { $failure = $_.Exception.Message }
    Assert-Update ($failure.Contains($expected)) "Expected [$expected], got [$failure]"
}

function Write-TestFile([string]$path, [string]$data) {
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    [IO.File]::WriteAllText($path, $data)
}

# C++と同じ入力で、時刻、形式とファイル名による判定を照合する。
foreach ($case in ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'sharedStatusCases.json')) | ConvertFrom-Json)) {
    $root = Join-Path $testRoot $case.name
    $id = [Guid]::NewGuid().ToString()
    $now = [datetime]::UtcNow
    $data = @{ schemaVersion = 1; status = 'running'; hostname = 'OTHER-PC'; pid = $PID; version = '0.3.50'; sessionId = $id
        startedAt = $now.AddMinutes(-15).ToString("yyyy-MM-dd'T'HH:mm:ss'Z'")
        lastHeartbeat = $now.AddSeconds(-$case.ageSeconds).ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'") }
    if ($case.PSObject.Properties['fields']) {
        foreach ($property in $case.fields.PSObject.Properties) { $data[$property.Name] = $property.Value }
    }
    $name = if ($case.PSObject.Properties['rename']) { $case.rename } else { "$($data.status)-$id.json" }
    $contents = if ($case.PSObject.Properties['contents']) { $case.contents } else { $data | ConvertTo-Json -Compress }
    Write-TestFile (Join-Path $root ".timetable-status/$name") $contents
    $records = @(Get-SharedSessions $root)
    Assert-Update ($records.Count -eq 1 -and $records[0].Active -eq $case.active) "Shared status fixture failed: $($case.name)"
}

# 別実行空間でのハートビートと、異なる更新方式の相互排他を確認する。
$heartbeatRoot = Join-Path $testRoot 'heartbeat'
[IO.Directory]::CreateDirectory($heartbeatRoot) | Out-Null
$sessionHeartbeatMs = 150
$sessionRetryMs = 100
$lease = Start-UpdateSession $heartbeatRoot 'direct' '0.3.50' '0.3.51' 'fixture'
try {
    $first = $lease.Shared.LastRecord
    Assert-UpdateFailure { Start-UpdateSession $heartbeatRoot 'updater' '0.3.50' '0.3.51' 'fixture' } '更新ロック'
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while ($lease.Shared.LastRecord -ceq $first -and !$lease.Shared.Error -and $watch.Elapsed.TotalSeconds -lt 10) {
        Start-Sleep -Milliseconds 50
    }
    Assert-Update ($lease.Shared.LastRecord -cne $first) "Update heartbeat did not change: $($lease.Shared.Error)"
    $active = @(Get-SharedSessions $heartbeatRoot)
    Assert-Update ($active.Count -eq 1 -and $active[0].Active) 'Update heartbeat was invalid'
    $reader = [IO.File]::Open($lease.Path, 'Open', 'Read', 'ReadWrite')
    try {
        $watch.Restart()
        while (!$lease.Shared.Error -and $watch.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 50 }
        Assert-Update ([bool]$lease.Shared.Error) 'Persistent heartbeat failure was not reported'
    } finally { $reader.Dispose() }
} finally { Stop-UpdateSession $lease }
Assert-Update (!@(Get-SharedSessions $heartbeatRoot).Count -and ![IO.File]::Exists($lease.LockPath)) 'Update state survived release'
$sessionHeartbeatMs = 30000
$sessionRetryMs = 5000

# プロセスの終了待ちと再起動を模擬し、配布・検証・復旧は通常の処理で行う。
$originalWait = (Get-Command Wait-UpdateProcess).ScriptBlock
$originalWrite = (Get-Command Set-DeploymentFile).ScriptBlock
$fixture = @{}
function Get-ProductionProcesses([string]$root) {
    if ($fixture.Root -eq $root) {
        foreach ($process in @($fixture.App, $fixture.Parent)) {
            if (!$process.HasExited) { $process }
        }
    }
}
function Start-Process([string]$FilePath, [string]$WorkingDirectory) {
    Assert-Update ($FilePath -eq (Join-Path $fixture.Root 'TimeTable.exe')) 'Restart path was wrong'
    Assert-ProductionIdle $WorkingDirectory
    $fixture.Restarted = $true
}
function Wait-UpdateProcess($process, [int]$seconds, [string]$message, [scriptblock]$check) {
    & $check
    Assert-Update ([IO.File]::Exists((Join-Path $fixture.Work 'updater-ready')) -and
        @(Get-SharedSessions $fixture.Root | Where-Object { $_.Active -and $_.Status -eq 'updating' }).Count -eq 1) 'Parent/close wait was not reserved'
    if ($process.ProcessName -eq 'TimeTable') {
        Assert-Update ($process.CloseRequests -eq 1) 'TimeTable was not asked to close normally'
        if ($fixture.Cancel -and !$fixture.AppStatus) { & $originalWait $process 0 $message $check }
        if ($fixture.Cancel) {
            Write-TestFile $lease.CancelReply ''
            & $check
        }
        [IO.File]::Delete((Join-Path $fixture.Root $sessionLockName))
        if ($fixture.AppStatus) { [IO.File]::Delete($fixture.AppStatus) }
    }
    $process.HasExited = $true
}
function Set-DeploymentFile([string]$source, [string]$target, [string]$temporary, [string]$hash, [bool]$replace, [scriptblock]$beforeSwitch) {
    if ($fixture.Fail -and $beforeSwitch -and $target.EndsWith('TimeTable.exe')) { throw 'Injected updater failure' }
    if ($fixture.FailRollback -and !$beforeSwitch) { throw 'Injected updater rollback failure' }
    & $originalWrite @PSBoundParameters
}
function Initialize-Update([string]$name, [switch]$NoRunningRecord, [switch]$Remote, [switch]$BadZip) {
    $fixture.Clear()
    $fixture.Root = Join-Path $testRoot "$name/app"
    $fixture.Work = Join-Path $testRoot "$name/work"
    $fixture.App = [pscustomobject]@{ Id = 123; HasExited = $false; ProcessName = 'TimeTable'; CloseRequests = 0 }
    $fixture.App | Add-Member ScriptMethod CloseMainWindow { $this.CloseRequests++; return $true }
    $fixture.Parent = [pscustomobject]@{ Id = 124; HasExited = $false; ProcessName = 'TimeTableUpdater' }
    $fixture.AppStatus = $null
    $fixture.Cancel = $false
    $fixture.Restarted = $false
    $fixture.WrongVersion = $false
    $fixture.Fail = $false
    $fixture.FailRollback = $false
    $fixture.Protected = @('data/master.json', 'schedules/week.schedule', 'backups/original.json', 'settings.ini', 'custom.pdf')
    foreach ($file in (Get-RequiredInstalledFiles) + $fixture.Protected) { Write-TestFile (Join-Path $fixture.Root $file) 'old' }
    $hostname = if ($Remote) { 'OTHER-PC' } else { $env:COMPUTERNAME }
    Write-TestFile (Join-Path $fixture.Root $sessionLockName) ((@('123', 'TimeTable', $hostname, '') -join [char]10))
    if (!$NoRunningRecord) {
        $id = [Guid]::NewGuid().ToString()
        $now = [datetime]::UtcNow.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'")
        $fixture.AppStatus = Join-Path $fixture.Root ".timetable-status/running-$id.json"
        Write-TestFile $fixture.AppStatus (@{ schemaVersion = 1; status = 'running'; hostname = $hostname; pid = 123
            version = '0.3.50'; sessionId = $id; startedAt = $now; lastHeartbeat = $now } | ConvertTo-Json)
    }
    [IO.Directory]::CreateDirectory($fixture.Work) | Out-Null
    $fixture.Zip = Join-Path $fixture.Work 'update.zip'
    $zip = [IO.Compression.ZipFile]::Open($fixture.Zip, 'Create')
    try {
        $names = (Get-CoreReleaseFiles) + @('qpdf12.3.2/bin/qpdf.exe', 'qpdf12.3.2/bin/qpdf30.dll', 'qpdf12.3.2/license.txt')
        if ($BadZip) { $names += '.timetable-status/other.dll' }
        foreach ($file in $names) {
            $writer = [IO.StreamWriter]::new($zip.CreateEntry($file).Open())
            try { $writer.Write('new') } finally { $writer.Dispose() }
        }
    } finally { $zip.Dispose() }
}
# 実行ファイルの版情報だけを模擬し、ZIPのSHA256と置換処理は実ファイルを使う。
function Get-InstalledVersion([string]$exe) {
    if ($fixture.WrongVersion -and $exe.EndsWith('TimeTableUpdater.exe')) { return '0.4.01' }
    return '0.4.08'
}

function Invoke-TestUpdate([string]$target = '0.4.08', [string]$hash = (Get-PackageHash $fixture.Zip)) {
    Invoke-GitHubUpdate $fixture.Root $fixture.Zip $fixture.Parent.Id '0.4.00' $target $hash
}

foreach ($noRecord in @($false, $true)) {
    Initialize-Update "success-$noRecord" -NoRunningRecord:$noRecord
    Invoke-TestUpdate
    Assert-Update $fixture.Restarted 'Updater did not restart the application'
    Assert-Update (([IO.File]::ReadAllText((Join-Path $fixture.Root 'TimeTable.exe'))) -eq 'new') 'Application was not updated'
    foreach ($file in $fixture.Protected) {
        Assert-Update (([IO.File]::ReadAllText((Join-Path $fixture.Root $file))) -eq 'old') "User file overwritten: $file"
    }
}
Initialize-Update 'cancel'
$fixture.Cancel = $true
Assert-UpdateFailure { Invoke-TestUpdate } '終了がキャンセルされた'
Assert-Update (!$fixture.Restarted -and [IO.File]::Exists($fixture.AppStatus)) 'Cancelled close removed the running record'
Assert-Update (![IO.File]::Exists((Join-Path $fixture.Root $updateLockName))) 'Cancelled close retained update lock'
Initialize-Update 'cancel-old' -NoRunningRecord
$fixture.Cancel = $true
Assert-UpdateFailure { Invoke-TestUpdate } 'TimeTableが終了しなかった'
Assert-Update (![IO.File]::Exists((Join-Path $fixture.Root $updateLockName))) 'Legacy close timeout retained update lock'

Initialize-Update 'remote' -Remote
Assert-UpdateFailure { Invoke-TestUpdate } 'OTHER-PC'
Assert-Update ($fixture.App.CloseRequests -eq 0) 'Remote session caused a local close request'

Initialize-Update 'busy'
$direct = Start-UpdateSession $fixture.Root 'direct' '0.3.50' '0.3.51' 'fixture'
try { Assert-UpdateFailure { Invoke-TestUpdate } '更新ロック' }
finally { Stop-UpdateSession $direct }

Initialize-Update 'bad-zip' -BadZip
Assert-UpdateFailure { Invoke-TestUpdate } 'Forbidden ZIP entry'
Assert-Update ($fixture.App.CloseRequests -eq 0) 'Invalid ZIP caused a close request'

Initialize-Update 'unsupported-version'
Assert-UpdateFailure { Invoke-TestUpdate '0.3.51' } 'v0.4.00 以降'
Assert-UpdateFailure { Invoke-TestUpdate '0.4.00' } 'より新しい'
Assert-Update ($fixture.App.CloseRequests -eq 0) 'Invalid version caused a close request'

Initialize-Update 'bad-hash'
Assert-UpdateFailure { Invoke-TestUpdate -hash ('0' * 64) } 'SHA256'
Assert-Update ($fixture.App.CloseRequests -eq 0) 'Incorrect hash caused a close request'

Initialize-Update 'mixed-version'
$fixture.WrongVersion = $true
Assert-UpdateFailure { Invoke-TestUpdate } 'TimeTableUpdater.exe'
Assert-Update ($fixture.App.CloseRequests -eq 0) 'Mixed executable versions caused a close request'

Initialize-Update 'rollback'
$fixture.Fail = $true
Assert-UpdateFailure { Invoke-TestUpdate } '変更をロールバックしました'
Assert-Update (![IO.File]::Exists((Join-Path $fixture.Root $updateLockName))) 'Verified rollback retained update lock'
foreach ($file in Get-RequiredInstalledFiles) {
    Assert-Update (([IO.File]::ReadAllText((Join-Path $fixture.Root $file))) -eq 'old') "Rollback failed: $file"
}
Initialize-Update 'retain'
$fixture.Fail = $true
$fixture.FailRollback = $true
Assert-UpdateFailure { Invoke-TestUpdate } '自動復旧に失敗'
Assert-Update ([IO.File]::Exists((Join-Path $fixture.Root $updateLockName)) -and @(Get-SharedSessions $fixture.Root).Count -eq 1) 'Failed rollback lost the reservation'
Assert-Update ([IO.File]::Exists((Join-Path $fixture.Work 'recovery.json')) -and !$fixture.Restarted) 'Failed rollback lost recovery information or restarted'

Write-Output "$($checks.Count) updater checks passed."
if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($testRoot)) -eq $testParent -and
    [IO.Path]::GetFileName($testRoot) -match '^tu-[0-9a-f]{32}$') {
    [IO.Directory]::Delete($testRoot, $true)
}
