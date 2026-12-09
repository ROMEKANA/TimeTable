# 共有状態の形式・時刻判定は sharedSession.cpp とそろえる。
$sessionDirectoryName = '.timetable-status'
$sessionLockName = '.timetable.lock'
$updateLockName = '.timetable-update.lock'
$sessionMaxBytes = 16384
$sessionStaleSeconds = 300
$sessionFutureSeconds = 60
$sessionHeartbeatMs = 30000
$sessionRetryMs = 5000
$sessionJsonArguments = @{ ErrorAction = 'Stop' }
if ((Get-Command ConvertFrom-Json).Parameters.ContainsKey('DateKind')) { $sessionJsonArguments.DateKind = 'String' }

function Convert-SessionTime($value) {
    $date = [datetime]::MinValue
    if ($value -is [string] -and [datetime]::TryParseExact($value,
        [string[]]@("yyyy-MM-dd'T'HH:mm:ss'Z'", "yyyy-MM-dd'T'HH:mm:ss.fff'Z'"),
        [Globalization.CultureInfo]::InvariantCulture, 'AssumeUniversal, AdjustToUniversal', [ref]$date)) {
        return $date
    }
}

function Read-SessionFile([string]$path) {
    $sharing = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
    $stream = [IO.File]::Open($path, 'Open', 'Read', $sharing)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.UTF8Encoding]::new($false, $true))
        try {
            if ($stream.Length -gt $sessionMaxBytes) { throw '共有状態ファイルが大きすぎます。' }
            return $reader.ReadToEnd()
        } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

function Get-SharedSessions([string]$root) {
    $path = Join-Path $root $sessionDirectoryName
    $directory = Get-DeploymentItem $path
    if (!$directory) { return }
    if (!$directory.PSIsContainer) { throw "共有状態フォルダーを確認できません。 $path" }
    $now = [datetime]::UtcNow
    foreach ($file in [IO.Directory]::EnumerateFileSystemEntries($path)) {
        if ([IO.Path]::GetExtension($file) -ine '.json') { continue }
        $entry = [ordered]@{ Path = $file; Active = $false; Status = ''; SessionId = ''; Hostname = ''; ProcessId = 0
            Version = ''; StartedAt = $null; LastHeartbeat = $null }
        try {
            $item = Get-DeploymentItem $file
            if (!$item) { continue }
            if ($item.PSIsContainer) { throw '状態ファイルの位置にフォルダーがあります。' }
            $json = (Read-SessionFile $file) | ConvertFrom-Json @sessionJsonArguments
            $data = [Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
            if ($json -is [pscustomobject]) {
                foreach ($property in $json.PSObject.Properties) { $data[$property.Name] = $property.Value }
            }
            $entry.Status = $data['status']
            $entry.SessionId = $data['sessionId']
            $entry.Hostname = $data['hostname']
            $entry.Version = $data['version']
            $entry.StartedAt = Convert-SessionTime $data['startedAt']
            $entry.LastHeartbeat = Convert-SessionTime $data['lastHeartbeat']
            $processId = $data['pid']
            if (($processId -is [int] -or $processId -is [long] -or $processId -is [double]) -and
                $processId -gt 0 -and $processId -le [uint32]::MaxValue -and [math]::Truncate($processId) -eq $processId) {
                $entry.ProcessId = [long]$processId
            }
            $versionPattern = '\A[0-9]+\.[0-9]+\.[0-9]+\z'
            $valid = $data['schemaVersion'] -is [ValueType] -and $data['schemaVersion'] -isnot [bool] -and $data['schemaVersion'] -eq 1 -and
                $entry.Status -is [string] -and ($entry.Status -ceq 'running' -or ($entry.Status -ceq 'updating' -and
                    $data['updateMethod'] -is [string] -and $data['updateMethod'] -cin @('direct', 'updater') -and
                    $data['targetVersion'] -is [string] -and $data['targetVersion'] -cmatch $versionPattern)) -and
                $entry.Hostname -is [string] -and ![string]::IsNullOrWhiteSpace($entry.Hostname) -and $entry.ProcessId -gt 0 -and
                $entry.Version -is [string] -and $entry.Version -cmatch $versionPattern -and
                $entry.SessionId -is [string] -and $entry.SessionId -cmatch '\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\z' -and
                $item.Name -ceq "$($entry.Status)-$($entry.SessionId).json" -and $entry.StartedAt -and $entry.LastHeartbeat -and
                $entry.StartedAt -le $entry.LastHeartbeat -and $entry.LastHeartbeat -le $now.AddSeconds($sessionFutureSeconds)
            $entry.Active = [bool]($valid -and ($now - $entry.LastHeartbeat).TotalSeconds -lt $sessionStaleSeconds)
        } catch {
            # 読込中の同期や破損を空き状態として扱わない。
        }
        [pscustomobject]$entry
    }
}

function Format-SessionConflict($record) {
    $state = if (!$record.Active) { '状態不明' } elseif ($record.Status -ceq 'running') { '起動中' } else { '更新中' }
    $detail = foreach ($name in @('Hostname', 'Version', 'StartedAt', 'LastHeartbeat')) {
        $value = $record.$name
        if ($value -is [datetime]) { $value.ToString('yyyy-MM-dd HH:mm:ss') + ' UTC' }
        elseif ($value -is [string] -and $value) { ($value -replace '[\x00-\x1f\x7f]', ' ') }
        else { '取得できません' }
    }
    return "$state / PC $($detail[0]) / バージョン $($detail[1]) / 開始 $($detail[2]) / 最終ハートビート $($detail[3]) / $($record.Path)"
}

function Get-InstanceLock([string]$root) {
    $item = Get-DeploymentItem (Join-Path $root $sessionLockName)
    if (!$item) { return }
    $owner = [pscustomobject]@{ Path = $item.FullName; Hostname = ''; ProcessId = 0L; Status = 'running'; Active = $false
        Version = ''; StartedAt = $null; LastHeartbeat = $null }
    try {
        $lines = (Read-SessionFile $item.FullName) -split '\r?\n'
        $processId = 0L
        if ($lines.Count -ge 3 -and $lines[1] -in @('TimeTable', 'TimeTable.exe') -and [long]::TryParse($lines[0], [ref]$processId)) {
            $owner.Hostname = $lines[2]
            $owner.ProcessId = $processId
        }
    } catch {}
    return $owner
}

function Write-UpdateHeartbeat($lease) {
    $item = Get-DeploymentItem $lease.Directory
    if (!$item -or !$item.PSIsContainer) { throw '共有状態フォルダーを確認できません。' }
    $prior = $lease.Shared.LastRecord
    if ($prior -and (!(Get-DeploymentItem $lease.Path) -or (Read-SessionFile $lease.Path) -cne $prior)) {
        throw 'この更新セッションの状態が変更されました。'
    }
    $lease.Record.lastHeartbeat = [datetime]::UtcNow.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'")
    $json = $lease.Record | ConvertTo-Json -Compress
    $temp = Join-Path $lease.Directory ("hb-" + [Guid]::NewGuid().ToString('N') + '.tmp')
    $created = $false
    try {
        $bytes = [Text.UTF8Encoding]::new($false).GetBytes($json)
        $stream = [IO.File]::Open($temp, 'CreateNew', 'Write', 'None')
        $created = $true
        try { $stream.Write($bytes, 0, $bytes.Length); $stream.Flush($true) } finally { $stream.Dispose() }
        if ($prior) { [IO.File]::Replace($temp, $lease.Path, [NullString]::Value) }
        else { [IO.File]::Move($temp, $lease.Path) }
        $created = $false
        $lease.Shared.LastRecord = $json
    } finally { if ($created) { [IO.File]::Delete($temp) } }
}

function Start-UpdateSession([string]$root, [string]$method, [string]$version, [string]$targetVersion, [string]$transaction, [string]$closingSessionId) {
    $id = [Guid]::NewGuid().ToString()
    $directory = Join-Path $root $sessionDirectoryName
    $hostname = $env:COMPUTERNAME
    if ([string]::IsNullOrWhiteSpace($hostname)) { throw 'PC名を取得できません。' }
    $timestamp = [datetime]::UtcNow.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'")
    $lease = @{
        Directory = $directory; Path = (Join-Path $directory "updating-$id.json")
        LockPath = (Join-Path $root $updateLockName); Lock = $null; Marker = ''; Worker = $null; Invocation = $null; CancelReply = ''
        Signal = [Threading.ManualResetEventSlim]::new($false)
        Shared = [hashtable]::Synchronized(@{ LastRecord = ''; Error = '' })
        Record = [ordered]@{ schemaVersion = 1; status = 'updating'; hostname = $hostname; pid = $PID
            version = $version; sessionId = $id; startedAt = $timestamp; lastHeartbeat = $timestamp
            updateMethod = $method; targetVersion = $targetVersion }
    }
    if ($closingSessionId) {
        if ($closingSessionId -cnotmatch '\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\z') {
            throw '終了対象のセッションIDを確認できません。'
        }
        $lease.Record.closingSessionId = $closingSessionId
        $lease.CancelReply = Join-Path $directory "cancel-$id.ack"
    }
    try {
        try { $lease.Lock = [IO.File]::Open($lease.LockPath, 'CreateNew', 'Write', 'Read') }
        catch { throw "更新ロックを作成できません。 $($lease.LockPath) / $($_.Exception.Message)" }
        $marker = "TimeTable $method $transaction`n$hostname`n$PID`n$version`n$id"
        $bytes = [Text.Encoding]::UTF8.GetBytes($marker)
        $lease.Lock.Write($bytes, 0, $bytes.Length)
        $lease.Lock.Flush($true)
        $lease.Marker = $marker
        $null = Get-DeploymentItem $directory
        [IO.Directory]::CreateDirectory($directory) | Out-Null
        Write-UpdateHeartbeat $lease

        # 大きなファイルのハッシュ計算や復旧中も、同じプロセス内の別の実行空間で生存を記録する。
        $scriptPath = ${function:Write-UpdateHeartbeat}.File
        $fileOperations = ${function:Get-DeploymentItem}.File
        $lease.Worker = [powershell]::Create()
        $null = $lease.Worker.AddScript({
            param($statusScript, $fileScript, $lease, $heartbeatMs, $retryMs)
            $ErrorActionPreference = 'Stop'
            try {
                . $statusScript
                . $fileScript
                $failures = 0
                $delay = $heartbeatMs
                while (!$lease.Signal.Wait($delay)) {
                    try {
                        Write-UpdateHeartbeat $lease
                        $failures = 0
                        $delay = $heartbeatMs
                    } catch {
                        $delay = $retryMs
                        if (++$failures -ge 3) { $lease.Shared.Error = $_.Exception.Message }
                    }
                }
            } catch { $lease.Shared.Error = $_.Exception.Message }
        }).AddArgument($scriptPath).AddArgument($fileOperations).AddArgument($lease).AddArgument($sessionHeartbeatMs).AddArgument($sessionRetryMs)
        $lease.Invocation = $lease.Worker.BeginInvoke()
        return $lease
    } catch {
        Stop-UpdateSession $lease
        throw
    }
}

function Stop-UpdateSession($lease, [switch]$Preserve) {
    if ($lease.Worker) {
        $lease.Signal.Set()
        try { if ($lease.Invocation) { $null = $lease.Worker.EndInvoke($lease.Invocation) } }
        finally { $lease.Worker.Dispose() }
    }
    $lease.Signal.Dispose()
    if (!$lease.Lock) { return }
    try {
        if (!$Preserve -and $lease.Shared.LastRecord) {
            $item = Get-DeploymentItem $lease.Path
            if (!$item -or (Read-SessionFile $lease.Path) -cne $lease.Shared.LastRecord) {
                throw "更新状態が変更されたため、更新ロックを保持します。 $($lease.Path)"
            }
            if ($lease.CancelReply -and (Get-DeploymentItem $lease.CancelReply)) { [IO.File]::Delete($lease.CancelReply) }
            [IO.File]::Delete($lease.Path)
        }
    } finally { $lease.Lock.Dispose() }
    if (!$Preserve) {
        if ((Read-SessionFile $lease.LockPath) -cne $lease.Marker) {
            throw "更新ロックの内容が変更されています。 $($lease.LockPath)"
        }
        [IO.File]::Delete($lease.LockPath)
    }
}
