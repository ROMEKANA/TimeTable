# Actionsとローカル配布で、バージョン・ZIPのパス・配布対象の判定を共有する。
# PowerShell 7の端末からBATを開く場合も、Windows PowerShell自身のハッシュ用モジュールを使う。
if ($PSVersionTable.PSEdition -eq 'Desktop') {
    Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Utility') -ErrorAction Stop
}
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

# 配布名と表示には原文を使い、順序の比較にだけ数値型を使う。
$releaseVersionPattern = '(?:0|[1-9][0-9]{0,4})\.(?:0|[1-9][0-9]{0,4})\.(?:[0-9]{1,2}|[1-9][0-9]{2,4})'
$minimumReleaseVersion = [version]'0.4.00'

function ConvertTo-ReleaseVersion([string]$text) {
    if ($text -cnotmatch "\A$releaseVersionPattern\z") { throw "Invalid release version: $text" }
    $number = [version]$text
    if ($number.Major -gt 65535 -or $number.Minor -gt 65535 -or $number.Build -gt 65535) {
        throw 'Each project version component must be at most 65535.'
    }
    return $number
}

function Assert-SupportedReleaseVersion([string]$text) {
    $number = ConvertTo-ReleaseVersion $text
    if ($number -lt $minimumReleaseVersion) {
        throw "v$text は配布対象外です。v0.4.00 以降の配布ZIPを使用してください。"
    }
}

function Get-ReleaseVersion([string]$projectRoot) {
    $source = [IO.File]::ReadAllText((Join-Path $projectRoot 'CMakeLists.txt'))
    $matches = [regex]::Matches($source, '(?m)^\s*project\(TimeTable VERSION ([0-9.]+) LANGUAGES CXX\)\s*$')
    if ($matches.Count -ne 1) { throw 'Project version not found or invalid in CMakeLists.txt (expected x.y.z).' }
    $text = $matches[0].Groups[1].Value
    $null = ConvertTo-ReleaseVersion $text
    return $text
}

function Get-ReleaseArchiveVersion([string]$name) {
    if ($name -cnotmatch '\ATimeTable-v([0-9.]+)-win64\.zip\z') { throw "配布ZIP名が不正です。 $name" }
    $text = $Matches[1]
    Assert-SupportedReleaseVersion $text
    return $text
}

function Get-PackageHash([string]$path) {
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

function Get-ReleasePathKind([string]$path, [switch]$Directory) {
    # Windowsで同じパスに解決される別名、デバイス名、ADS、親への移動を拒否する。
    $parts = $path.Split('/')
    foreach ($part in $parts) {
        if (!$part -or $part -match '[\x00-\x1f<>:"|?*~\\]|[ .]$|^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]|CONIN\$|CONOUT\$)(\.|$)') {
            throw "Invalid ZIP path: $path"
        }
    }
    if ($path -match '(^|/)(data|schedules|backups|schedulePDF|guidanceReportPDF|salaryPDF|local|AppData|CMakeFiles|\.git|\.timetable-status)(/|$)' -or
        $path -match '\.(schedule|lock|rmlock|ini)(/|$)|(^|/)\.timetable-deploy-[^/]+\.tmp(/|$)') {
        throw "Forbidden ZIP entry: $path"
    }
    if (!$Directory -and $path -ceq 'timetable-release.json') { return 'Metadata' }
    if ($path -match '^(defaults(?:/|$)|(?:.*/)?TimeTable_ja_JP\.qm(?:/|$))') {
        throw "Forbidden ZIP entry: $path"
    }
    if ($path -match '\.(pdf|json)$') { throw "Forbidden ZIP entry: $path" }
    if ($Directory) { return 'Directory' }
    if ($path -match '^(TimeTable|TimeTableUpdater)\.exe$|\.(dll|qm)$' -or
        $path -match '^qpdf[0-9]+\.[0-9]+\.[0-9]+/(bin/(qpdf|fix-qdf|zlib-flate)\.exe|Artistic-2\.0|license\.txt|NOTICE|README\.md)$') {
        return 'Payload'
    }
    throw "Forbidden ZIP entry: $path"
}

function Read-ReleaseArchive([string]$zipPath, [string]$extractTo, [string[]]$required, [switch]$CheckChecksum) {
    # チェックサム検査と展開が同じZIPを読むよう、書き込みを拒否した状態で開く。
    $stream = [IO.File]::Open($zipPath, 'Open', 'Read', 'Read')
    try {
        $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash
        $stream.Position = 0
        $checksumVerified = $false
        if ($CheckChecksum -and (Test-Path -LiteralPath "$zipPath.sha256")) {
            $checksum = [IO.File]::ReadAllText("$zipPath.sha256").Trim()
            if ($checksum -notmatch '^[0-9a-f]{64}(\s+\*?TimeTable-v[0-9.]+-win64\.zip)?$' -or $checksum.Substring(0, 64) -ne $hash) {
                throw "ZIP SHA256 mismatch: $zipPath"
            }
            $checksumVerified = $true
        }
        $zip = [IO.Compression.ZipArchive]::new($stream, 'Read', $true)
        try {
            $paths = [Collections.Generic.Dictionary[string,object]]::new([StringComparer]::OrdinalIgnoreCase)
            $files = [Collections.Generic.List[object]]::new()
            $metadata = $null
            $totalSize = 0L
            if ($zip.Entries.Count -gt 10000) { throw 'Too many ZIP entries.' }
            foreach ($entry in $zip.Entries) {
                $name = $entry.FullName.Replace('\', '/')
                $isDirectory = $name.EndsWith('/')
                if ($isDirectory) { $name = $name.Substring(0, $name.Length - 1) }
                $kind = Get-ReleasePathKind $name -Directory:$isDirectory
                if (($entry.ExternalAttributes -band 0x400) -or (($entry.ExternalAttributes -shr 16) -band 0xf000) -eq 0xa000) {
                    throw "ZIP link is forbidden: $name"
                }
                $totalSize += $entry.Length
                if ($totalSize -gt 2GB -or ($isDirectory -and $entry.Length -ne 0)) { throw "Invalid ZIP size: $name" }
                if ($paths.ContainsKey($name)) { throw "Duplicate ZIP entry: $name" }
                $paths.Add($name, [pscustomobject]@{ Name = $name; Directory = $isDirectory; Entry = $entry; Kind = $kind })
            }
            $parents = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
            foreach ($item in $paths.Values) {
                $parent = [IO.Path]::GetDirectoryName($item.Name).Replace('\', '/')
                while ($parent) {
                    if (($paths.ContainsKey($parent) -and (!$paths[$parent].Directory -or $paths[$parent].Name -cne $parent)) -or
                        ($parents.ContainsKey($parent) -and $parents[$parent] -cne $parent)) {
                        throw "Conflicting ZIP paths: $($item.Name)"
                    }
                    $parents[$parent] = $parent
                    $parent = [IO.Path]::GetDirectoryName($parent).Replace('\', '/')
                }
            }
            foreach ($name in $required) {
                if (!$paths.ContainsKey($name) -or $paths[$name].Kind -ne 'Payload' -or $paths[$name].Entry.Length -eq 0) {
                    throw "Required ZIP entry missing: $name"
                }
            }
            if ($extractTo) {
                if (Test-Path -LiteralPath $extractTo) { throw "ZIP extraction directory already exists: $extractTo" }
                [IO.Directory]::CreateDirectory($extractTo) | Out-Null
            }
            foreach ($item in $paths.Values) {
                if ($item.Directory) { continue }
                if ($item.Kind -eq 'Metadata') {
                    if ($item.Entry.Length -gt 4096) { throw 'Invalid ZIP metadata size.' }
                    $reader = [IO.StreamReader]::new($item.Entry.Open())
                    try { $metadata = $reader.ReadToEnd() | ConvertFrom-Json } finally { $reader.Dispose() }
                    if ($null -eq $metadata -or $metadata.Version -isnot [string] -or
                        $metadata.Commit -notmatch '^[0-9a-f]{40}$' -or $metadata.Dirty -isnot [bool]) {
                        throw 'Invalid ZIP release metadata.'
                    }
                    Assert-SupportedReleaseVersion $metadata.Version
                    continue
                }
                if ($extractTo) {
                    $target = Join-Path $extractTo $item.Name
                    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
                    [IO.Compression.ZipFileExtensions]::ExtractToFile($item.Entry, $target, $false)
                    if ([IO.FileInfo]::new($target).Length -ne $item.Entry.Length) { throw "ZIP extraction size mismatch: $($item.Name)" }
                    $fileHash = Get-PackageHash $target
                } else {
                    $entryStream = $item.Entry.Open()
                    try { $fileHash = (Get-FileHash -InputStream $entryStream -Algorithm SHA256).Hash } finally { $entryStream.Dispose() }
                }
                $files.Add([pscustomobject]@{ Path = $item.Name; Hash = $fileHash })
            }
            $qpdf = @($paths.Keys | Where-Object { $_ -match '^qpdf[0-9]+\.[0-9]+\.[0-9]+/bin/qpdf\.exe$' })
            if ($qpdf.Count -ne 1) { throw 'Missing or ambiguous qpdf in ZIP.' }
            $qpdfDirectory = $qpdf[0].Split('/')[0]
            $qpdfLibraries = @($paths.Keys | Where-Object { $_ -match ('^' + [regex]::Escape($qpdfDirectory) + '/bin/qpdf[0-9]*\.dll$') })
            if (!$qpdfLibraries.Count) { throw 'Missing qpdf library in ZIP.' }
            foreach ($name in (Get-CoreReleaseFiles) + $qpdf + $qpdfLibraries + @("$qpdfDirectory/license.txt")) {
                if (!$paths.ContainsKey($name) -or $paths[$name].Kind -ne 'Payload' -or $paths[$name].Entry.Length -eq 0) {
                    throw "Required ZIP entry missing: $name"
                }
            }
            return [pscustomobject]@{ Files = $files.ToArray(); Hash = $hash; ChecksumVerified = $checksumVerified; Metadata = $metadata }
        } finally {
            $zip.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

function Get-CoreReleaseFiles {
    @('TimeTable.exe', 'TimeTableUpdater.exe',
        'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll', 'Qt6PrintSupport.dll', 'Qt6Pdf.dll', 'Qt6PdfWidgets.dll',
        'platforms/qwindows.dll', 'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll')
}

function Get-RequiredReleaseFiles($config) {
    Get-CoreReleaseFiles
    "qpdf$($config.qpdfVersion)/license.txt"
    $config.qpdfRuntimeFiles | ForEach-Object { "qpdf$($config.qpdfVersion)/bin/$_" }
}

# 旧版からの初回移行もできるよう、配布先の識別には世代共通の必須ファイルを使う。
function Get-RequiredInstalledFiles {
    @('TimeTable.exe', 'TimeTableUpdater.exe', 'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'platforms/qwindows.dll')
}
