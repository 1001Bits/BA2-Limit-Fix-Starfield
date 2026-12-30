[CmdletBinding()]
param(
    [Parameter()]
    [string] $Destination
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repositoryRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ([string]::IsNullOrWhiteSpace($Destination)) {
    $Destination = Join-Path $repositoryRoot 'external\CommonLibSF'
}
$Destination = [IO.Path]::GetFullPath($Destination)

$commonLibCommit = '186654e4a39e4792c7f4353655b0763b73640d11'
$sharedCommit = 'af93af74e9a572aa2af9b10ea9fdd73bf80b3c9c'
$commonLibUrl = 'https://github.com/libxse/commonlibsf.git'
$sharedUrl = 'https://github.com/libxse/commonlib-shared.git'
$commonLibPatch = Join-Path $repositoryRoot 'patches\CommonLibSF.patch'
$sharedPatch = Join-Path $repositoryRoot 'patches\commonlib-shared.patch'
$commonLibCMake = Join-Path $repositoryRoot 'patches\CommonLibSF.CMakeLists.txt'
$sharedCMake = Join-Path $repositoryRoot 'patches\commonlib-shared.CMakeLists.txt'

function Invoke-Git {
    param(
        [Parameter(Mandatory)]
        [string[]] $Argument,

        [Parameter()]
        [string] $WorkingDirectory
    )

    if ([string]::IsNullOrWhiteSpace($WorkingDirectory)) {
        & git @Argument
    } else {
        & git -C $WorkingDirectory @Argument
    }
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Argument -join ' ') failed with exit code $LASTEXITCODE."
    }
}

function Get-GitOutput {
    param(
        [Parameter(Mandatory)]
        [string] $WorkingDirectory,

        [Parameter(Mandatory)]
        [string[]] $Argument
    )

    $output = & git -C $WorkingDirectory @Argument
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Argument -join ' ') failed with exit code $LASTEXITCODE."
    }
    return ($output | Out-String).Trim()
}

function Apply-PatchOnce {
    param(
        [Parameter(Mandatory)]
        [string] $WorkingDirectory,

        [Parameter(Mandatory)]
        [string] $Patch
    )

    & git -C $WorkingDirectory apply --check $Patch 2>$null
    if ($LASTEXITCODE -eq 0) {
        Invoke-Git -WorkingDirectory $WorkingDirectory -Argument @('apply', $Patch)
        return
    }

    & git -C $WorkingDirectory apply --reverse --check $Patch 2>$null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "Already applied: $Patch"
        return
    }

    throw "Patch cannot be applied cleanly and is not already present: $Patch"
}

if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    throw 'Git is required but was not found in PATH.'
}

if (-not [IO.Directory]::Exists($Destination)) {
    $parent = [IO.Path]::GetDirectoryName($Destination)
    [IO.Directory]::CreateDirectory($parent) | Out-Null
    Invoke-Git -Argument @('clone', $commonLibUrl, $Destination)
    Invoke-Git -WorkingDirectory $Destination -Argument @('checkout', '--detach', $commonLibCommit)
}

if (-not [IO.Directory]::Exists((Join-Path $Destination '.git'))) {
    throw "Destination is not a Git checkout: $Destination"
}

$origin = Get-GitOutput -WorkingDirectory $Destination -Argument @('remote', 'get-url', 'origin')
if ($origin -notmatch '(?i)(^|/)libxse/commonlibsf(?:\.git)?$') {
    throw "Unexpected CommonLibSF origin: $origin"
}

$head = Get-GitOutput -WorkingDirectory $Destination -Argument @('rev-parse', 'HEAD')
if ($head -ne $commonLibCommit) {
    throw "CommonLibSF must be at $commonLibCommit; found $head."
}

$sharedDirectory = Join-Path $Destination 'lib\commonlib-shared'
if (-not (Test-Path -LiteralPath (Join-Path $sharedDirectory '.git'))) {
    Invoke-Git -Argument @('clone', $sharedUrl, $sharedDirectory)
    Invoke-Git -WorkingDirectory $sharedDirectory -Argument @('checkout', '--detach', $sharedCommit)
}

$sharedHead = Get-GitOutput -WorkingDirectory $sharedDirectory -Argument @('rev-parse', 'HEAD')
if ($sharedHead -ne $sharedCommit) {
    throw "commonlib-shared must be at $sharedCommit; found $sharedHead."
}

Apply-PatchOnce -WorkingDirectory $Destination -Patch $commonLibPatch
Apply-PatchOnce -WorkingDirectory $sharedDirectory -Patch $sharedPatch

Copy-Item -LiteralPath $commonLibCMake -Destination (Join-Path $Destination 'CMakeLists.txt') -Force
Copy-Item -LiteralPath $sharedCMake -Destination (Join-Path $sharedDirectory 'CMakeLists.txt') -Force

Write-Host "Prepared CommonLibSF at $Destination"
