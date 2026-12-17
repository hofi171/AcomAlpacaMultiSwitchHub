#Requires -RunAsAdministrator

[CmdletBinding()]
param(
    [switch]$RemoveInstallDirectory,
    [switch]$RemoveConfigDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$ServiceName = 'AlpacaMultiSwitchHub'
$InstallDirectory = Join-Path $env:ProgramFiles 'AlpacaMultiSwitchHub'
$ConfigDirectory = Join-Path $env:ProgramData 'AlpacaMultiSwitchHub'

$existingService = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
if ($null -eq $existingService) {
    Write-Host "Service $ServiceName is not installed."
} else {
    if ($existingService.Status -ne 'Stopped') {
        Stop-Service -Name $ServiceName -Force
    }

    & sc.exe delete $ServiceName | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to remove the $ServiceName service."
    }

    Write-Host "Removed $ServiceName service."
}

if ($RemoveInstallDirectory -and (Test-Path -LiteralPath $InstallDirectory)) {
    Remove-Item -LiteralPath $InstallDirectory -Recurse -Force
    Write-Host "Removed installation directory: $InstallDirectory"
}

if ($RemoveConfigDirectory -and (Test-Path -LiteralPath $ConfigDirectory)) {
    Remove-Item -LiteralPath $ConfigDirectory -Recurse -Force
    Write-Host "Removed configuration directory: $ConfigDirectory"
}
