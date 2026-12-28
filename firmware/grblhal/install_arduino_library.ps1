#requires -Version 5.1
<#
.SYNOPSIS
    Build and install this machine's grblHAL Teensy 4.x Arduino library.

.DESCRIPTION
    Copies the grblHAL_Teensy4 Arduino library from a grblHAL Teensy 4.x driver
    checkout to a scratch folder, applies this project's patches, adds the
    plugin_t41_display plugin, renames the library and installs it in the Arduino
    libraries folder.

    The driver checkout is NOT modified.

    Every T41U5XBB machine can have its own library name (and its own config), so
    several machines can share one Arduino installation without colliding.

.PARAMETER DriverRepo
    The grblHAL Teensy 4.x driver repository (the folder containing
    grblHAL_Teensy4\src\my_machine.h) or the grblHAL_Teensy4 folder itself.
    If omitted, the script prompts for it.

.PARAMETER LibraryName
    Name of the installed Arduino library. Default: RP-2415_T41U5XBB.
    Use a different name for every machine.

.PARAMETER ArduinoLibraries
    Arduino libraries folder. If omitted, the script prompts for it; pressing Enter
    accepts %USERPROFILE%\Documents\Arduino\libraries.

.PARAMETER Force
    Replace an existing <LibraryName> library without asking.

.PARAMETER EnableBacklashCompensation
    Also apply patches\backlash_compensation.patch and
    patches\backlash_direction_fix.patch. This compiles in grblHAL's native
    $160-$162 backlash compensation and adds the local reset/stop direction
    resync fix. It changes the settings layout, so back up settings first and
    expect to restore them after flashing. Read docs\servo-and-backlash.md
    before using it.

.EXAMPLE
    .\install_arduino_library.ps1

.EXAMPLE
    .\install_arduino_library.ps1 -DriverRepo ..\..\..\iMXRT1062 -Force

.EXAMPLE
    .\install_arduino_library.ps1 -DriverRepo ..\..\..\iMXRT1062 -EnableBacklashCompensation -Force
#>
[CmdletBinding()]
param(
    [string]$DriverRepo,
    [string]$LibraryName = 'RP-2415_T41U5XBB',
    [string]$ArduinoLibraries,
    [switch]$Force,
    [switch]$EnableBacklashCompensation
)

$ErrorActionPreference = 'Stop'

$patchDir  = Join-Path $PSScriptRoot 'patches'
$pluginDir = Join-Path $PSScriptRoot 'plugin_t41_display'
$patchNames = @('my_machine.h.patch', 'T41U5XBB_map.h.patch')
if ($EnableBacklashCompensation) {
    $patchNames += 'backlash_compensation.patch'
    $patchNames += 'backlash_direction_fix.patch'
}

function Stop-WithError([string]$Message) {
    Write-Host ''
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

function Read-Trimmed([string]$Prompt) {
    $answer = Read-Host $Prompt
    if ($null -eq $answer) { return '' }
    $answer = $answer.Trim()
    if ($answer.Length -ge 2) {
        $first = $answer.Substring(0, 1)
        $last  = $answer.Substring($answer.Length - 1, 1)
        if (($first -eq '"' -and $last -eq '"') -or ($first -eq "'" -and $last -eq "'")) {
            $answer = $answer.Substring(1, $answer.Length - 2).Trim()
        }
    }
    return $answer
}

# ---------------------------------------------------------------------------
# 1. The driver repository
# ---------------------------------------------------------------------------
if ([string]::IsNullOrWhiteSpace($DriverRepo)) {
    Write-Host ''
    Write-Host 'grblHAL Teensy 4.x driver repository' -ForegroundColor Cyan
    Write-Host '  The folder containing grblHAL_Teensy4\src\my_machine.h'
    Write-Host '  (for example an iMXRT1062 checkout).'
    $DriverRepo = Read-Trimmed 'Driver repo path'
}
if ([string]::IsNullOrWhiteSpace($DriverRepo)) {
    Stop-WithError 'No driver repository path was given.'
}
if (-not (Test-Path -LiteralPath $DriverRepo -PathType Container)) {
    Stop-WithError "Driver repository not found: $DriverRepo"
}

$DriverRepo = (Resolve-Path -LiteralPath $DriverRepo).Path
$librarySource = $null
$candidate = Join-Path $DriverRepo 'grblHAL_Teensy4'
if (Test-Path -LiteralPath (Join-Path $candidate 'src\my_machine.h')) {
    $librarySource = $candidate
} elseif (Test-Path -LiteralPath (Join-Path $DriverRepo 'src\my_machine.h')) {
    $librarySource = $DriverRepo
}
if ($null -eq $librarySource) {
    Stop-WithError ("This does not look like a grblHAL Teensy 4.x driver: " +
        "grblHAL_Teensy4\src\my_machine.h was not found under '$DriverRepo'.")
}

# The driver uses git submodules for src\grbl, src\sdcard, src\plugins ...
foreach ($req in @('src\grbl\grbl.h', 'src\sdcard\fs_stream.h', 'src\plugins')) {
    if (-not (Test-Path -LiteralPath (Join-Path $librarySource $req))) {
        Stop-WithError ("The driver's submodules look incomplete (missing $req). " +
            "In the driver repository run: git submodule update --init --recursive")
    }
}
foreach ($name in $patchNames) {
    if (-not (Test-Path -LiteralPath (Join-Path $patchDir $name))) {
        Stop-WithError "Patch file not found: $patchDir\$name"
    }
}
if (-not (Test-Path -LiteralPath $pluginDir -PathType Container)) {
    Stop-WithError "Plugin folder not found: $pluginDir"
}

$git = Get-Command 'git.exe' -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($null -eq $git) {
    Stop-WithError ("git was not found on PATH. Install Git for Windows (its 'git apply' is used " +
        "to apply the patches), or follow the manual method in firmware\grblhal\INSTALL.md.")
}

# ---------------------------------------------------------------------------
# 2. Arduino libraries folder and library name
# ---------------------------------------------------------------------------
if ([string]::IsNullOrWhiteSpace($ArduinoLibraries)) {
    $myDocs = [Environment]::GetFolderPath('MyDocuments')
    if ([string]::IsNullOrWhiteSpace($myDocs)) { $myDocs = Join-Path $env:USERPROFILE 'Documents' }
    $defaultLibraries = Join-Path $myDocs 'Arduino\libraries'
    Write-Host ''
    Write-Host 'Arduino libraries folder' -ForegroundColor Cyan
    $answer = Read-Trimmed ("  path [{0}]" -f $defaultLibraries)
    if ([string]::IsNullOrWhiteSpace($answer)) { $ArduinoLibraries = $defaultLibraries }
    else { $ArduinoLibraries = $answer }
}
if ([string]::IsNullOrWhiteSpace($ArduinoLibraries)) {
    Stop-WithError 'No Arduino libraries folder was given.'
}
if (-not (Test-Path -LiteralPath $ArduinoLibraries -PathType Container)) {
    Write-Host ("Creating Arduino libraries folder: {0}" -f $ArduinoLibraries)
    New-Item -ItemType Directory -Path $ArduinoLibraries -Force | Out-Null
}

if (-not $PSBoundParameters.ContainsKey('LibraryName')) {
    Write-Host ''
    Write-Host 'Library name (this is what File > Examples shows)' -ForegroundColor Cyan
    $answer = Read-Trimmed ("  name [{0}]" -f $LibraryName)
    if (-not [string]::IsNullOrWhiteSpace($answer)) { $LibraryName = $answer }
}
if ($LibraryName -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
    Stop-WithError ("Library name must start with a letter/digit and contain only " +
        "letters, digits, '.', '_' or '-'. Got: $LibraryName")
}

$dest = Join-Path $ArduinoLibraries $LibraryName
if ((Test-Path -LiteralPath $dest) -and -not $Force) {
    $answer = Read-Trimmed ("'{0}' already exists. Overwrite it? [y/N]" -f $dest)
    if ($answer -notmatch '^(?i:y|yes)$') {
        Write-Host 'Cancelled - nothing was changed.'
        exit 0
    }
}

# ---------------------------------------------------------------------------
# 3. Stage, patch, add the plugin, rename, install
# ---------------------------------------------------------------------------
$stage = Join-Path ([System.IO.Path]::GetTempPath()) ('grblhal-' + $LibraryName + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8))

try {
    Write-Host ''
    Write-Host 'Staging a copy of the driver library...'
    Copy-Item -LiteralPath $librarySource -Destination $stage -Recurse -Force

    # Submodule folders carry .git pointer files; drop them from the copy.
    Get-ChildItem -LiteralPath $stage -Force -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -eq '.git' } |
        Remove-Item -Force -Recurse -ErrorAction SilentlyContinue

    foreach ($name in $patchNames) {
        $patch = Join-Path $patchDir $name
        $eap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        $output = & $git.Source -C $stage apply --whitespace=nowarn $patch 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = $eap
        if ($rc -ne 0) {
            throw ("git apply failed for {0}:`n{1}" -f $name, $output.Trim())
        }
        Write-Host ("  applied {0}" -f $name)
    }

    # Add this project's display plugin (grblHAL plugins live in src\plugins).
    $pluginDst = Join-Path $stage 'src\plugins\plugin_t41_display'
    if (Test-Path -LiteralPath $pluginDst) { Remove-Item -LiteralPath $pluginDst -Recurse -Force }
    Copy-Item -LiteralPath $pluginDir -Destination $pluginDst -Recurse -Force
    if (-not (Test-Path -LiteralPath (Join-Path $pluginDst 'plugin_t41_display.c'))) {
        throw 'plugin_t41_display.c was not copied.'
    }
    Write-Host '  added plugin_t41_display'

    # The Arduino IDE lists examples under the library name. Give this machine its
    # own name so several machine configs can coexist side by side.
    $propsPath = Join-Path $stage 'library.properties'
    if (-not (Test-Path -LiteralPath $propsPath)) { throw 'library.properties not found in the driver library.' }
    $props = [System.IO.File]::ReadAllText($propsPath)
    if ($props -notmatch '(?m)^name=') { throw 'library.properties has no name= line.' }
    $props = $props -replace '(?m)^name=[^\r\n]*', ('name=' + $LibraryName)
    [System.IO.File]::WriteAllText($propsPath, $props)

    $jsonPath = Join-Path $stage 'library.json'
    if (Test-Path -LiteralPath $jsonPath) {
        $json = [System.IO.File]::ReadAllText($jsonPath)
        $rx = [regex]'"name"\s*:\s*"[^"]*"'
        $json = $rx.Replace($json, ('"name": "' + $LibraryName + '"'), 1)
        [System.IO.File]::WriteAllText($jsonPath, $json)
    }

    # Sanity check: the important switches must have survived the patching.
    $mm = [System.IO.File]::ReadAllText((Join-Path $stage 'src\my_machine.h'))
    $requiredSettings = @(
        '#define BOARD_T41U5XBB',
        '#define KEYPAD_ENABLE           2',
        '#define DISPLAY_ENABLE          250',
        '#define MOTOR_FAULT_ENABLE      1',
        '#define SERIAL1_PORT            6',
        '#define ETHERNET_ENABLE         1',
        '#define SDCARD_ENABLE           2',
        '#define HOMING_PULLOFF_ENABLE   1',
        '#define TELNET_ENABLE        1',
        '#define NETWORK_IPMODE          0')
    foreach ($needle in $requiredSettings) {
        if ($mm.IndexOf($needle) -lt 0) {
            throw ("The patched my_machine.h is missing expected setting: " + $needle)
        }
    }
    if ($EnableBacklashCompensation) {
        $coreConfig = [System.IO.File]::ReadAllText((Join-Path $stage 'src\grbl\config.h'))
        if ($coreConfig.IndexOf('#define ENABLE_BACKLASH_COMPENSATION On') -lt 0) {
            throw 'The patched src\grbl\config.h does not enable ENABLE_BACKLASH_COMPENSATION.'
        }
        $motionControl = [System.IO.File]::ReadAllText((Join-Path $stage 'src\grbl\motion_control.c'))
        if ($motionControl.IndexOf('st_get_last_dir') -lt 0) {
            throw 'The patched motion_control.c is missing the backlash direction resync fix.'
        }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $stage 'examples\grblHAL_Teensy4_Upload\grblHAL_Teensy4_Upload.ino'))) {
        throw 'The library has no examples\grblHAL_Teensy4_Upload\grblHAL_Teensy4_Upload.ino sketch.'
    }

    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    Copy-Item -LiteralPath $stage -Destination $dest -Recurse -Force
    if (-not (Test-Path -LiteralPath (Join-Path $dest 'library.properties'))) {
        throw "The library could not be installed at $dest"
    }
}
catch {
    Write-Host ''
    Write-Host ("ERROR: " + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
finally {
    if ($stage -and (Test-Path -LiteralPath $stage)) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host ''
Write-Host ("Installed '{0}'" -f $LibraryName) -ForegroundColor Green
Write-Host ("  {0}" -f $dest)

if ($EnableBacklashCompensation) {
    Write-Host ''
    Write-Host 'Backlash compensation ($160-$162) is compiled in.' -ForegroundColor Yellow
    Write-Host '  This changes the settings layout. Back up the controller settings before flashing and' -ForegroundColor Yellow
    Write-Host '  verify every axis setting after flashing. Compensation values default to 0 (off).' -ForegroundColor Yellow
    Write-Host '  See docs\servo-and-backlash.md for the settings-reset warning and known upstream issues.' -ForegroundColor Yellow
}

# Arduino resolves an include name to ONE library. Every grblHAL Teensy machine build
# provides grblHAL_Teensy4.h, so other grblHAL libraries in this sketchbook will compete.
$conflicts = @()
foreach ($d in (Get-ChildItem -LiteralPath $ArduinoLibraries -Directory -ErrorAction SilentlyContinue)) {
    if (($d.FullName -ne $dest) -and
        (Test-Path -LiteralPath (Join-Path $d.FullName 'src\grblHAL_Teensy4.h'))) {
        $conflicts += $d.Name
    }
}
if ($conflicts.Count -gt 0) {
    Write-Host ''
    Write-Host 'WARNING: another library in this Arduino libraries folder also provides grblHAL_Teensy4.h:' -ForegroundColor Yellow
    foreach ($c in $conflicts) { Write-Host ("  {0}" -f $c) -ForegroundColor Yellow }
    Write-Host 'Arduino uses only one library for a header and may pick the other one.' -ForegroundColor Yellow
    Write-Host 'Keep only the library for the machine you are flashing in this sketchbook, or' -ForegroundColor Yellow
    Write-Host 'use a separate Arduino sketchbook per machine (see firmware\grblhal\INSTALL.md).' -ForegroundColor Yellow
}

Write-Host ''
Write-Host 'Next steps:' -ForegroundColor Cyan
Write-Host '  1. Open Arduino IDE (restart it if it was already running).'
Write-Host '  2. Tools > Board > Teensy > Teensy 4.1'
Write-Host ("  3. File > Examples > {0} > grblHAL_Teensy4_Upload" -f $LibraryName)
Write-Host '  4. Tools > Port: select the board port, then click Upload.'
Write-Host ''
Write-Host 'For another machine, run this script again with a different -LibraryName (and its own patches).'
