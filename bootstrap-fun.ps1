$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$caller = Get-Location
$binaryTmp = $null
$checksumTmp = $null
$versionTmp = $null
$failCode = 1

function Get-ManifestValue([string]$key) {
    $manifestPath = Join-Path $root 'fun.ini'
    if (-not [System.IO.File]::Exists($manifestPath)) {
        return $null
    }
    $pattern = '^\s*' + [regex]::Escape($key) + '\s*='
    foreach ($line in [System.IO.File]::ReadAllLines($manifestPath)) {
        if ($line -match $pattern) {
            $value = ($line -replace $pattern, '').Trim()
            if ($value.Length -ge 2 -and $value.StartsWith('"') -and $value.EndsWith('"')) {
                $value = $value.Substring(1, $value.Length - 2)
            }
            return $value
        }
    }
    return $null
}

function Get-FileSha256Hex([string]$path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $stream = $null
    try {
        $stream = [System.IO.File]::OpenRead($path)
        $hashBytes = $sha.ComputeHash($stream)
    } finally {
        if ($null -ne $stream) {
            $stream.Dispose()
        }
        if ($null -ne $sha) {
            $sha.Dispose()
        }
    }
    $builder = New-Object System.Text.StringBuilder
    foreach ($byte in $hashBytes) {
        [void]$builder.Append($byte.ToString('x2'))
    }
    return $builder.ToString()
}

function Move-FileAtomic([string]$source, [string]$destination) {
    if ([System.IO.File]::Exists($destination)) {
        $backup = Join-Path ([System.IO.Path]::GetDirectoryName($destination)) ('.fun-bootstrap-backup.' + [guid]::NewGuid().ToString('N'))
        try {
            [System.IO.File]::Replace($source, $destination, $backup)
        } finally {
            if ([System.IO.File]::Exists($backup)) {
                try {
                    [System.IO.File]::Delete($backup)
                } catch {
                }
            }
        }
    } else {
        [System.IO.File]::Move($source, $destination)
    }
}

try {
    Set-Location -LiteralPath $root

    $manifestPath = Join-Path $root 'fun.ini'
    if (-not [System.IO.File]::Exists($manifestPath)) {
        throw "fun.ini not found: $manifestPath"
    }

    $version = Get-ManifestValue 'version'
    if ([string]::IsNullOrEmpty($version)) {
        throw 'missing version in fun.ini'
    }
    if ($version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+$') {
        throw "invalid version '$version' in fun.ini (expected X.Y.Z)"
    }

    $baseUrl = $env:FUN_BOOTSTRAP_BASE_URL
    if ([string]::IsNullOrEmpty($baseUrl)) {
        $baseUrl = 'https://github.com/nebojsa-simic/fundamental-cli/releases/download'
    }
    if ($baseUrl -notmatch '^https?://') {
        throw 'invalid FUN_BOOTSTRAP_BASE_URL (expected http:// or https://)'
    }
    $baseUrl = $baseUrl.TrimEnd('/')
    $releaseBase = "$baseUrl/v$version"

    $asset = 'fun-windows-amd64.exe'
    $binaryTmp = Join-Path $root ('.fun-bootstrap-binary.' + [guid]::NewGuid().ToString('N'))
    $checksumTmp = Join-Path $root ('.fun-bootstrap-checksum.' + [guid]::NewGuid().ToString('N'))

    try {
        Invoke-WebRequest -Uri "$releaseBase/$asset" -OutFile $binaryTmp
    } catch {
        throw "failed to download $releaseBase/$asset"
    }
    try {
        Invoke-WebRequest -Uri "$releaseBase/$asset.sha256" -OutFile $checksumTmp
    } catch {
        throw "failed to download $releaseBase/$asset.sha256"
    }

    $checksumText = [System.IO.File]::ReadAllText($checksumTmp)
    $expected = $null
    if ($null -ne $checksumText) {
        $trimmed = $checksumText.Trim()
        if ($trimmed.Length -gt 0) {
            $expected = ($trimmed -split '\s+')[0]
        }
    }
    if ($null -eq $expected -or $expected -notmatch '^[0-9a-fA-F]{64}$') {
        throw "malformed checksum file: $releaseBase/$asset.sha256"
    }
    $expected = $expected.ToLowerInvariant()
    if ([System.IO.File]::Exists($checksumTmp)) {
        [System.IO.File]::Delete($checksumTmp)
    }
    $checksumTmp = $null

    $actual = (Get-FileSha256Hex $binaryTmp).ToLowerInvariant()
    if ($actual -ne $expected) {
        throw "SHA-256 mismatch for $asset (expected $expected, got $actual)"
    }

    $destination = Join-Path $root 'fun.exe'
    Move-FileAtomic $binaryTmp $destination
    $binaryTmp = $null

    $funExe = Join-Path $root 'fun.exe'
    & $funExe install
    if ($LASTEXITCODE -ne 0) {
        $failCode = $LASTEXITCODE
        throw "fun install failed with exit code $LASTEXITCODE"
    }

    # Compatibility fallback: older released fun binaries do not write
    # vendor/<name>/VERSION. Derive it only from a strict pinned GitHub
    # dependency.
    $vendorDir = Join-Path $root 'vendor\fundamental'
    $versionFile = Join-Path $vendorDir 'VERSION'
    if ([System.IO.Directory]::Exists($vendorDir) -and -not [System.IO.File]::Exists($versionFile) -and -not [System.IO.Directory]::Exists($versionFile)) {
        $depSpec = Get-ManifestValue 'fundamental'
        if ($null -ne $depSpec -and ($depSpec -match '^github://[A-Za-z0-9._-]+/[A-Za-z0-9._-]+@([A-Za-z0-9._+/-]+)#sha256=[0-9a-fA-F]{64}$')) {
            $resolvedVersion = $Matches[1]
            if ($resolvedVersion -ne 'latest' -and $resolvedVersion.Length -le 255) {
                if ($resolvedVersion -match '^[0-9a-fA-F]{40}$') {
                    $resolvedVersion = $resolvedVersion.ToLowerInvariant()
                }
                $versionTmp = Join-Path $vendorDir ('.fun-bootstrap-version.' + [guid]::NewGuid().ToString('N'))
                $encoding = New-Object System.Text.UTF8Encoding($false)
                [System.IO.File]::WriteAllText($versionTmp, $resolvedVersion + [char]10, $encoding)
                Move-FileAtomic $versionTmp $versionFile
                $versionTmp = $null
            }
        }
    }
    $failCode = 0
} catch {
    [Console]::Error.WriteLine("Error: $($_.Exception.Message)")
} finally {
    foreach ($tmp in @($binaryTmp, $checksumTmp, $versionTmp)) {
        if ($null -ne $tmp -and [System.IO.File]::Exists($tmp)) {
            try {
                [System.IO.File]::Delete($tmp)
            } catch {
            }
        }
    }
    Set-Location -LiteralPath $caller
}

exit $failCode
