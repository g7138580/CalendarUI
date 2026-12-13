# Deploys CalendarUI into every MO2 mod folder it is installed in.
#
# Dot-sourced by build.ps1 (DLL + data) and flash/build-swf.ps1 (the movie), so
# both scripts share ONE list of targets. They used to keep their own -- one
# through CMake's SKYRIM_MODS_FOLDER, one hardcoded -- and a target that moved
# in one and not the other left a stale file in the game that looked exactly
# like a code change not working.
#
# Override the list without editing this file by setting
# CALENDARUI_DEPLOY_TARGETS to mod folders separated by semicolons.

$script:DeployTargets = @(
    # Runtime 1.7.99, vanilla moons.
    'e:\Skyrim Modlists\Simonrim Essentials\mods\CalendarUI'
    # Runtime 1.6.1170, with Moons and Stars 2.0.2 -- the old-INI-key path.
    'e:\Skyrim Modlists\Winds of the North\mods\CalendarUI'
)

if ($env:CALENDARUI_DEPLOY_TARGETS) {
    $script:DeployTargets = $env:CALENDARUI_DEPLOY_TARGETS -split ';' | Where-Object { $_ }
}

# The mod folders to write to.
#
# The folder itself may be created -- a first deploy into a modlist has to --
# but the modlist's "mods" directory must already exist. A typo or a modlist
# that has since been removed is then a warning rather than a fresh directory
# tree somewhere MO2 will never look.
function Get-DeployTargets {
    foreach ($target in $script:DeployTargets) {
        $mods = Split-Path $target -Parent
        if (-not (Test-Path -LiteralPath $mods)) {
            Write-Warning "Skipping ${target}: $mods does not exist."
            continue
        }
        if (-not (Test-Path -LiteralPath $target)) {
            New-Item -ItemType Directory -Force -Path $target | Out-Null
            Write-Warning ("Created $target. MO2 lists a new folder as DISABLED: " +
                           "enable it in the left pane before testing.")
        }
        $target
    }
}

# The shipped CalendarUI.ini with the player's existing values carried over.
#
# Copying the INI over an installed one silently reset every setting -- the
# hotkey included, so the menu "stopped opening" after an update. Instead the
# new file is the base (so new keys and their comments arrive) and each key the
# old file set is written back:
#
#   * a key the new file has keeps the new file's position, with the old value;
#   * a key the new file only shows commented out (";Hotkey=0x26") is
#     uncommented and given the old value;
#   * a key the new file does not mention at all is appended to its section,
#     marked as carried over, so nothing the player set is thrown away.
function Merge-CalendarIni([string]$TemplatePath, [string]$ExistingPath) {
    $template = [IO.File]::ReadAllLines($TemplatePath)
    if (-not (Test-Path -LiteralPath $ExistingPath)) { return ,$template }

    # [section] -> ordered key -> value, from the installed file.
    $old = [ordered]@{}
    $section = ''
    foreach ($line in [IO.File]::ReadAllLines($ExistingPath)) {
        if ($line -match '^\s*\[([^\]]+)\]') { $section = $Matches[1].Trim().ToLower(); continue }
        if ($line -match '^\s*([A-Za-z][\w]*)\s*=(.*)$') {
            if (-not $old.Contains($section)) { $old[$section] = [ordered]@{} }
            $old[$section][$Matches[1]] = $Matches[2].Trim()
        }
    }

    $used = @{}
    $out = New-Object System.Collections.Generic.List[string]
    $section = ''

    # Keys the template never mentions, written at the end of their section.
    $flushLeftovers = {
        param($sec)
        if (-not $old.Contains($sec)) { return }
        foreach ($key in $old[$sec].Keys) {
            if ($used["$sec|$key"]) { continue }
            $out.Add("; kept from your previous CalendarUI.ini")
            $out.Add("$key=$($old[$sec][$key])")
            $used["$sec|$key"] = $true
        }
    }

    foreach ($line in $template) {
        if ($line -match '^\s*\[([^\]]+)\]') {
            & $flushLeftovers $section
            $section = $Matches[1].Trim().ToLower()
            $out.Add($line)
            continue
        }

        if ($line -match '^\s*(;\s*)?([A-Za-z][\w]*)\s*=') {
            $key = $Matches[2]
            $sec = $old[$section]
            $match = if ($sec) { $sec.Keys | Where-Object { $_ -ieq $key } | Select-Object -First 1 }
            if ($match -and -not $used["$section|$match"]) {
                $out.Add("$key=$($sec[$match])")
                $used["$section|$match"] = $true
                continue
            }
        }

        $out.Add($line)
    }
    & $flushLeftovers $section

    # Whole sections the new file no longer has.
    foreach ($sec in $old.Keys) {
        $pending = @($old[$sec].Keys | Where-Object { -not $used["$sec|$_"] })
        if ($pending.Count -eq 0) { continue }
        $out.Add('')
        $out.Add("[$sec]")
        & $flushLeftovers $sec
    }

    return ,$out.ToArray()
}

# Copies a directory tree into each target, merging CalendarUI.ini instead of
# overwriting it. $Relative is where the tree lands inside the mod folder.
function Copy-ToTargets([string]$Source, [string]$Relative) {
    # Absolute and normalised, because the relative path of each file is cut
    # out of its FullName by length.
    $Source = (Resolve-Path -LiteralPath $Source).Path
    foreach ($target in Get-DeployTargets) {
        $dest = Join-Path $target $Relative
        Get-ChildItem -LiteralPath $Source -Recurse -File | ForEach-Object {
            $rel = $_.FullName.Substring($Source.TrimEnd('\').Length + 1)
            $to = Join-Path $dest $rel
            New-Item -ItemType Directory -Force -Path (Split-Path $to -Parent) | Out-Null

            if ($_.Name -ieq 'CalendarUI.ini') {
                $merged = Merge-CalendarIni $_.FullName $to
                # No BOM: GetPrivateProfileString would read one as part of the
                # first key.
                [IO.File]::WriteAllLines($to, $merged, (New-Object Text.UTF8Encoding($false)))
            } else {
                Copy-Item -LiteralPath $_.FullName -Destination $to -Force
            }
        }
        Write-Host "Deployed $Relative -> $target" -ForegroundColor Green
    }
}

# One file into each target, e.g. the .dll or the .swf.
function Copy-FileToTargets([string]$File, [string]$Relative) {
    foreach ($target in Get-DeployTargets) {
        $to = Join-Path $target $Relative
        New-Item -ItemType Directory -Force -Path (Split-Path $to -Parent) | Out-Null
        Copy-Item -LiteralPath $File -Destination $to -Force
        Write-Host "Deployed $Relative -> $target" -ForegroundColor Green
    }
}
