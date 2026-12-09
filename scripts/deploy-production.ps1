param(
    [switch]$DryRun,
    [switch]$SavedZip,
    [string]$ZipPath,
    [switch]$PackageOnly,
    [string]$SettingsPath = (Join-Path $PSScriptRoot '../local/deploy.local.json')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'release-package.ps1')
. (Join-Path $PSScriptRoot 'production-files.ps1')
. (Join-Path $PSScriptRoot 'shared-status.ps1')
. (Join-Path $PSScriptRoot 'local-release.ps1')

function Select-SavedZip([string]$releases) {
    $archives = @(Get-ChildItem -LiteralPath $releases -File -Filter 'TimeTable-v*-win64.zip' | Sort-Object LastWriteTime -Descending)
    if (!$archives.Count) { throw "保存済みZIPがありません。 $releases" }
    for ($i = 0; $i -lt $archives.Count; $i++) { Write-Host "$($i + 1). $($archives[$i].Name)" }
    $answer = Read-Host '再配布するZIPの番号を選んでください（Enterで中止）'
    if (!$answer) { return }
    $number = 0
    if (![int]::TryParse($answer, [ref]$number) -or $number -lt 1 -or $number -gt $archives.Count) { throw '一覧の番号を指定してください。' }
    return $archives[$number - 1].Name
}

function Confirm-DeploymentVersion([version]$version, [version]$installed) {
    if ($installed -and $version -ge $installed) { return $true }
    $message = if ($installed) {
        "v$installed から v$version へダウングレードします。新しいバージョンで保存したデータを読み込めない可能性があります。利用者データは現在の状態で保持します。続行しますか？"
    } else {
        "現在の本番バージョンをファイルから取得できません。v$version が旧版の場合はデータ形式に互換性がない可能性があります。現在の版を確認したうえで続行してください。"
    }
    Add-Type -AssemblyName System.Windows.Forms
    return [Windows.Forms.MessageBox]::Show($message, 'TimeTable バージョン確認', 'YesNo', 'Warning', 'Button2') -eq 'Yes'
}

function Invoke-ProductionDeployment([string]$root, [string]$projectRoot, [string]$work, [string]$zipPath, [string]$rootStamp, [switch]$DryRun, [hashtable]$state) {
    if ((Get-DeploymentRootStamp $root) -cne $rootStamp) { throw '開始時から配布先フォルダーが変わりました。' }
    if ([IO.Path]::GetFileName($zipPath) -notmatch '^TimeTable-v([0-9]+\.[0-9]+\.[0-9]+)-win64\.zip$') {
        throw "配布ZIP名が不正です。 $zipPath"
    }
    $version = [version]$Matches[1]
    $package = Read-ReleaseArchive $zipPath (Join-Path $work 'extract') (Get-RequiredInstalledFiles) -Legacy -CheckChecksum
    $exe = Join-Path $work 'extract/TimeTable.exe'
    $exeVersion = Get-InstalledVersion $exe
    if (($exeVersion -and $exeVersion -ne $version) -or ($package.Metadata -and ([version]$package.Metadata.Version -ne $version -or !$package.ChecksumVerified))) {
        throw 'ZIP名・バージョン情報・SHA256ファイルを照合できません。元の配布ZIP一式を確認してください。'
    }
    $installed = Get-InstalledVersion (Join-Path $root 'TimeTable.exe')
    $plan = @(New-DeploymentPlan $root $package.Files)
    $add = @($plan | Where-Object { !$_.Before })
    $overwrite = @($plan | Where-Object { $_.Before -and $_.Before -ne $_.Hash })
    $skip = $plan.Count - $add.Count - $overwrite.Count

    Write-Host "`n本番のバージョン  $(if ($installed) { "v$installed" } else { '取得できません（旧版など）' })"
    Write-Host "配布するバージョン  v$version"
    if ($package.Metadata) {
        Write-Host "配布対象のGitコミット  $($package.Metadata.Commit)"
        if ($package.Metadata.Dirty) { Write-Warning 'このZIPは表示されたHEADに加え、未コミットの変更を含みます。' }
    } else {
        Write-Host '配布対象のGitコミット  ZIPに記録なし'
    }
    Write-Host "配布先  $root`nZIP  $zipPath`nSHA256  $($package.Hash)"
    if (!$package.ChecksumVerified) { Write-Warning '旧ZIPのSHA256ファイルがありません。自分で保管した出所の確かなZIPを使用してください。' }
    if ($package.LegacyExtras) { Write-Host "旧ZIPの既知の開発用ファイル $($package.LegacyExtras) 件は配布対象外です。" }
    Write-Host "新規追加 $($add.Count) 件"
    foreach ($item in $add) { Write-Host "  $($item.Path)" }
    Write-Host "上書き $($overwrite.Count) 件"
    foreach ($item in $overwrite) { Write-Host "  $($item.Path)" }
    Write-Host "変更なし $skip 件"
    if ($installed -and $version -lt $installed) { Write-Warning 'ダウングレードです。現行の利用者データを旧版で読み込めるか確認してください。' }
    if ($version -lt [version]'0.3.50') {
        Write-Warning 'この旧版は共有起動状態とハートビートに対応していません。別PCで使用する前に終了と同期を確認してください。'
    }
    if ($DryRun) {
        try { Assert-ProductionIdle $root }
        catch { Write-Warning "現在は配布できません。`n$($_.Exception.Message)" }
        Write-Host 'Google Driveの同期には遅れがあり、表示から別PCの終了は確定できません。'
        Write-Host 'ドライラン完了。配布先への書き込み、置換、更新ロックの作成は0件です。'
        return
    }
    if ($skip -eq $plan.Count) {
        Write-Host "書き込み不要。更新0件 / スキップ $skip 件。"
        return
    }
    try { Assert-ProductionIdle $root }
    catch {
        throw "本番への反映を中止しました。稼働・更新状態を確認し、終了と同期の後に保存済みZIPで再配布できます。`n$zipPath`n$($_.Exception.Message)"
    }
    if (!(Confirm-DeploymentVersion $version $installed)) {
        Write-Host 'バージョン確認で中止しました。更新0件。'
        return
    }
    # 入力待ちを挟まず、ロックを取る直前に配布先・ZIP・稼働状態を照合する。
    $null = Get-ProductionRoot $root $projectRoot
    if ((Get-DeploymentRootStamp $root) -cne $rootStamp -or (Get-PackageHash $zipPath) -ne $package.Hash) {
        throw '確認後に配布先フォルダーまたはZIPが変わりました。'
    }
    Assert-ProductionIdle $root
    $lease = Start-UpdateSession $root 'direct' (Get-ReleaseVersion $projectRoot) $version.ToString() ([IO.Path]::GetFileName($work))
    try {
        Invoke-DeploymentChanges $root $projectRoot $work $plan $state $lease $rootStamp
    } finally {
        try { Stop-UpdateSession $lease -Preserve:$state.KeepWork }
        catch {
            $state.KeepWork = $true
            throw "更新状態の解除を確認できません。配布先 $root / 復旧情報 $work / $($_.Exception.Message)"
        }
    }
    Write-Host "書き込み・SHA256検証成功。更新 $($add.Count + $overwrite.Count) 件 / スキップ $skip 件。"
    Write-Host '開発PCでの反映が完了しました。Google Driveの同期完了を両方のPCで確認後、塾側でTimeTableを起動してください。'
}

# テストでは関数を同じ入口から呼び出せるようにする。通常実行時だけ設定の読み込みに進む。
if ($MyInvocation.InvocationName -eq '.') { return }
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$releases = Join-Path $projectRoot 'releases'
$localRoot = Join-Path $projectRoot 'local'
$work = $null
$buildLock = $null
$state = @{ KeepWork = $false }
$result = 0
try {
    if ($PackageOnly -and ($SavedZip -or $ZipPath -or $DryRun)) { throw 'ZIP作成専用モードと他のモードは同時に指定できません。' }
    if ($ZipPath) { $SavedZip = $true }
    $settings = @{ productionPath = ''; qtInstallRoot = ''; qpdfArchive = '' }
    if (Test-Path -LiteralPath $SettingsPath -PathType Leaf) {
        $json = [IO.File]::ReadAllText($SettingsPath) | ConvertFrom-Json
        foreach ($key in @($settings.Keys)) {
            if ($json -and $json.PSObject.Properties[$key]) {
                if ($json.$key -isnot [string]) { throw "設定 $key には文字列を指定してください。" }
                $settings[$key] = $json.$key
            }
        }
    }
    if (!$PackageOnly) {
        if (!$settings.productionPath) { throw "設定ファイル $SettingsPath に productionPath を指定してください。設定例はREADME.mdの「本番パスの初期設定」にあります。" }
        $production = Get-ProductionRoot $settings.productionPath $projectRoot
        $productionStamp = Get-DeploymentRootStamp $production
        Write-Host "配布先  $production"
        if (!$DryRun) {
            Write-Host '通常の更新は安全確認後に自動反映します。両方のPCで先行同期を完了させ、作業中は本番アプリを起動しないでください。'
        }
        try { Assert-ProductionIdle $production }
        catch { Write-Warning "現在の本番状態です。ローカルのZIP作成は続行できます。`n$($_.Exception.Message)" }
    }
    if ($SavedZip) {
        if (!$ZipPath) { $ZipPath = Select-SavedZip $releases }
        if (!$ZipPath) { Write-Host 'キャンセルしました。'; exit 0 }
        if ($ZipPath -notmatch '^TimeTable-v[0-9]+\.[0-9]+\.[0-9]+-win64\.zip$') { throw 'releases内のZIPのファイル名だけを指定してください。' }
        $zip = Join-Path $releases $ZipPath
        $archive = Get-DeploymentItem $zip
        if (!$archive -or $archive.PSIsContainer) { throw "保存済みZIPが見つかりません。 $zip" }
        Write-Host '保存済みZIPを検証します。'
    }

    $workRoot = Join-Path $localRoot 'deploy-work'
    # ローカル作業場所やZIP保管先がリンクで同期先を指している場合は書き込まない。
    foreach ($directory in @($localRoot, $workRoot, $releases)) { $null = Get-DeploymentItem $directory }
    [IO.Directory]::CreateDirectory($workRoot) | Out-Null
    $work = Join-Path $workRoot ([Guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($work) | Out-Null
    if (!$SavedZip) {
        try {
            $buildLock = [IO.File]::Open((Join-Path $localRoot 'deploy-build.lock'), 'OpenOrCreate', 'Write', 'None')
        } catch {
            throw "この開発フォルダーでのビルドが使用中、または作業フォルダーに書き込めません。 $($_.Exception.Message)"
        }
        $output = if ($DryRun) { Join-Path $work 'releases' } else { $releases }
        $zip = New-LocalRelease $projectRoot $work $output $settings
        $buildLock.Dispose()
        $buildLock = $null
    }
    if (!$PackageOnly) { Invoke-ProductionDeployment $production $projectRoot $work $zip -rootStamp $productionStamp -DryRun:$DryRun -state $state }
    if ($DryRun -and !$SavedZip) { Write-Host 'ドライラン用の一時ZIPは作業終了時に片付けます。' }
} catch {
    Write-Host "`n処理失敗  $($_.Exception.Message)" -ForegroundColor Red
    $result = 1
} finally {
    if ($buildLock) { $buildLock.Dispose() }
    if ($work -and !$state.KeepWork) {
        # 削除するのは、この実行で作った開発PC側の作業フォルダーだけ。
        $resolvedWork = [IO.Path]::GetFullPath($work)
        $expectedParent = [IO.Path]::GetFullPath((Join-Path $localRoot 'deploy-work'))
        if ([IO.Path]::GetDirectoryName($resolvedWork) -eq $expectedParent -and [IO.Path]::GetFileName($resolvedWork) -match '^[0-9a-f]{32}$') {
            try {
                foreach ($directory in @($localRoot, $expectedParent, $resolvedWork)) { $null = Get-DeploymentItem $directory }
                [IO.Directory]::Delete($resolvedWork, $true)
            } catch {
                Write-Warning "作業ファイルを片付けられません。 $resolvedWork / $($_.Exception.Message)"
            }
        }
    }
}
exit $result
