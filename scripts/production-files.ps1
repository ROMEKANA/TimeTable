# 本番フォルダーの既存ファイルを検査し、ハッシュが異なる配布物だけを置き換える。
# Windowsに登録されたフォルダーマウントかどうかを、読み取り専用の照会で確認する。
function Get-DeploymentMountVolume([string]$path) {
    $PSNativeCommandUseErrorActionPreference = $false
    $mountvol = Join-Path $env:SystemRoot 'System32/mountvol.exe'
    $volume = (& $mountvol ($path.TrimEnd('\') + '\') /L 2>$null | Out-String).Trim()
    if ($LASTEXITCODE -eq 0 -and $volume -match '^\\\\\?\\Volume\{[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\}\\$') {
        return $volume
    }
}

function Get-DeploymentItem([string]$path, [switch]$AllowVolumeMount) {
    try {
        $item = Get-Item -LiteralPath $path -Force -ErrorAction Stop
    } catch [Management.Automation.ItemNotFoundException] {
        return
    }
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        if (!$AllowVolumeMount -or !$item.PSIsContainer -or !(Get-DeploymentMountVolume $path)) {
            throw "配布先に通常のリンクまたは確認できない再解析ポイントがあります。 $path"
        }
    }
    return $item
}

function Get-ProductionRoot([string]$path, [string]$projectRoot) {
    if ($path -notmatch '^[a-z]:[\\/]' -or $path -match '[~*?]' -or $path -match '(?:^|[\\/])\.{1,2}(?:[\\/]|$)|[ .](?:[\\/]|$)') {
        throw '配布先にはドライブ名から始まる実フォルダーの絶対パスを指定してください。'
    }
    $root = [IO.Path]::GetFullPath($path).TrimEnd('\')
    if ($projectRoot.StartsWith("$root\", [StringComparison]::OrdinalIgnoreCase)) {
        throw "開発フォルダーを含むフォルダーには配布できません。 $root"
    }
    $forbiddenRoots = @($projectRoot)
    if ($env:LOCALAPPDATA) { $forbiddenRoots += (Join-Path $env:LOCALAPPDATA 'TimeTable') }
    foreach ($forbiddenRoot in $forbiddenRoots) {
        if ($forbiddenRoot -and ($root -eq $forbiddenRoot -or $root.StartsWith("$forbiddenRoot\", [StringComparison]::OrdinalIgnoreCase))) {
            throw "開発フォルダーまたは端末設定フォルダーには配布できません。 $root"
        }
    }
    if ($root -match '^[a-z]:$') { throw 'ドライブ直下には配布できません。' }
    for ($parent = [IO.DirectoryInfo]::new($root); $null -ne $parent.Parent; $parent = $parent.Parent) {
        # Google Driveなどのフォルダーマウントは、配布先の親にある場合だけ許可する。
        $folder = Get-DeploymentItem $parent.FullName -AllowVolumeMount:($parent.FullName -ne $root)
        if (!$folder -or !$folder.PSIsContainer) { throw "配布先フォルダーがありません。 $($parent.FullName)" }
        foreach ($marker in @('.git', 'CMakeLists.txt', 'CMakeCache.txt', 'build.ninja')) {
            if (Test-Path -LiteralPath (Join-Path $parent.FullName $marker)) { throw "開発用フォルダーには配布できません。 $($parent.FullName)" }
        }
    }
    foreach ($name in (Get-RequiredInstalledFiles)) {
        $item = Get-DeploymentTarget $root $name
        if (!$item -or $item.Length -eq 0) { throw "TimeTableのインストール先として確認できません。必須ファイル $name がありません。 $root" }
    }
    return $root
}

function Get-DeploymentTarget([string]$root, [string]$relative) {
    # ZIPの検査と別に、書き込み先と途中のフォルダーに対して同じ制限を適用する。
    if ((Get-ReleasePathKind $relative) -ne 'Payload') { throw "配布対象外のパスです。 $relative" }
    $parts = $relative.Split('/')
    $path = $root
    for ($i = 0; $i -lt $parts.Count; $i++) {
        $path = Join-Path $path $parts[$i]
        $item = Get-DeploymentItem $path
        if (!$item) { return }
        if ($item.PSIsContainer -ne ($i -lt $parts.Count - 1)) { throw "配布先のファイルとフォルダーが衝突しています。 $path" }
    }
    return $item
}

function Get-ProductionProcesses([string]$root) {
    foreach ($process in (Get-Process -Name TimeTable, TimeTableUpdater -ErrorAction SilentlyContinue)) {
        $processPath = $process.Path
        if (!$processPath -and !$process.HasExited) { throw "TimeTableの実行場所を確認できません。 PID $($process.Id)" }
        if ($processPath -and [IO.Path]::GetDirectoryName($processPath) -eq $root) { $process }
    }
}

function Assert-ProductionIdle([string]$root, $lease, $closingApp, $parentUpdater) {
    $notes = [Collections.Generic.List[string]]::new()
    # 同じPCの既知のTimeTableだけを、Updaterの正常終了待ちの間に限って許可する。
    $closingId = if ($closingApp -and !$closingApp.HasExited) { $closingApp.Id } else { 0 }
    $parentId = if ($parentUpdater -and !$parentUpdater.HasExited) { $parentUpdater.Id } else { 0 }
    $lock = Get-InstanceLock $root
    if ($lock -and !($closingId -and $lock.Hostname -ieq $env:COMPUTERNAME -and $lock.ProcessId -eq $closingId)) {
        $notes.Add("起動用ロック: $(Format-SessionConflict $lock)")
    }
    $marker = Get-DeploymentItem (Join-Path $root $updateLockName)
    if (!$lease -and $marker) { $notes.Add("更新ロックを作成できません。 $($marker.FullName)") }
    if ($lease -and (!$marker -or (Read-SessionFile $lease.LockPath) -cne $lease.Marker -or $lease.Shared.Error)) {
        $notes.Add("自分の更新状態を維持できません。 $($lease.Shared.Error)")
    }
    $sawOwnSession = $false
    $sawClosingApp = $false
    foreach ($record in (Get-SharedSessions $root)) {
        if ($lease -and $record.Path -ceq $lease.Path -and $record.Active -and $record.SessionId -ceq $lease.Record.sessionId -and
            $record.ProcessId -eq $PID -and $record.Hostname -ieq $env:COMPUTERNAME) {
            $sawOwnSession = $true
            continue
        }
        if ($closingId -and !$sawClosingApp -and $record.Active -and $record.Status -ceq 'running' -and
            $record.Hostname -ieq $env:COMPUTERNAME -and $record.ProcessId -eq $closingId) {
            $sawClosingApp = $true
            continue
        }
        $notes.Add((Format-SessionConflict $record))
    }
    if ($lease -and !$sawOwnSession) { $notes.Add("自分の更新状態を確認できません。 $($lease.Path)") }
    foreach ($process in (Get-ProductionProcesses $root)) {
        if ($process.Id -ne $closingId -and $process.Id -ne $parentId -and !$process.HasExited) {
            $notes.Add("このPCで $($process.ProcessName) が起動中です。 PID $($process.Id)")
        }
    }
    if ($notes.Count) {
        throw ($notes -join [Environment]::NewLine)
    }
}

# 同じパスの別フォルダーや、配布先の親にあるDriveマウントの差し替えを検出する。
function Get-DeploymentRootStamp([string]$root) {
    $item = Get-DeploymentItem $root
    if (!$item -or !$item.PSIsContainer) { throw "配布先を確認できません。 $root" }
    $stamp = @($item.CreationTimeUtc.Ticks)
    for ($parent = $item.Parent; $parent -and $parent.Parent; $parent = $parent.Parent) {
        $ancestor = Get-DeploymentItem $parent.FullName -AllowVolumeMount
        if (!$ancestor -or !$ancestor.PSIsContainer) { throw "配布先の親を確認できません。 $($parent.FullName)" }
        if ($ancestor.Attributes -band [IO.FileAttributes]::ReparsePoint) { $stamp += Get-DeploymentMountVolume $parent.FullName }
    }
    return $stamp -join '|'
}

function Get-InstalledVersion([string]$exe) {
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($exe)
    if ($info.ProductName -eq 'TimeTable' -and $info.ProductVersion -cmatch "\A$releaseVersionPattern\z") {
        try { $null = ConvertTo-ReleaseVersion $info.ProductVersion } catch { return }
        return $info.ProductVersion
    }
}

# ZIPの改名や実行ファイルの混在を検出するため、両方の製品バージョンを照合する。
function Assert-ReleaseExecutableVersions([string]$extract, [string]$version) {
    foreach ($name in @('TimeTable.exe', 'TimeTableUpdater.exe')) {
        if ((Get-InstalledVersion (Join-Path $extract $name)) -cne $version) {
            throw "ZIPのバージョンと $name の製品バージョンが一致しません。 v$version"
        }
    }
}

function New-DeploymentPlan([string]$root, $files) {
    foreach ($file in ($files | Sort-Object @{ Expression = { $_.Path -ieq 'TimeTable.exe' } }, Path)) {
        $target = Get-DeploymentTarget $root $file.Path
        $before = if ($target) { Get-PackageHash $target.FullName }
        [pscustomobject]@{ Path = $file.Path; Hash = $file.Hash; Before = $before }
    }
}

# 置き換え前に同じドライブへ書き込み、コピーとSHA256照合に成功したファイルを切り替える。
function Set-DeploymentFile([string]$source, [string]$target, [string]$temporary, [string]$hash, [bool]$replace, [scriptblock]$beforeSwitch) {
    $input = [IO.File]::OpenRead($source)
    try {
        $output = [IO.File]::Open($temporary, 'CreateNew', 'Write', 'None')
        try { $input.CopyTo($output); $output.Flush($true) } finally { $output.Dispose() }
    } finally {
        $input.Dispose()
    }
    if ((Get-PackageHash $temporary) -ne $hash) { throw "一時ファイルのSHA256が一致しません。 $target" }
    if ($beforeSwitch) { & $beforeSwitch }
    if ($replace) {
        [IO.File]::Replace($temporary, $target, [NullString]::Value)
    } else {
        [IO.File]::Move($temporary, $target)
    }
}

function Invoke-DeploymentChanges([string]$root, [string]$projectRoot, [string]$work, $plan, [hashtable]$state, $lease, [string]$rootStamp) {
    $changes = @($plan | Where-Object { $_.Before -ne $_.Hash })
    $transaction = [IO.Path]::GetFileName($work)
    $temporary = Join-Path $root ".timetable-deploy-$transaction.tmp"
    $backup = Join-Path $work 'original-app'
    $journal = Join-Path $work 'recovery.json'
    $attempted = [Collections.Generic.List[object]]::new()
    $created = [Collections.Generic.List[string]]::new()
    $missing = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    try {
        $null = Get-ProductionRoot $root $projectRoot
        if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '確認後に配布先フォルダーが変わりました。' }
        Assert-ProductionIdle $root $lease

        # 承認済みの比較結果を再確認し、上書き対象をすべて退避してから更新を始める。
        foreach ($item in $plan) {
            $existing = Get-DeploymentTarget $root $item.Path
            $current = if ($existing) { Get-PackageHash $existing.FullName }
            if ($current -ne $item.Before) { throw "比較後に配布先の内容が変わりました。再度確認してください。 $($item.Path)" }
            if ($item.Before -eq $item.Hash) { continue }
            if ($existing) {
                $probe = [IO.File]::Open($existing.FullName, 'Open', 'ReadWrite', 'None')
                $probe.Dispose()
                $old = Join-Path $backup $item.Path
                [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($old)) | Out-Null
                [IO.File]::Copy($existing.FullName, $old)
                if ((Get-PackageHash $old) -ne $item.Before) { throw "バックアップのSHA256が一致しません。 $old" }
            } else {
                $parent = [IO.Path]::GetDirectoryName((Join-Path $root $item.Path))
                while (!(Get-DeploymentItem $parent)) {
                    $null = $missing.Add($parent)
                    $parent = [IO.Path]::GetDirectoryName($parent)
                }
            }
        }
        # 異常終了でも元のSHA256・更新後のSHA256・新規追加・退避場所を確認できる。
        $directories = @($missing | Sort-Object Length)
        $record = @{ Target = $root; Backup = $backup; TemporaryFile = $temporary; Files = $changes; NewDirectories = $directories }
        [IO.File]::WriteAllText($journal, ($record | ConvertTo-Json -Depth 4))
        $journalStream = [IO.File]::Open($journal, 'Open', 'Write', 'Read')
        try { $journalStream.Flush($true) } finally { $journalStream.Dispose() }
        $state.KeepWork = $true
        Write-Host "更新前の確認・退避完了。復旧情報 $journal"
        if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '退避中に配布先フォルダーが変わりました。' }
        Assert-ProductionIdle $root $lease

        foreach ($directory in $directories) {
            if (Get-DeploymentItem $directory) { throw "比較後に配布先のフォルダーが追加されました。 $directory" }
            [IO.Directory]::CreateDirectory($directory) | Out-Null
            $created.Add($directory)
        }
        foreach ($item in $changes) {
            Assert-ProductionIdle $root $lease
            $target = Join-Path $root $item.Path
            $existing = Get-DeploymentTarget $root $item.Path
            $current = if ($existing) { Get-PackageHash $target }
            if ($current -ne $item.Before) { throw "更新直前に配布先の内容が変わりました。 $target" }
            $attempted.Add($item)
            Set-DeploymentFile (Join-Path "$work/extract" $item.Path) $target $temporary $item.Hash ([bool]$item.Before) {
                if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '更新直前に配布先フォルダーが変わりました。' }
                Assert-ProductionIdle $root $lease
                $existing = Get-DeploymentTarget $root $item.Path
                $current = if ($existing) { Get-PackageHash $target }
                if ($current -ne $item.Before) { throw "更新直前に配布先の内容が変わりました。 $target" }
            }
        }
        foreach ($item in $plan) {
            $existing = Get-DeploymentTarget $root $item.Path
            if (!$existing -or (Get-PackageHash $existing.FullName) -ne $item.Hash) { throw "更新後のSHA256が一致しません。 $($item.Path)" }
        }
        Assert-ProductionIdle $root $lease
        $state.KeepWork = $false
    } catch {
        $failure = $_.Exception.Message
        $rollbackErrors = [Collections.Generic.List[string]]::new()
        if ($attempted.Count -or $created.Count) {
            try {
                if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '配布先フォルダーが更新開始時と異なります。' }
            } catch {
                $state.KeepWork = $true
                throw "配布先を確認できず、自動復旧に失敗しました。$failure`n更新ロックを保持します。復旧情報 $journal / 退避先 $backup"
            }
        }
        # 一時ファイルを片付け、試行済みの置換だけを逆順で元に戻す。
        # 比較・退避中の失敗では、この処理でまだ一時ファイルは作っていない。
        if ($attempted.Count) {
            try { [IO.File]::Delete($temporary) } catch { $rollbackErrors.Add($_.Exception.Message) }
        }
        for ($i = $attempted.Count - 1; $i -ge 0; $i--) {
            $item = $attempted[$i]
            try {
                $target = Join-Path $root $item.Path
                $existing = Get-DeploymentTarget $root $item.Path
                $current = if ($existing) { Get-PackageHash $target }
                if ($current -eq $item.Before) { continue }
                if ($existing -and $current -ne $item.Hash) { throw '配布時に記録したSHA256と異なります。手動で確認してください。' }
                if ($item.Before) {
                    # 置換エラーで旧ファイル名が失われた場合も、検証済みの退避から戻す。
                    Set-DeploymentFile (Join-Path $backup $item.Path) $target $temporary $item.Before ([bool]$existing)
                    if ((Get-PackageHash $target) -ne $item.Before) { throw '復元後のSHA256が一致しません。' }
                } else {
                    [IO.File]::Delete($target)
                    if (Get-DeploymentItem $target) { throw '新規ファイルの取り消しを確認できません。' }
                }
            } catch {
                $rollbackErrors.Add("$($item.Path) / $($_.Exception.Message)")
                try { [IO.File]::Delete($temporary) } catch { $rollbackErrors.Add($_.Exception.Message) }
            }
        }
        for ($i = $created.Count - 1; $i -ge 0; $i--) {
            try { [IO.Directory]::Delete($created[$i], $false) } catch { $rollbackErrors.Add($_.Exception.Message) }
        }
        $state.KeepWork = $rollbackErrors.Count -gt 0
        if ($state.KeepWork) {
            throw "更新と自動復旧に失敗しました。$failure`n$($rollbackErrors -join "`n")`n更新ロックを保持します。復旧情報 $journal / 退避先 $backup"
        }
        if ($attempted.Count -or $created.Count) { throw "更新失敗。変更をロールバックしました。 $failure" }
        throw "更新前に中止しました。アプリ配布ファイルの変更は0件です。 $failure"
    }
}
