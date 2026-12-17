#Requires -RunAsAdministrator

[CmdletBinding()]
param(
    [string]$ExecutablePath = (Join-Path $PSScriptRoot '..\build\Release\AlpacaMultiSwitchHub.exe'),
    [string]$InstallDirectory = (Join-Path $env:ProgramFiles 'AlpacaMultiSwitchHub'),
    [string]$ConfigDirectory = (Join-Path $env:ProgramData 'AlpacaMultiSwitchHub'),
    [switch]$Start
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$ServiceName = 'AlpacaMultiSwitchHub'
$ExecutablePath = [System.IO.Path]::GetFullPath($ExecutablePath)

if (-not (Test-Path -LiteralPath $ExecutablePath -PathType Leaf)) {
    throw "Executable not found: $ExecutablePath"
}

New-Item -ItemType Directory -Path $InstallDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $ConfigDirectory -Force | Out-Null

Copy-Item -LiteralPath $ExecutablePath -Destination $InstallDirectory -Force

$sourceWebDirectory = Join-Path (Split-Path -Parent $ExecutablePath) 'web'
$targetWebDirectory = Join-Path $InstallDirectory 'web'
if (-not (Test-Path -LiteralPath $sourceWebDirectory -PathType Container)) {
    throw "Web directory not found beside executable: $sourceWebDirectory"
}
New-Item -ItemType Directory -Path $targetWebDirectory -Force | Out-Null
Copy-Item -Path (Join-Path $sourceWebDirectory '*') -Destination $targetWebDirectory -Recurse -Force

$installedExecutable = Join-Path $InstallDirectory 'AlpacaMultiSwitchHub.exe'
$configPath = Join-Path $ConfigDirectory 'profiles.json'
$serviceConfigPath = Join-Path $ConfigDirectory 'service.json'
$serviceTemplatePath = Join-Path $PSScriptRoot '..\service.json'
if (-not (Test-Path -LiteralPath $serviceTemplatePath -PathType Leaf)) {
    throw "Service configuration template not found: $serviceTemplatePath"
}
$serviceSettings = Get-Content -LiteralPath $serviceTemplatePath -Raw | ConvertFrom-Json
$serviceSettings.configPath = $configPath
$serviceSettings.webRoot = $targetWebDirectory
$serviceJson = $serviceSettings | ConvertTo-Json
[System.IO.File]::WriteAllText(
    $serviceConfigPath,
    $serviceJson,
    (New-Object System.Text.UTF8Encoding($false)))
$binaryPathName = '"{0}" --service --service-config "{1}"' -f $installedExecutable, $serviceConfigPath

$existingService = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
if ($null -ne $existingService) {
    if ($existingService.Status -ne 'Stopped') {
        Stop-Service -Name $ServiceName -Force
    }
    & sc.exe delete $ServiceName | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to remove the existing $ServiceName service."
    }
}

New-Service -Name $ServiceName `
    -BinaryPathName $binaryPathName `
    -DisplayName $ServiceName `
    -Description 'Discovers and combines ASCOM Alpaca Switch devices.' `
    -StartupType Automatic | Out-Null

if ($Start) {
    Start-Service -Name $ServiceName
}

Write-Host "Installed $ServiceName service."
Write-Host "Executable: $installedExecutable"
Write-Host "Config:     $configPath"
Write-Host "Web root:   $targetWebDirectory"
