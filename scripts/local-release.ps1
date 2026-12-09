# 開発PCにあるQtキットを確認し、Actionsと同じ順番でビルド・検証する。
function Invoke-ReleaseCommand([string]$stage, [string]$command, [string[]]$arguments) {
    Write-Host "`n$stage"
    & $command @arguments | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "$stage に失敗しました。終了コード $LASTEXITCODE" }
}

function Get-LocalReleaseSource([string]$projectRoot) {
    $commit = git -C $projectRoot rev-parse --verify HEAD
    if ($LASTEXITCODE -ne 0 -or $commit -notmatch '^[0-9a-f]{40}$') { throw 'GitのHEADを読み取れません。' }
    $status = @(git --no-optional-locks -C $projectRoot status --porcelain)
    if ($LASTEXITCODE -ne 0) { throw 'Gitの作業ツリーを確認できません。' }
    if ($status.Count) { throw '未コミットの変更があります。GitHubにpushしたmasterと同じソースを使ってください。' }
    $remote = @(git -C $projectRoot ls-remote --exit-code origin refs/heads/master)
    if ($LASTEXITCODE -ne 0 -or $remote.Count -ne 1 -or $remote[0] -cne "$commit`trefs/heads/master") {
        throw 'HEADがoriginのmasterにpush済みであることを確認できません。接続とpushの状態を確認してください。'
    }
    return $commit
}

function Get-LocalQpdf([string]$localRoot, [string]$work, $config, [string]$configuredArchive) {
    $defaultCache = !$configuredArchive
    $archive = if ($defaultCache) { Join-Path $localRoot "qpdf-$($config.qpdfVersion)-mingw64.zip" } else { $configuredArchive }
    if (!(Test-Path -LiteralPath $archive -PathType Leaf)) {
        if (!$defaultCache) { throw "指定されたqpdf ZIPがありません。 $archive" }
        $download = Join-Path $work 'qpdf-download.zip'
        Write-Host "qpdf $($config.qpdfVersion) を取得します。 $($config.qpdfUrl)"
        Invoke-WebRequest $config.qpdfUrl -UseBasicParsing -OutFile $download -TimeoutSec 300
        if ((Get-PackageHash $download) -ne $config.qpdfSha256) { throw '取得したqpdf ZIPのSHA256がrelease-config.jsonと一致しません。' }
        [IO.File]::Move($download, $archive)
    }
    # 展開前に公式ZIPを照合し、展開が終わるまで同じ入力を保持する。
    $stream = [IO.File]::Open($archive, 'Open', 'Read', 'Read')
    try {
        if ((Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ne $config.qpdfSha256) {
            throw "qpdf ZIPのSHA256がrelease-config.jsonと一致しません。正しいMinGW版を指定してください。 $archive"
        }
        $extract = Join-Path $work 'qpdf'
        [IO.Compression.ZipFile]::ExtractToDirectory($archive, $extract)
    } finally {
        $stream.Dispose()
    }
    $qpdfRoot = Join-Path $extract "qpdf-$($config.qpdfVersion)-mingw64"
    foreach ($name in $config.qpdfRuntimeFiles) {
        if (!(Test-Path -LiteralPath (Join-Path $qpdfRoot "bin/$name") -PathType Leaf)) { throw "qpdfの配布ファイルがありません。 $name" }
    }
    return $qpdfRoot
}

function New-LocalRelease([string]$projectRoot, [string]$work, [string]$output, $settings) {
    $source = Get-LocalReleaseSource $projectRoot
    # ビルド中に作業ツリーが編集されても、ZIPは確認済みのコミットから作られる。
    $snapshot = Join-Path $work 'source.zip'
    $sourceRoot = Join-Path $work 'src'
    Invoke-ReleaseCommand '配布対象コミットの展開準備' 'git' @('-C', $projectRoot, 'archive', '--format=zip', "--output=$snapshot", $source)
    [IO.Compression.ZipFile]::ExtractToDirectory($snapshot, $sourceRoot)
    $version = Get-ReleaseVersion $sourceRoot
    $zipPath = Join-Path $output "TimeTable-v$version-win64.zip"
    if ((Test-Path -LiteralPath $zipPath) -or (Test-Path -LiteralPath "$zipPath.sha256")) {
        throw "同じバージョンのZIPまたはSHA256ファイルがあります。保存済みZIPで再配布するか、バージョンを更新してください。 $zipPath"
    }
    Write-Host "ビルド対象 v$version / $source"
    $config = Get-Content -Raw -LiteralPath (Join-Path $sourceRoot 'release-config.json') | ConvertFrom-Json
    $qtInstall = if ($settings.qtInstallRoot) { $settings.qtInstallRoot } else { 'C:/Qt' }
    $qt = Join-Path $qtInstall "$($config.qtVersion)/mingw_64"
    $mingwVersion = $config.mingwPackageVersion.Split('-')[0]
    $mingwKey = $mingwVersion.Replace('.', '')
    $mingw = Join-Path $qtInstall "Tools/mingw${mingwKey}_64/bin"
    $compiler = Join-Path $mingw 'g++.exe'
    $cmake = Join-Path $qtInstall 'Tools/CMake_64/bin/cmake.exe'
    $ctest = Join-Path $qtInstall 'Tools/CMake_64/bin/ctest.exe'
    $ninja = Join-Path $qtInstall 'Tools/Ninja/ninja.exe'
    $qmake = Join-Path $qt 'bin/qmake.exe'
    foreach ($path in @($compiler, $cmake, $ctest, $ninja, $qmake, "$qt/bin/windeployqt.exe", "$qt/lib/cmake/Qt6Pdf/Qt6PdfConfig.cmake")) {
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "依存ツールがありません。release-config.jsonに対応するQt・Qt PDF・MinGW・CMake・Ninjaを確認してください。 $path" }
    }

    $previousPath = $env:PATH
    try {
        $env:PATH = "$mingw;$qt/bin;$previousPath"
        $installedQt = & $qmake -query QT_VERSION
        if ($LASTEXITCODE -ne 0 -or $installedQt -ne $config.qtVersion) { throw "Qt $($config.qtVersion) が必要です。検出値 $installedQt" }
        $installedGcc = & $compiler -dumpfullversion
        if ($LASTEXITCODE -ne 0 -or $installedGcc -ne $mingwVersion) { throw "MinGW $mingwVersion が必要です。検出値 $installedGcc" }
        $target = & $compiler -dumpmachine
        if ($LASTEXITCODE -ne 0 -or $target -ne 'x86_64-w64-mingw32') { throw "64ビットMinGWが必要です。検出値 $target" }
        $qpdf = Get-LocalQpdf (Join-Path $projectRoot 'local') $work $config $settings.qpdfArchive
        $installedQpdf = & (Join-Path $qpdf 'bin/qpdf.exe') --version
        if ($LASTEXITCODE -ne 0 -or @($installedQpdf)[0] -ne "qpdf version $($config.qpdfVersion)") {
            throw "qpdf $($config.qpdfVersion) を実行できません。"
        }
        Write-Host "依存環境確認済み Qt $installedQt / MinGW $installedGcc / qpdf $($config.qpdfVersion)"

        $debug = Join-Path $work 'debug'
        $release = Join-Path $work 'release'
        $qtCmake = Join-Path $qt 'lib/cmake/Qt6'
        $configure = @('-S', $sourceRoot, '-G', 'Ninja', "-DQt6_DIR=$qtCmake",
            "-DCMAKE_CXX_COMPILER=$compiler", "-DCMAKE_MAKE_PROGRAM=$ninja")
        Invoke-ReleaseCommand 'Debug構成' $cmake ($configure + @('-B', $debug, '-DCMAKE_BUILD_TYPE=Debug', '-DBUILD_TESTING=ON'))
        Invoke-ReleaseCommand 'Debugビルド' $cmake @('--build', $debug, '--target', 'all', '--parallel', '2')
        Invoke-ReleaseCommand 'CTest' $ctest @('--test-dir', $debug, '--output-on-failure')
        $testLog = Join-Path $work 'releaseWorkflowTests.log'
        try {
            & (Join-Path $sourceRoot 'tests/releaseWorkflowTests.ps1') *> $testLog
            Get-Content -LiteralPath $testLog -Tail 1 | Out-Host
        } catch {
            Get-Content -LiteralPath $testLog -Tail 20 | Out-Host
            throw "リリースの安全性テストに失敗しました。 $($_.Exception.Message)"
        }
        Write-Host 'Debugビルド・CTest・リリースとデプロイの安全性テスト成功'

        Invoke-ReleaseCommand 'Release構成' $cmake ($configure + @('-B', $release, '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF'))
        Invoke-ReleaseCommand 'Releaseビルド' $cmake @('--build', $release, '--target', 'all', '--parallel', '2')
        $packageArguments = @{ BuildDirectory = $release; QtRoot = $qt; QpdfRoot = $qpdf; OutputDirectory = $output
            SourceCommit = $source }
        & (Join-Path $sourceRoot 'scripts/new-release-package.ps1') @packageArguments
        return $zipPath
    } finally {
        $env:PATH = $previousPath
    }
}
