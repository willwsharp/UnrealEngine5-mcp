<#
.SYNOPSIS
  Build the UnrealEngineMCP plugin, back up the installed copy, and install the new build.

.DESCRIPTION
  1. Check that no editor is running (it locks the plugin DLL) and that enough memory is free.
  2. Run RunUAT BuildPlugin into a fresh output folder.
  3. Check the build log and the DLL.
  4. Back up the installed plugin, then copy Binaries, Source and the .uplugin over it.

  Build parallelism comes from %APPDATA%\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml
  (bAllowUBAExecutor=false, MaxParallelActions=2). UBA stalls waiting for memory on a 15 GB PC.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File C:\Tools\UnrealEngine5-mcp\Tools\Build-And-Install-Plugin.ps1
  powershell -ExecutionPolicy Bypass -File ...\Build-And-Install-Plugin.ps1 -SkipInstall   # build only
#>
param(
    [string]$EngineRoot = 'C:\Program Files\Epic Games\UE_5.6',
    [string]$PluginDir  = (Join-Path (Split-Path $PSScriptRoot -Parent) 'Plugins\UnrealEngineMCP'),
    [string]$OutRoot    = 'C:\Tools',
    [double]$MinCommitHeadroomGB = 3.0,
    [switch]$SkipInstall
)

$ErrorActionPreference = 'Stop'
$stamp    = Get-Date -Format 'yyyy-MM-dd-HHmmss'
$outDir   = Join-Path $OutRoot "UnrealEngineMCP-built-$stamp"
$logFile  = Join-Path $OutRoot "UnrealEngineMCP-build-$stamp.log"
$install  = Join-Path $EngineRoot 'Engine\Plugins\Marketplace\UnrealEngineMCP'
$config   = Join-Path $env:APPDATA 'Unreal Engine\UnrealBuildTool\BuildConfiguration.xml'

function Fail($msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }

# 1. Preconditions
$editors = Get-Process -Name 'UnrealEditor', 'UnrealEditor-Cmd' -ErrorAction SilentlyContinue
if ($editors -and -not $SkipInstall) { Fail "An Unreal editor is running (PID $($editors.Id -join ', ')). Close it first. It locks the plugin DLL." }
if (Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'dotnet.exe' -and $_.CommandLine -match 'BuildPlugin|UnrealBuildTool' }) {
    Fail 'Another build is already running (AutomationTool allows only one at a time).'
}
if (-not (Test-Path $PluginDir)) { Fail "Plugin folder not found: $PluginDir" }
$uat = Join-Path $EngineRoot 'Engine\Build\BatchFiles\RunUAT.bat'
if (-not (Test-Path $uat)) { Fail "RunUAT.bat not found: $uat" }

if (-not (Test-Path $config) -or -not (Select-String -Path $config -Pattern 'bAllowUBAExecutor>\s*false' -Quiet)) {
    Write-Host "WARNING: $config does not turn UBA off. The build may stall on 'memory pressure'." -ForegroundColor Yellow
}

$os = Get-CimInstance Win32_OperatingSystem
$freeGB     = [math]::Round($os.FreePhysicalMemory / 1MB, 1)
$headroomGB = [math]::Round($os.FreeVirtualMemory / 1MB, 1)   # RAM + pagefile not yet committed
Write-Host ("Free RAM: {0} GB. Commit headroom: {1} GB." -f $freeGB, $headroomGB)
if ($headroomGB -lt $MinCommitHeadroomGB) {
    Write-Host ("WARNING: only {0} GB of commit headroom (want {1}). Close apps (browsers, Discord, Spotify, Steam, extra editors) or compiles may fail." -f $headroomGB, $MinCommitHeadroomGB) -ForegroundColor Yellow
}

# 2. Build
Write-Host "Building into $outDir"
Write-Host "Log: $logFile"
$buildArgs = @('BuildPlugin', "-Plugin=$PluginDir\UnrealEngineMCP.uplugin", "-Package=$outDir", '-TargetPlatforms=Win64', '-Rocket')
$sw = [Diagnostics.Stopwatch]::StartNew()
& $uat @buildArgs *> $logFile
$exit = $LASTEXITCODE
$sw.Stop()
Write-Host ("Build finished in {0:N0} s, exit code {1}" -f $sw.Elapsed.TotalSeconds, $exit)

# 3. Check result
$dll = Join-Path $outDir 'Binaries\Win64\UnrealEditor-UnrealEngineMCP.dll'
if ($exit -ne 0 -or -not (Select-String -Path $logFile -Pattern 'BUILD SUCCESSFUL' -Quiet) -or -not (Test-Path $dll)) {
    Write-Host 'Build FAILED. Last compile errors:' -ForegroundColor Red
    Select-String -Path $logFile -Pattern 'error C|error :|Error:' | Select-Object -Last 15 | ForEach-Object { $_.Line }
    Fail "See $logFile"
}
Write-Host "Build OK: $dll" -ForegroundColor Green

if ($SkipInstall) { Write-Host 'SkipInstall set: not installing.'; exit 0 }

# 4. Back up and install
$backup = Join-Path $OutRoot "UnrealEngineMCP-installed-backup-$stamp"
Copy-Item $install $backup -Recurse
Write-Host "Backed up installed plugin to $backup"
Remove-Item (Join-Path $install 'Binaries'), (Join-Path $install 'Source') -Recurse -Force
Copy-Item (Join-Path $outDir 'Binaries'), (Join-Path $outDir 'Source'), (Join-Path $outDir 'UnrealEngineMCP.uplugin') $install -Recurse -Force
$mismatch = Compare-Object (Get-ChildItem (Join-Path $outDir 'Source') -Recurse -File | ForEach-Object { $_.FullName.Substring($outDir.Length) }) `
                           (Get-ChildItem (Join-Path $install 'Source') -Recurse -File | ForEach-Object { $_.FullName.Substring($install.Length) })
if ($mismatch) { Fail 'Installed Source does not match the build output.' }
Write-Host "Installed to $install" -ForegroundColor Green
Write-Host 'Restart the Python MCP server (/mcp reconnect) if tools were added or changed.'
