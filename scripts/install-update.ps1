param(
    [string]$Install,
    [string]$Zip,
    [int]$UpdaterPid,
    [string]$UpdaterVersion,
    [string]$TargetVersion,
    [string]$ArchiveHash
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'release-package.ps1')
. (Join-Path $PSScriptRoot 'production-files.ps1')
. (Join-Path $PSScriptRoot 'shared-status.ps1')

function Wait-UpdateProcess($process, [int]$seconds, [string]$message, [scriptblock]$check) {
    if (!$process) { return }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while (!$process.HasExited) {
        if ($watch.Elapsed.TotalSeconds -ge $seconds) { throw $message }
        & $check
        Start-Sleep -Milliseconds 500
    }
}

function Assert-CloseNotCancelled($lease) {
    if ($lease.CancelReply -and (Get-DeploymentItem $lease.CancelReply)) {
        throw 'TimeTableで終了がキャンセルされたため、更新を中止しました。'
    }
}

function Invoke-GitHubUpdate([string]$root, [string]$zip, [int]$updaterPid, [string]$version, [string]$target, [string]$archiveHash) {
    Assert-SupportedReleaseVersion $target
    if ([version]$target -le (ConvertTo-ReleaseVersion $version)) {
        throw "Updaterの更新先には v$version より新しいバージョンが必要です。"
    }

    $work = [IO.Path]::GetDirectoryName($zip)
    $root = Get-ProductionRoot $root ''
    $rootStamp = Get-DeploymentRootStamp $root
    $processes = @(Get-ProductionProcesses $root)
    $parent = $processes | Where-Object { $_.Id -eq $updaterPid -and $_.ProcessName -eq 'TimeTableUpdater' }
    if (!$parent) { throw '起動元のUpdaterを確認できません。' }
    $apps = @($processes | Where-Object { $_.ProcessName -eq 'TimeTable' })
    if ($apps.Count -gt 1) { throw 'このPCに同じ配布先のTimeTableが複数あります。正常終了後にやり直してください。' }
    $app = if ($apps.Count) { $apps[0] }
    Assert-ProductionIdle $root $null $app $parent

    $extract = Join-Path $work 'extract'
    $package = Read-ReleaseArchive $zip $extract
    if ($package.Hash -ne $archiveHash -or ($package.Metadata -and $package.Metadata.Version -cne $target)) {
        throw '取得したZIPのSHA256またはバージョンを照合できません。'
    }
    Assert-ReleaseExecutableVersions $extract $target
    if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '確認後に配布先フォルダーが変わりました。' }
    Assert-ProductionIdle $root $null $app $parent
    $closingId = if ($app -and !$app.HasExited) {
        Get-SharedSessions $root | Where-Object { $_.Active -and $_.Status -ceq 'running' -and
            $_.Hostname -ieq $env:COMPUTERNAME -and $_.ProcessId -eq $app.Id } | Select-Object -ExpandProperty SessionId
    }
    $lease = Start-UpdateSession $root 'updater' $version $target ([IO.Path]::GetFileName($work)) $closingId
    $state = @{ KeepWork = $false }
    try {
        Assert-ProductionIdle $root $lease $app $parent
        # Updaterはこの通知を見てから終了する。更新ロックの所有者は初めからこのプロセス。
        [IO.File]::WriteAllText((Join-Path $work 'updater-ready'), 'ready')
        Wait-UpdateProcess $parent 30 'Updaterが終了しなかったため、更新を中止しました。' {
            Assert-ProductionIdle $root $lease $app $parent
        }
        Assert-ProductionIdle $root $lease $app
        Assert-CloseNotCancelled $lease
        if ($app -and !$app.HasExited -and !$app.CloseMainWindow()) {
            if (!$app.HasExited) { throw 'TimeTableに終了を要求できません。アプリを閉じてから再試行してください。' }
        }
        Wait-UpdateProcess $app 120 'TimeTableが終了しなかったため、更新を中止しました。保存確認を終えてから再試行してください。' {
            Assert-CloseNotCancelled $lease
            Assert-ProductionIdle $root $lease $app
        }
        Assert-CloseNotCancelled $lease
        # プロセスの終了だけで進まず、起動用ロックと共有状態の解放を確認する。
        Assert-ProductionIdle $root $lease
        $plan = @(New-DeploymentPlan $root $package.Files)
        Invoke-DeploymentChanges $root '' $work $plan $state $lease $rootStamp
    } finally {
        try { Stop-UpdateSession $lease -Preserve:$state.KeepWork }
        catch { throw "更新状態の解除に失敗しました。退避・復旧情報 $work / $($_.Exception.Message)" }
    }
    Start-Process -FilePath (Join-Path $root 'TimeTable.exe') -WorkingDirectory $root
}

if ($MyInvocation.InvocationName -eq '.') { return }
$work = [IO.Path]::GetDirectoryName($Zip)
try {
    Invoke-GitHubUpdate $Install $Zip $UpdaterPid $UpdaterVersion $TargetVersion $ArchiveHash
} catch {
    $message = "TimeTableの更新を完了できませんでした。`n$($_.Exception.Message)`n復旧情報 $work"
    [IO.File]::WriteAllText((Join-Path $work 'update-error.log'), $message, [Text.UTF8Encoding]::new($true))
    if (Test-Path -LiteralPath (Join-Path $work 'updater-ready')) {
        # Updater終了後の失敗はこのプロセスで知らせる。
        Add-Type -AssemblyName System.Windows.Forms
        $null = [Windows.Forms.MessageBox]::Show($message, 'TimeTable 更新エラー', 'OK', 'Warning')
    }
    exit 1
}
