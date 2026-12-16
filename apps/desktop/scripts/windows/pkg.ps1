param(
  [Parameter(Mandatory = $true)]
  [string]$Version,
  [ValidateSet("x64", "x86")]
  [string]$Arch = "x64",
  [switch]$Portable,
  [switch]$HostOnly,
  [switch]$SoporteRapido,
  [string]$BuildRoot = (Join-Path $PSScriptRoot "..\..\..\..\build")
)

$ErrorActionPreference = "Stop"

function Normalize-AppVersion {
  param(
    [Parameter(Mandatory = $true)]
    [string]$InputVersion
  )

  $prefix = ""
  $body = $InputVersion

  if ($body.StartsWith("v")) {
    $prefix = "v"
    $body = $body.Substring(1)
  }

  if ($body -match '^([0-9]+(\.[0-9]+){1,3})-([0-9]{8})-([0-9]+)$') {
    return "${prefix}$($Matches[1])-$($Matches[4])-$($Matches[3])"
  }

  return $InputVersion
}

function Convert-To-WindowsVersion {
  param(
    [Parameter(Mandatory = $true)]
    [string]$InputVersion
  )

  $body = $InputVersion -replace '^v', ''
  $baseMatch = [regex]::Match($body, '^[0-9]+(?:\.[0-9]+){0,3}')
  if (!$baseMatch.Success) {
    return "0.0.0.0"
  }

  $parts = [System.Collections.Generic.List[int]]::new()
  foreach ($part in $baseMatch.Value.Split('.')) {
    $value = [int]$part
    if ($value -gt 65535) {
      $value = 0
    }
    $parts.Add($value)
  }
  while ($parts.Count -lt 4) {
    $parts.Add(0)
  }

  return ($parts -join '.')
}

$normalizedVersion = Normalize-AppVersion -InputVersion $Version
$windowsVersion = Convert-To-WindowsVersion -InputVersion $normalizedVersion
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Arch = $Arch.ToLowerInvariant()
$releaseDir = (Resolve-Path -LiteralPath (Join-Path $BuildRoot "windows\$Arch\release")).Path

$application = Get-Item -LiteralPath (Join-Path $releaseDir "CrossDesk.exe")
if (($application.VersionInfo.FileDescription -eq "Torobyte Remote Portable") -ne $Portable.IsPresent) {
  throw "The CrossDesk build in $releaseDir does not match the requested package type."
}
if ($HostOnly -and $application.VersionInfo.FileDescription -ne "Torobyte Remote Host") {
  throw "Expected a Torobyte Remote Host build in $releaseDir (found: $($application.VersionInfo.FileDescription))."
}

# Check the application and runtime DLLs, not the NSIS bootstrap or the
# virtual display driver bundle (which deliberately contains both architectures).
$requiredFiles = @("CrossDesk.exe", "crossdesk_service.exe", "crossdesk_session_helper.exe",
    "crossdesk_privacy_cursor_helper.exe", "crossdesk_privacy_window.dll", "slint_cpp.dll", "wgc_plugin.dll")
if (!$Portable) { $requiredFiles += @("crossdesk_updater.exe", "crossdesk_unlock.dll") }
$payload = @(foreach ($name in $requiredFiles) { Join-Path $releaseDir $name })
$payload += @(Get-ChildItem -LiteralPath $releaseDir -File -Filter "*.dll" |
    Where-Object { $_.Name -notin $requiredFiles } | ForEach-Object FullName)
$expectedMachine = if ($Arch -eq "x86") { 0x014c } else { 0x8664 }
foreach ($file in $payload) {
  $reader = [System.IO.BinaryReader]::new([System.IO.File]::OpenRead($file))
  try {
    $reader.BaseStream.Position = 0x3c
    $reader.BaseStream.Position = $reader.ReadInt32()
    if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne $expectedMachine) {
      throw "Expected a Windows $Arch binary: $file"
    }
  } finally {
    $reader.Dispose()
  }
}

$driverDir = Join-Path $releaseDir "usbmmidd_v2"
foreach ($file in "deviceinstaller.exe", "deviceinstaller64.exe", "Win32\usbmmIdd.dll", "x64\usbmmIdd.dll") {
  if (!(Test-Path -LiteralPath (Join-Path $driverDir $file) -PathType Leaf)) {
    throw "Missing virtual display driver file: $driverDir\$file"
  }
}

if ($Portable) {
  $payload += $driverDir
  $archive = Join-Path $scriptDir "torobyte-remote-win-$Arch-portable-$normalizedVersion.zip"
  $temporary = Join-Path $scriptDir ("portable-" + [guid]::NewGuid() + ".zip")
  try {
    Compress-Archive -LiteralPath $payload -DestinationPath $temporary
    Move-Item -LiteralPath $temporary -Destination $archive -Force
  } finally {
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
  }
  return
}

if ($SoporteRapido) {
  $archive = Join-Path $scriptDir "torobyte-soporte-rapido-win-$Arch-$normalizedVersion.zip"
  $stageDir = Join-Path $scriptDir ("qs-stage-" + [guid]::NewGuid())
  $temporary = Join-Path $scriptDir ("qs-" + [guid]::NewGuid() + ".zip")
  try {
    New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $releaseDir "crossdesk.exe") -Destination (Join-Path $stageDir "Torobyte Soporte Rapido.exe") -Force
    foreach ($helper in "crossdesk_privacy_cursor_helper.exe") {
      $hp = Join-Path $releaseDir $helper
      if (Test-Path -LiteralPath $hp -PathType Leaf) {
        Copy-Item -LiteralPath $hp -Destination $stageDir -Force
      }
    }
    Get-ChildItem -LiteralPath $releaseDir -Filter "*.dll" -File | Where-Object { $_.Name -ne "crossdesk_unlock.dll" } | ForEach-Object {
      Copy-Item -LiteralPath $_.FullName -Destination $stageDir -Force
    }
    Compress-Archive -Path (Join-Path $stageDir "*") -DestinationPath $temporary
    Move-Item -LiteralPath $temporary -Destination $archive -Force
  } finally {
    if (Test-Path -LiteralPath $stageDir) { Remove-Item -LiteralPath $stageDir -Recurse -Force }
    if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force }
  }
  return
}

Push-Location $scriptDir
try {
  $nsisArgs = @(
    "/DVERSION=$normalizedVersion",
    "/DVERSION_NUMERIC=$windowsVersion",
    "/DTARGET_ARCH=$Arch",
    "/DAPP_BUILD_DIR=$releaseDir"
  )
  if ($HostOnly) {
    $nsisArgs += "/DHOST_ONLY=1"
  }
  & makensis @nsisArgs "nsis_script.nsi"
  if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
  }
} finally {
  Pop-Location
}
