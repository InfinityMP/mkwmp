# The Windows half of a release (tools/release/release.sh's header): after `release.sh draft` made the draft
# v<version> (a test version, X.Y.Z-rc.N: alpha-v<version>) on the Mac (and built the server there), this builds the
# MKWMP mod for mkw-recomp and uploads it to the draft as ONE working file:
#
#   mkwmp-mod-build.zip    a WORKING FILE of the draft, never an asset: the mod's package as
#                          native/probe/build_plugin.py --package lays it out (mkwmp/ with mod.json, plugin/ with both
#                          systems' libraries, the voice and camera libraries, the updater, i18n/). make_zips.py checks
#                          it and publishes it as mkwmp-mod-<version>.zip; release.sh publish deletes the working file.
#
#   tools/release/windows.ps1 -Zig C:\tools\zig\zig.exe [-Version 1.7.0] [-Out C:\tmp\rel] [-NoUpload]
#
# Needs: Zig 0.15, Python, the voice library's sources (native/voice/fetch.py) and gh signed in to the repository.
# -Version defaults to VERSION (the repository's root), which must be the version release.sh drafted. Nothing here
# signs anything: the release key stays on the Mac.
param([string]$Version, [Parameter(Mandatory)][string]$Zig, [string]$Out, [string]$Python = 'python', [switch]$NoUpload)
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$file = (Get-Content -LiteralPath "$repo/VERSION" -Raw).Trim()
if (-not $Version) { $Version = $file }
if ($Version -ne $file) { throw "-Version $Version is not the repository's version ($file in VERSION)" }
# The draft's tag, as release.sh names it: v<version>, or alpha-v<version> for a test version (X.Y.Z-rc.N).
$tag = if ($Version -cmatch '^\d+\.\d+\.\d+$') { "v$Version" } elseif ($Version -cmatch '^\d+\.\d+\.\d+-rc\.(0|[1-9]\d*)$') { "alpha-v$Version" }
       else { throw "version ${Version}: a release is X.Y.Z, a test version X.Y.Z-rc.N" }
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) "mkwmp-release-$Version" }
if (Test-Path -LiteralPath $Out) { Remove-Item -LiteralPath $Out -Recurse -Force -Confirm:$false }
New-Item -ItemType Directory -Force $Out | Out-Null

# As .github/workflows/probe-linux.yml lays the mod out: both systems' voice and camera libraries, then the plugin and
# the package.
$steps = @(
    @("$repo/native/voice/build.py", '--zig', $Zig),
    @("$repo/native/voice/build.py", '--zig', $Zig, '--target', 'linux'),
    @("$repo/native/camera/build.py", '--zig', $Zig, '--target', 'windows'),
    @("$repo/native/camera/build.py", '--zig', $Zig, '--target', 'linux'),
    @("$repo/native/probe/build_plugin.py", '--zig', $Zig, '--target', 'all', '--package', '--version', $Version))
foreach ($step in $steps) {
    & $Python -I @step | Select-Object -Last 3
    if ($LASTEXITCODE -ne 0) { throw "native build failed: $($step -join ' ')" }
}
$zip = "$repo/native/probe/build/plugin/mkwmp-mod.zip"
if (-not (Test-Path -LiteralPath $zip)) { throw "build_plugin.py --package left no $zip" }
$work = Join-Path $Out 'mkwmp-mod-build.zip'
Copy-Item -LiteralPath $zip -Destination $work

Get-Item -LiteralPath $work | ForEach-Object { '{0,12:N0}  {1}' -f $_.Length, $_.Name }
if ($NoUpload) { Write-Host "not uploaded (-NoUpload): $work"; return }
& gh release upload $tag --clobber $work
if ($LASTEXITCODE -ne 0) { throw "gh release upload $tag failed (is the draft there? release.sh draft makes it)" }
Write-Host "uploaded to the draft $tag; next, on the Mac: tools/release/release.sh publish"
