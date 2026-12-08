#requires -Version 5.1
[CmdletBinding()]
param(
    [string] $OutputPath = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $stamp = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmssfff')
    $OutputPath = Join-Path $repoRoot "artifacts/environment/windows11-$stamp.json"
}
$OutputPath = [IO.Path]::GetFullPath($OutputPath)
if (Test-Path -LiteralPath $OutputPath) {
    throw "Refusing to overwrite an existing evidence file: $OutputPath"
}

function Read-ToolVersion {
    param([string] $Name, [string[]] $ToolArguments)
    $command = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -eq $command) {
        return [ordered]@{ found = $false; exitCode = $null; text = $null }
    }
    $savedPreference = $ErrorActionPreference
    try {
        # Native version banners can use stderr. Preserve text and the actual
        # exit code instead of treating a banner as a PowerShell exception.
        $ErrorActionPreference = 'Continue'
        $text = (& $command.Source @ToolArguments 2>&1 | ForEach-Object { "$_" }) -join "`n"
        $code = $LASTEXITCODE
        return [ordered]@{ found = $true; exitCode = $code; text = $text }
    }
    finally {
        $ErrorActionPreference = $savedPreference
    }
}

$failures = [Collections.Generic.List[string]]::new()
$report = [ordered]@{
    schemaVersion = 1
    capturedAtUtc = [DateTime]::UtcNow.ToString('o')
    purpose = 'P1 environment inventory; not Windows 11 application acceptance'
    platform = [Environment]::OSVersion.Platform.ToString()
    powershellVersion = $PSVersionTable.PSVersion.ToString()
    operatingSystem = $null
    processors = @()
    memoryBytes = $null
    workspaceDisk = $null
    tools = [ordered]@{}
    windowsSdkVersion = $env:WindowsSDKVersion
    visualStudioVersion = $env:VisualStudioVersion
    compilerTarget = $env:VSCMD_ARG_TGT_ARCH
    git = $null
    vcpkgCheckout = $null
    dependencyIntegration = 'Optional media smoke is separate; see docs/DEPENDENCIES.md'
    applicationAcceptance = 'NOT_RUN'
    checksPassed = $false
    failures = @()
}

if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    $failures.Add('This inventory requires a real Windows 11 client; this host is not Windows.')
}
else {
    try {
        $os = Get-CimInstance Win32_OperatingSystem
        $cv = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
        $displayVersion = $cv.PSObject.Properties['DisplayVersion']
        $editionId = $cv.PSObject.Properties['EditionID']
        $report.operatingSystem = [ordered]@{
            caption = $os.Caption
            version = $os.Version
            buildNumber = $os.BuildNumber
            osArchitecture = $os.OSArchitecture
            productType = $os.ProductType
            release = $(if ($null -ne $displayVersion) { $displayVersion.Value } else { $null })
            editionId = $(if ($null -ne $editionId) { $editionId.Value } else { $null })
            is64BitProcess = [Environment]::Is64BitProcess
        }
        if ([int]$os.ProductType -ne 1 -or [int]$os.BuildNumber -lt 22000 -or
            $os.Caption -notmatch 'Windows 11') {
            $failures.Add('The observed OS is not established as a Windows 11 client (ProductType=1, Windows 11 caption, build>=22000).')
        }
        $report.memoryBytes = [uint64]$os.TotalVisibleMemorySize * 1024
        $cpus = @(Get-CimInstance Win32_Processor)
        $report.processors = @($cpus | ForEach-Object {
            [ordered]@{ name = $_.Name; architecture = $_.Architecture;
                cores = $_.NumberOfCores; logicalProcessors = $_.NumberOfLogicalProcessors }
        })
        if ($cpus.Count -eq 0 -or @($cpus | Where-Object { $_.Architecture -ne 9 }).Count -ne 0 -or
            -not [Environment]::Is64BitProcess) {
            $failures.Add('The current build candidate requires an x64 CPU and a 64-bit PowerShell process.')
        }
        $driveRoot = [IO.Path]::GetPathRoot($repoRoot)
        $drive = [IO.DriveInfo]::new($driveRoot)
        $report.workspaceDisk = [ordered]@{ drive = $drive.Name; totalBytes = $drive.TotalSize;
            availableBytes = $drive.AvailableFreeSpace }
    }
    catch {
        $failures.Add("OS/hardware inventory failed: $($_.Exception.Message)")
    }

    foreach ($tool in @(@('cmake', '--version'), @('ninja', '--version'), @('git', '--version'))) {
        $entry = Read-ToolVersion -Name $tool[0] -ToolArguments @($tool[1])
        $report.tools[$tool[0]] = $entry
        if (-not $entry.found -or $entry.exitCode -ne 0) {
            $failures.Add("Required tool is missing or failed: $($tool[0])")
        }
    }
    $cmakeText = $report.tools['cmake'].text
    if ($null -ne $cmakeText -and $cmakeText -match 'cmake version ([0-9]+\.[0-9]+\.[0-9]+)') {
        if ([version]$Matches[1] -lt [version]'3.24.0') {
            $failures.Add('CMake 3.24 or newer is required by the checked-in build files.')
        }
    }
    else {
        $failures.Add('Could not establish the installed CMake version.')
    }
    $compiler = Get-Command cl -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $report.tools['cl'] = [ordered]@{ found = ($null -ne $compiler); fileVersion = $null }
    if ($null -ne $compiler) {
        $report.tools['cl'].fileVersion = (Get-Item -LiteralPath $compiler.Source).VersionInfo.FileVersion
    }
    else {
        $failures.Add('MSVC cl.exe is unavailable. Use an x64 Native Tools/Developer PowerShell environment.')
    }
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        $failures.Add('The MSVC developer environment does not report an x64 target.')
    }
    if ([string]::IsNullOrWhiteSpace($env:WindowsSDKVersion)) {
        $failures.Add('WindowsSDKVersion is missing from the developer environment.')
    }
    $vcpkgCommand = 'vcpkg'
    if (-not [string]::IsNullOrWhiteSpace($env:VCPKG_ROOT)) {
        $vcpkgCandidate = Join-Path $env:VCPKG_ROOT 'vcpkg.exe'
        if (Test-Path -LiteralPath $vcpkgCandidate -PathType Leaf) {
            $vcpkgCommand = $vcpkgCandidate
        }
        $report.vcpkgCheckout = Read-ToolVersion -Name 'git' -ToolArguments @('-C', $env:VCPKG_ROOT, 'rev-parse', 'HEAD')
    }
    $report.tools['vcpkg'] = Read-ToolVersion -Name $vcpkgCommand -ToolArguments @('version')
    $report.git = Read-ToolVersion -Name 'git' -ToolArguments @('-C', $repoRoot, 'rev-parse', 'HEAD')
}

$report.failures = @($failures.ToArray())
$report.checksPassed = ($failures.Count -eq 0)
$directory = Split-Path -Parent $OutputPath
[IO.Directory]::CreateDirectory($directory) | Out-Null
$json = $report | ConvertTo-Json -Depth 10
# CreateNew makes the no-overwrite rule atomic even with concurrent invocations.
$stream = [IO.File]::Open($OutputPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try {
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($json + [Environment]::NewLine)
    $stream.Write($bytes, 0, $bytes.Length)
}
finally {
    $stream.Dispose()
}
Write-Output "Environment report: $OutputPath"
if (-not $report.checksPassed) {
    foreach ($failure in $failures) { Write-Warning $failure }
    exit 2
}
Write-Output 'Environment checks passed. Application build/run and AT-N01 are still separate validations.'
exit 0
