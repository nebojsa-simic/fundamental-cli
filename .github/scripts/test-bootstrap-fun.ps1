$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent (Split-Path -Parent $scriptDir)
$bootstrapSource = Join-Path $repoRoot 'bootstrap-fun.ps1'
$tmpRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('fun-bootstrap-fixture-' + [guid]::NewGuid().ToString('N'))
[System.IO.Directory]::CreateDirectory($tmpRoot) | Out-Null
$script:Pass = 0
$script:Server = $null
$script:FixtureDir = Join-Path $tmpRoot 'www'
$script:ReqLog = Join-Path $tmpRoot 'requests.log'
$script:PortFile = Join-Path $tmpRoot 'port'
$script:InstallLog = Join-Path $tmpRoot 'install.log'
$script:Hex = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'
$script:CommitUpper = 'CF640C350E5692DDD0B244B204B7D1D5FF850ED1'
$script:CommitLower = 'cf640c350e5692ddd0b244b204b7d1d5ff850ed1'
$script:Long256 = ('a' * 256)
$script:ForeignTempFile = Join-Path $tmpRoot 'foreign-temp-not-a-directory'
$script:ForeignSpyDir = Join-Path $tmpRoot 'foreign-temp-spy'
[System.IO.File]::WriteAllText($script:ForeignTempFile, 'foreign-temp-sentinel', (New-Object System.Text.UTF8Encoding($false)))
[System.IO.Directory]::CreateDirectory($script:ForeignSpyDir) | Out-Null

function Write-TextFile([string]$path, [string]$text) {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($path, $text, $encoding)
}

function Get-Sha256Hex([string]$path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $stream = $null
    try {
        $stream = [System.IO.File]::OpenRead($path)
        $hashBytes = $sha.ComputeHash($stream)
    } finally {
        if ($null -ne $stream) { $stream.Dispose() }
        if ($null -ne $sha) { $sha.Dispose() }
    }
    $builder = New-Object System.Text.StringBuilder
    foreach ($byte in $hashBytes) {
        [void]$builder.Append($byte.ToString('x2'))
    }
    return $builder.ToString()
}

function Write-FixtureBinary {
    $fixtureC = Join-Path $tmpRoot 'fixture.c'
    $fixtureSource = @'
#include <stdio.h>
#include <stdlib.h>
#include <direct.h>
#include <windows.h>

int main(void) {
    const char *log_path = getenv("FIXTURE_INSTALL_LOG");
    if (log_path != NULL && log_path[0] != '\0') {
        FILE *log = fopen(log_path, "a");
        if (log != NULL) {
            char cwd[MAX_PATH];
            if (_getcwd(cwd, sizeof(cwd)) != NULL) {
                fprintf(log, "%s\n", cwd);
            }
            WIN32_FIND_DATAA data;
            HANDLE find = FindFirstFileA(".fun-bootstrap-*", &data);
            if (find != INVALID_HANDLE_VALUE) {
                do {
                    fprintf(log, "LEFTOVER:%s\n", data.cFileName);
                } while (FindNextFileA(find, &data));
                FindClose(find);
            }
            find = FindFirstFileA("vendor\\fundamental\\.fun-bootstrap-*", &data);
            if (find != INVALID_HANDLE_VALUE) {
                do {
                    fprintf(log, "LEFTOVER_VENDOR:%s\n", data.cFileName);
                } while (FindNextFileA(find, &data));
                FindClose(find);
            }
            fclose(log);
        }
    }
    const char *fail = getenv("FIXTURE_FAIL_EXIT");
    if (fail != NULL && fail[0] != '\0') {
        return atoi(fail);
    }
    CreateDirectoryA("vendor", NULL);
    CreateDirectoryA("vendor\\fundamental", NULL);
    DeleteFileA("vendor\\fundamental\\VERSION");
    FILE *marker = fopen("vendor\\fundamental\\.fun-installed", "wb");
    if (marker != NULL) {
        fclose(marker);
    }
    const char *version = getenv("FIXTURE_WRITE_VERSION");
    if (version != NULL && version[0] != '\0') {
        FILE *vf = fopen("vendor\\fundamental\\VERSION", "wb");
        if (vf != NULL) {
            fputs(version, vf);
            fputc('\n', vf);
            fclose(vf);
        }
    }
    return 0;
}
'@
    Write-TextFile $fixtureC $fixtureSource
    $versionDir = Join-Path $script:FixtureDir 'v1.2.3'
    [System.IO.Directory]::CreateDirectory($versionDir) | Out-Null
    $fixtureExe = Join-Path $versionDir 'fun-windows-amd64.exe'
    $gccCmd = Get-Command gcc -ErrorAction SilentlyContinue
    if ($null -eq $gccCmd) {
        throw 'gcc is required to build the Windows fixture fun.exe'
    }
    $gccPath = $gccCmd.Source
    if ([string]::IsNullOrEmpty($gccPath)) {
        $gccPath = $gccCmd.Definition
    }
    $global:LASTEXITCODE = 0
    & $gccPath '-o' $fixtureExe $fixtureC
    if ($LASTEXITCODE -ne 0) {
        throw 'failed to compile Windows fixture fun.exe'
    }
    $checksum = (Get-Sha256Hex $fixtureExe) + '  fun-windows-amd64.exe' + [char]10
    Write-TextFile (Join-Path $versionDir 'fun-windows-amd64.exe.sha256') $checksum
    return $fixtureExe
}

function Manifest-For([string]$version, [string]$fundamental) {
    return ("name = demo`nversion = $version`ndescription = demo project`nentry = src/main.c`noutput = app`nstandard = -nostdlib`nflags = -fno-builtin -fno-exceptions`ncpu = avx512`n`n; dependencies`nfundamental = $fundamental`n")
}

function New-Repo([string]$name, [string]$version, [string]$fundamental, [bool]$sentinel = $true) {
    $repo = Join-Path $tmpRoot ('repo-' + $name)
    [System.IO.Directory]::CreateDirectory($repo) | Out-Null
    Copy-Item -LiteralPath $bootstrapSource -Destination (Join-Path $repo 'bootstrap-fun.ps1') -Force
    Write-TextFile (Join-Path $repo 'fun.ini') (Manifest-For $version $fundamental)
    if ($sentinel) {
        Write-TextFile (Join-Path $repo 'fun.exe') 'OLD'
    }
    return $repo
}

function Assert-ForeignTempUntouched([string]$label) {
    if (-not [System.IO.File]::Exists($script:ForeignTempFile)) {
        throw "${label}: foreign temp path changed type"
    }
    if ([System.IO.File]::ReadAllText($script:ForeignTempFile) -cne 'foreign-temp-sentinel') {
        throw "${label}: foreign temp path was written"
    }
    $entries = @([System.IO.Directory]::GetFileSystemEntries($script:ForeignSpyDir))
    if ($entries.Count -gt 0) {
        throw "${label}: foreign temp spy directory was written: $($entries[0])"
    }
}

function Assert-NoTempsAnywhere([string]$label) {
    $leftovers = @([System.IO.Directory]::GetFileSystemEntries($tmpRoot, '.fun-bootstrap-*', [System.IO.SearchOption]::AllDirectories))
    if ($leftovers.Count -gt 0) {
        throw "${label}: leftover bootstrap temp file outside repo: $($leftovers[0])"
    }
}

function Assert-NoTemps([string]$repo, [string]$label) {
    $leftovers = @([System.IO.Directory]::GetFileSystemEntries($repo, '.fun-bootstrap-*', [System.IO.SearchOption]::AllDirectories))
    if ($leftovers.Count -gt 0) {
        throw "${label}: leftover bootstrap temp file: $($leftovers[0])"
    }
    Assert-NoTempsAnywhere $label
}

function Assert-FileEqualsBytes([string]$path, [byte[]]$expected, [string]$label) {
    if (-not [System.IO.File]::Exists($path)) {
        throw "${label}: file missing: $path"
    }
    $actual = [System.IO.File]::ReadAllBytes($path)
    if ($actual.Length -ne $expected.Length) {
        throw "${label}: byte length mismatch"
    }
    for ($i = 0; $i -lt $actual.Length; $i++) {
        if ($actual[$i] -ne $expected[$i]) {
            throw "${label}: byte mismatch at $i"
        }
    }
}

function Assert-FileEqualsText([string]$path, [string]$expected, [string]$label) {
    $bytes = (New-Object System.Text.UTF8Encoding($false)).GetBytes($expected)
    Assert-FileEqualsBytes $path $bytes $label
}

function Invoke-Bootstrap([string]$repo, [hashtable]$envOverrides = @{}, [string]$invokeCwd = '') {
    if ([string]::IsNullOrEmpty($invokeCwd)) {
        $invokeCwd = $repo
    }
    $overrides = @{
        TMP = $script:ForeignTempFile
        TEMP = $script:ForeignTempFile
        TMPDIR = $script:ForeignSpyDir
    }
    foreach ($key in $envOverrides.Keys) {
        $overrides[$key] = $envOverrides[$key]
    }
    $savedEnv = @{}
    foreach ($key in $overrides.Keys) {
        $savedEnv[$key] = [Environment]::GetEnvironmentVariable($key)
        [Environment]::SetEnvironmentVariable($key, [string]$overrides[$key])
    }
    $oldLoc = Get-Location
    $oldErr = [Console]::Error
    $writer = New-Object System.IO.StringWriter
    [Console]::SetError($writer)
    $code = 1
    $afterCwd = ''
    try {
        Set-Location -LiteralPath $invokeCwd
        $global:LASTEXITCODE = 0
        & (Join-Path $repo 'bootstrap-fun.ps1')
        $code = $LASTEXITCODE
        $afterCwd = (Get-Location).Path
    } finally {
        [Console]::SetError($oldErr)
        foreach ($key in $savedEnv.Keys) {
            [Environment]::SetEnvironmentVariable($key, $savedEnv[$key])
        }
        Set-Location -LiteralPath $oldLoc
    }
    Assert-ForeignTempUntouched ('bootstrap ' + $repo)
    Assert-NoTempsAnywhere ('bootstrap ' + $repo)
    return @{ Code = $code; Error = $writer.ToString(); AfterCwd = $afterCwd }
}

function Assert-FailureState([string]$repo, [string]$label) {
    Assert-FileEqualsText (Join-Path $repo 'fun.exe') 'OLD' "${label}: existing fun.exe"
    if ([System.IO.Directory]::Exists((Join-Path $repo 'vendor'))) {
        throw "${label}: vendor created"
    }
    Assert-NoTemps $repo $label
}

function Assert-FixtureBinary([string]$repo, [string]$fixtureExe, [string]$label) {
    if ((Get-Sha256Hex (Join-Path $repo 'fun.exe')) -ne (Get-Sha256Hex $fixtureExe)) {
        throw "${label}: saved fun.exe differs from fixture"
    }
}

function Assert-SuccessLog([string]$repo, [string]$label) {
    $lines = [System.IO.File]::ReadAllLines($script:InstallLog)
    if ($lines.Length -lt 1 -or $lines[0].Trim() -ine $repo) {
        throw "${label}: install cwd mismatch"
    }
    for ($i = 1; $i -lt $lines.Length; $i++) {
        if ($lines[$i].StartsWith('LEFTOVER')) {
            throw "${label}: bootstrap temp left during install: $($lines[$i])"
        }
    }
    Assert-NoTemps $repo $label
}

function Invoke-Success([string]$desc, [string]$repo, [hashtable]$envOverrides = @{}) {
    Write-TextFile $script:InstallLog ''
    $overrides = @{ FIXTURE_INSTALL_LOG = $script:InstallLog }
    foreach ($key in $envOverrides.Keys) {
        $overrides[$key] = $envOverrides[$key]
    }
    $result = Invoke-Bootstrap $repo $overrides $repo
    if ($result.Code -ne 0) {
        throw "${desc}: bootstrap failed with exit $($result.Code): $($result.Error)"
    }
    if ($result.AfterCwd -ine $repo) {
        throw "${desc}: caller cwd not restored"
    }
    Assert-SuccessLog $repo $desc
    return $result
}

try {
    [System.IO.Directory]::CreateDirectory($script:FixtureDir) | Out-Null
    Write-TextFile $script:ReqLog ''

    $pythonCmd = Get-Command python -ErrorAction SilentlyContinue
    if ($null -eq $pythonCmd) {
        $pythonCmd = Get-Command python3 -ErrorAction SilentlyContinue
    }
    if ($null -eq $pythonCmd) {
        throw 'python is required for the local HTTP fixture server'
    }
    $pythonPath = $pythonCmd.Source
    if ([string]::IsNullOrEmpty($pythonPath)) {
        $pythonPath = $pythonCmd.Definition
    }

    $serverPy = Join-Path $tmpRoot 'server.py'
    $serverCode = @'
import http.server
import sys

root_dir, port_file, log_file = sys.argv[1:4]

class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=root_dir, **kwargs)

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        with open(log_file, "a") as log:
            log.write(self.path + "\n")
        super().do_GET()

server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
with open(port_file, "w") as f:
    f.write(str(server.server_port))
server.serve_forever()
'@
    Write-TextFile $serverPy $serverCode

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $pythonPath
    $psi.Arguments = '"' + $serverPy + '" "' + $script:FixtureDir + '" "' + $script:PortFile + '" "' + $script:ReqLog + '"'
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $script:Server = [System.Diagnostics.Process]::Start($psi)
    for ($i = 0; $i -lt 100 -and -not [System.IO.File]::Exists($script:PortFile); $i++) {
        [System.Threading.Thread]::Sleep(50)
    }
    if (-not [System.IO.File]::Exists($script:PortFile)) {
        throw 'local HTTP fixture server did not start'
    }
    [System.Threading.Thread]::Sleep(100)
    $port = ([System.IO.File]::ReadAllText($script:PortFile)).Trim()
    $script:BaseUrl = "http://127.0.0.1:$port"
    [Environment]::SetEnvironmentVariable('FUN_BOOTSTRAP_BASE_URL', $script:BaseUrl)

    $fixtureExe = Write-FixtureBinary

    if (-not [System.IO.File]::ReadAllText($bootstrapSource).Contains('https://github.com/nebojsa-simic/fundamental-cli/releases/download')) {
        throw 'default official release URL missing from bootstrap-fun.ps1'
    }
    Write-Host '[PASS] default official release URL preserved'
    $script:Pass++

    # Missing/invalid manifest version: no HTTP requests.
    $cases = @(
        @{ Name = 'missing-fun-ini'; Content = $null; Expect = 'fun.ini not found' },
        @{ Name = 'missing-version'; Content = "name = demo`n"; Expect = 'missing version in fun.ini' },
        @{ Name = 'invalid-version'; Content = "name = demo`nversion = nope`n"; Expect = "invalid version 'nope'" }
    )
    foreach ($case in $cases) {
        $repo = Join-Path $tmpRoot ('repo-' + $case.Name)
        [System.IO.Directory]::CreateDirectory($repo) | Out-Null
        Copy-Item -LiteralPath $bootstrapSource -Destination (Join-Path $repo 'bootstrap-fun.ps1') -Force
        if ($null -ne $case.Content) {
            Write-TextFile (Join-Path $repo 'fun.ini') $case.Content
        }
        Write-TextFile (Join-Path $repo 'fun.exe') 'OLD'
        Write-TextFile $script:ReqLog ''
        $result = Invoke-Bootstrap $repo
        if ($result.Code -eq 0) { throw "$($case.Name): expected failure" }
        if ($result.Error -notmatch [regex]::Escape($case.Expect)) {
            throw "$($case.Name): missing error '$($case.Expect)': $($result.Error)"
        }
        if ([System.IO.File]::ReadAllText($script:ReqLog).Length -ne 0) {
            throw "$($case.Name): unexpected HTTP request"
        }
        Assert-FailureState $repo $case.Name
    }
    Write-Host '[PASS] missing/invalid manifest version fails before any request'
    $script:Pass++

    $repo = New-Repo 'bad-base-url' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    Write-TextFile $script:ReqLog ''
    $result = Invoke-Bootstrap $repo @{ FUN_BOOTSTRAP_BASE_URL = 'file:///tmp/fixture' } $repo
    if ($result.Code -eq 0 -or $result.Error -notmatch 'invalid FUN_BOOTSTRAP_BASE_URL') {
        throw 'invalid FUN_BOOTSTRAP_BASE_URL was not rejected'
    }
    if ([System.IO.File]::ReadAllText($script:ReqLog).Length -ne 0) {
        throw 'invalid base URL made an HTTP request'
    }
    Assert-FailureState $repo 'bad-base-url'
    Write-Host '[PASS] invalid FUN_BOOTSTRAP_BASE_URL rejected'
    $script:Pass++

    # Download and checksum failures.
    $versionDir = Join-Path $script:FixtureDir 'v1.2.3'
    $assetPath = Join-Path $versionDir 'fun-windows-amd64.exe'
    $shaPath = Join-Path $versionDir 'fun-windows-amd64.exe.sha256'
    $shaOriginal = [System.IO.File]::ReadAllText($shaPath)

    $repo = New-Repo 'asset-404' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    [System.IO.File]::Move($assetPath, $assetPath + '.bak')
    $result = Invoke-Bootstrap $repo @{ FIXTURE_INSTALL_LOG = $script:InstallLog } $repo
    [System.IO.File]::Move($assetPath + '.bak', $assetPath)
    if ($result.Code -eq 0 -or $result.Error -notmatch 'failed to download') {
        throw 'asset 404 failure not reported'
    }
    Assert-FailureState $repo 'asset-404'
    Write-Host '[PASS] missing asset download fails without replacing binary'
    $script:Pass++

    $repo = New-Repo 'checksum-404' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    [System.IO.File]::Move($shaPath, $shaPath + '.bak')
    $result = Invoke-Bootstrap $repo @{ FIXTURE_INSTALL_LOG = $script:InstallLog } $repo
    [System.IO.File]::Move($shaPath + '.bak', $shaPath)
    if ($result.Code -eq 0 -or $result.Error -notmatch 'failed to download') {
        throw 'checksum 404 failure not reported'
    }
    Assert-FailureState $repo 'checksum-404'
    Write-Host '[PASS] missing checksum download fails without replacing binary'
    $script:Pass++

    $repo = New-Repo 'network-fail' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    $result = Invoke-Bootstrap $repo @{ FUN_BOOTSTRAP_BASE_URL = 'http://127.0.0.1:1' } $repo
    if ($result.Code -eq 0 -or $result.Error -notmatch 'failed to download') {
        throw 'network failure not reported'
    }
    Assert-FailureState $repo 'network-fail'
    Write-Host '[PASS] network failure fails without replacing binary'
    $script:Pass++

    $badTokens = @('', 'abc', ('a' * 63), ('a' * 65), ('z' * 64))
    foreach ($token in $badTokens) {
        $repo = New-Repo 'malformed' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
        Write-TextFile $shaPath ($token + [char]10)
        $result = Invoke-Bootstrap $repo @{ FIXTURE_INSTALL_LOG = $script:InstallLog } $repo
        if ($result.Code -eq 0 -or $result.Error -notmatch 'malformed checksum file') {
            throw 'malformed checksum not rejected'
        }
        Assert-FailureState $repo 'malformed checksum'
    }
    Write-TextFile $shaPath $shaOriginal
    Write-Host '[PASS] malformed checksum tokens rejected'
    $script:Pass++

    $repo = New-Repo 'mismatch' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    Write-TextFile $shaPath (('0' * 64) + '  fun-windows-amd64.exe' + [char]10)
    $result = Invoke-Bootstrap $repo @{ FIXTURE_INSTALL_LOG = $script:InstallLog } $repo
    if ($result.Code -eq 0 -or $result.Error -notmatch 'SHA-256 mismatch') {
        throw 'checksum mismatch not rejected'
    }
    Assert-FailureState $repo 'mismatch'
    Write-TextFile $shaPath $shaOriginal
    Write-Host '[PASS] checksum mismatch rejected'
    $script:Pass++

    $repo = New-Repo 'install-fail' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    Write-TextFile $script:ReqLog ''
    $result = Invoke-Bootstrap $repo @{ FIXTURE_FAIL_EXIT = '7' } $repo
    if ($result.Code -ne 7) {
        throw "install failure exit code not propagated: $($result.Code) ($($result.Error))"
    }
    Assert-FixtureBinary $repo $fixtureExe 'install-fail'
    if ([System.IO.Directory]::Exists((Join-Path $repo 'vendor'))) {
        throw 'install failure created vendor'
    }
    Assert-NoTemps $repo 'install-fail'
    Write-Host '[PASS] fun install failure exit code propagated'
    $script:Pass++

    $repo = New-Repo 'success' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    Invoke-Success 'success' $repo | Out-Null
    Assert-FixtureBinary $repo $fixtureExe 'success'
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ("v0.3.1" + [char]10) 'fallback VERSION'
    if (-not [System.IO.File]::Exists((Join-Path $repo 'vendor\fundamental\.fun-installed'))) {
        throw 'install marker missing'
    }
    Write-Host '[PASS] success saves verified executable and derives fallback VERSION atomically'
    $script:Pass++

    $repo = New-Repo 'new-fun' '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex)
    Invoke-Success 'new fun VERSION' $repo @{ FIXTURE_WRITE_VERSION = 'v0.9.0' } | Out-Null
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ("v0.9.0" + [char]10) 'installer VERSION'
    Write-Host '[PASS] installer-authored VERSION preserved byte-identically'
    $script:Pass++

    $repo = New-Repo 'commit-lower' '1.2.3' ('github://owner/repo@' + $script:CommitUpper + '#sha256=' + $script:Hex)
    Invoke-Success 'commit lower' $repo | Out-Null
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ($script:CommitLower + [char]10) 'commit fallback'
    Write-Host '[PASS] 40-hex commit fallback lowercased'
    $script:Pass++

    $repo = New-Repo 'safe-tag' '1.2.3' ('github://owner/repo@v1.2.3-rc.1+build#sha256=' + $script:Hex)
    Invoke-Success 'safe tag' $repo | Out-Null
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ('v1.2.3-rc.1+build' + [char]10) 'safe tag fallback'
    Write-Host '[PASS] safe allowlisted tag fallback derived'
    $script:Pass++

    $nonDerivable = @(
        'github://owner/repo',
        ('github://owner/repo@latest#sha256=' + $script:Hex),
        'git+file://../fundamental@v0.3.1',
        'github://owner/repo@v0.3.1',
        ('github://owner/repo@bad"ref#sha256=' + $script:Hex),
        ('github://owner/repo@' + $script:Long256 + '#sha256=' + $script:Hex),
        ('github://owner/repo@v1#sha256=' + $script:Hex + '#extra'),
        'github://owner/repo@v1#sha256=short'
    )
    $idx = 0
    foreach ($spec in $nonDerivable) {
        $idx++
        $repo = New-Repo "nonderive-$idx" '1.2.3' $spec
        Invoke-Success "non-derivable $idx" $repo | Out-Null
        if ([System.IO.File]::Exists((Join-Path $repo 'vendor\fundamental\VERSION'))) {
            throw "non-derivable spec wrote VERSION: $spec"
        }
    }
    Write-Host '[PASS] non-derivable manifest specs leave VERSION absent'
    $script:Pass++

    $repo = Join-Path $tmpRoot 'repo-pin-change'
    [System.IO.Directory]::CreateDirectory($repo) | Out-Null
    Copy-Item -LiteralPath $bootstrapSource -Destination (Join-Path $repo 'bootstrap-fun.ps1') -Force
    Write-TextFile (Join-Path $repo 'fun.ini') (Manifest-For '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex))
    Invoke-Success 'pin-change initial' $repo | Out-Null
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ("v0.3.1" + [char]10) 'pin initial'
    Write-TextFile (Join-Path $repo 'fun.ini') (Manifest-For '1.2.3' ('github://owner/repo@v0.4.0#sha256=' + $script:Hex))
    Invoke-Success 'pin-change updated' $repo | Out-Null
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ("v0.4.0" + [char]10) 'pin updated'
    Write-TextFile (Join-Path $repo 'fun.ini') (Manifest-For '1.2.3' ('github://owner/repo@latest#sha256=' + $script:Hex))
    Invoke-Success 'pin-change non-derivable' $repo | Out-Null
    if ([System.IO.File]::Exists((Join-Path $repo 'vendor\fundamental\VERSION'))) {
        throw 'pin change retained stale fallback VERSION'
    }
    Write-Host '[PASS] pin change removes stale fallback VERSION'
    $script:Pass++

    $repo = Join-Path $tmpRoot 'repo-outside'
    $outside = Join-Path $tmpRoot 'outside'
    [System.IO.Directory]::CreateDirectory($repo) | Out-Null
    [System.IO.Directory]::CreateDirectory($outside) | Out-Null
    Copy-Item -LiteralPath $bootstrapSource -Destination (Join-Path $repo 'bootstrap-fun.ps1') -Force
    Write-TextFile (Join-Path $repo 'fun.ini') (Manifest-For '1.2.3' ('github://owner/repo@v0.3.1#sha256=' + $script:Hex))
    Write-TextFile $script:InstallLog ''
    $result = Invoke-Bootstrap $repo @{ FIXTURE_INSTALL_LOG = $script:InstallLog } $outside
    if ($result.Code -ne 0) {
        throw "outside-root invocation failed with exit $($result.Code): $($result.Error)"
    }
    if ($result.AfterCwd -ine $outside) {
        throw 'outside-root invocation did not restore caller cwd'
    }
    if ([System.IO.File]::Exists((Join-Path $outside 'fun.exe')) -or [System.IO.Directory]::Exists((Join-Path $outside 'vendor'))) {
        throw 'outside-root invocation wrote into caller directory'
    }
    Assert-FixtureBinary $repo $fixtureExe 'outside'
    Assert-FileEqualsText (Join-Path $repo 'vendor\fundamental\VERSION') ("v0.3.1" + [char]10) 'outside fallback'
    Assert-SuccessLog $repo 'outside'
    Write-Host '[PASS] outside-root invocation installs into repo root and restores caller cwd'
    $script:Pass++

    Write-Host "Bootstrap fixture tests passed: $($script:Pass)"
} finally {
    if ($null -ne $script:Server -and -not $script:Server.HasExited) {
        try { $script:Server.Kill() } catch {}
    }
    try { [System.IO.Directory]::Delete($tmpRoot, $true) } catch {}
    [Environment]::SetEnvironmentVariable('FUN_BOOTSTRAP_BASE_URL', $null)
}
