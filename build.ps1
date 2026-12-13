# Build CalendarUI and deploy the .dll and its data into the MO2 mod folders
# listed in deploy.ps1.
#
# Usage:  .\build.ps1            # incremental release build
#         .\build.ps1 -Configure # re-run CMake configure first
#         .\build.ps1 -Clean     # wipe the build tree and start over

param(
    [switch]$Configure,
    [switch]$Clean
)

# Continue, not Stop: CMake and Ninja write ordinary progress to stderr, and
# PowerShell surfaces native-command stderr as NativeCommandError. Under 'Stop'
# that aborts a build that is actually succeeding. Real failures are caught by
# checking $LASTEXITCODE after each step instead.
$ErrorActionPreference = 'Continue'

# --- Environment -------------------------------------------------------------

$env:VCPKG_ROOT = 'C:\vcpkg'

# Deployment is done HERE, from deploy.ps1's list of mod folders -- not by
# CMake. CMakeLists can still deploy to a single folder when SKYRIM_MODS_FOLDER
# is set, which suits someone building it on their own; this script clears it
# so the two mechanisms never both copy, and so a stale variable in the user
# environment cannot send files somewhere the list does not name.
Remove-Item Env:SKYRIM_MODS_FOLDER -ErrorAction SilentlyContinue
Remove-Item Env:SKYRIM_FOLDER -ErrorAction SilentlyContinue
Remove-Item Env:CALENDARUI_MOD_FOLDER -ErrorAction SilentlyContinue

. (Join-Path $PSScriptRoot 'deploy.ps1')

Set-Location $PSScriptRoot

# Enter the MSVC developer environment. Enter-VsDevShell is required rather
# than just calling cl.exe: the vcpkg toolchain needs the full INCLUDE/LIB
# environment, not merely the compiler on PATH.
# ProgramFiles(x86) is missing from some launched environments (Git Bash
# drops variables with parentheses in the name), hence the literal fallback.
$programFilesX86 = if (${env:ProgramFiles(x86)}) { ${env:ProgramFiles(x86)} } else { 'C:\Program Files (x86)' }
$vswhere = "$programFilesX86\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -property installationPath

# -latest only lists instances the installer considers COMPLETE. An update that
# was interrupted leaves VS fully usable but unregistered (vswhere reports
# isComplete 0), and -latest then returns nothing at all. Fall back to any
# instance on disk rather than refusing to build; repairing VS from the
# Visual Studio Installer clears the warning.
if (-not $vsPath) {
    $vsPath = & $vswhere -all -products * -property installationPath | Select-Object -Last 1
    if ($vsPath) {
        Write-Warning ("Visual Studio at $vsPath is registered as incomplete; using it anyway. " +
                       "Run Repair in the Visual Studio Installer to fix this.")
    }
}
if (-not $vsPath) { throw 'Visual Studio not found via vswhere.' }

Import-Module "$vsPath\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation `
    -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null

# --- Build -------------------------------------------------------------------

if ($Clean -and (Test-Path 'build')) {
    Write-Host 'Removing build tree...' -ForegroundColor Yellow
    Remove-Item 'build' -Recurse -Force
}

if ($Configure -or $Clean -or -not (Test-Path 'build/release')) {
    Write-Host 'Configuring...' -ForegroundColor Cyan
    cmake --preset release
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
}

# Every AS2 callback registered with GameDelegate.addCallBack must be pushed
# with FxDelegate::Invoke, never GFxMovieView::Invoke.
#
# GFxMovieView::Invoke resolves by movie path and simply finds nothing for a
# delegate callback -- it fails silently, so the menu just never receives the
# data. This has already been hit twice in this project (setCalendarData, then
# setKeys), which is why it is checked rather than remembered.
$menuSrc = Get-Content (Join-Path $PSScriptRoot 'src\CalendarMenu.cpp') -Raw
if ($menuSrc -match 'uiMovie->Invoke\(') {
    throw ("Build aborted: src/CalendarMenu.cpp calls uiMovie->Invoke(). The AS2 side " +
           "registers its callbacks with GameDelegate.addCallBack, which " +
           "GFxMovieView::Invoke cannot reach -- it fails silently. Use " +
           "RE::FxDelegate::Invoke(uiMovie.get(), name, args) instead.")
}

Write-Host 'Building...' -ForegroundColor Cyan
cmake --build build/release --config Release
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }

# --- Deploy ------------------------------------------------------------------

# The .dll, then the data that ships beside it: the INI (merged, so the
# player's settings survive), the event JSON, translations, Tween Menu
# integration files -- and the movie, if build-swf.ps1 has put one in dist/.
#
# The data is copied on every run, not only when the .dll relinked: a
# translator who changes only a .txt must still see it reach the game.
$dll = Join-Path $PSScriptRoot 'build\release\CalendarUI.dll'
if (-not (Test-Path -LiteralPath $dll)) { throw "Build reported success but $dll is missing." }

$dist = Join-Path $PSScriptRoot 'dist\CalendarUI'
Copy-FileToTargets $dll 'SKSE\Plugins\CalendarUI.dll'
Copy-ToTargets (Join-Path $dist 'SKSE\Plugins') 'SKSE\Plugins'
Copy-ToTargets (Join-Path $dist 'Interface') 'Interface'

if (-not (Test-Path -LiteralPath (Join-Path $dist 'Interface\CalendarUI.swf'))) {
    Write-Warning ("dist has no CalendarUI.swf, so the movie was not deployed. " +
                   "Run flash\build-swf.ps1 -Deploy.")
}
