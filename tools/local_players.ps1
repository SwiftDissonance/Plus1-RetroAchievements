# local_players.ps1: several copies of the game on one PC (splitscreen), offline or online together.
# Each copy is a local player with its own profile folder (settings, saves, logs) and its own input:
# player N plays with controller N (Plus1.ini input=padN), or the keyboard and mouse.
# The game folder's disc, voices, fonts and textures are shared.
# Online, each copy is its own player with its own Plus1_online.ini in its profile. The game makes it
# at the profile's first start from the game folder's: player 1 keeps the owner's identity and
# accounts, the others are new players without an account (docs\server-admin.md, "Several players
# on one PC"). This script starts no server and sets none.
#
#   powershell -ExecutionPolicy Bypass -File tools\local_players.ps1 [-Players 2] [-Keyboard 1]
#       [-GameDir <folder with InfinityPlus1.exe>] [-Fresh] [-GameArgs "<arguments for the game>"]
#
#   -Players   how many copies, 1..4 (default 2)
#   -Keyboard  which player gets the keyboard and mouse instead of a controller (0: nobody; default 1)
#   -GameDir   the game folder (default: the folder this script is in, else its parent)
#   -Fresh     make each profile again from the game folder's settings and saves (its
#              Plus1_online.ini stays, so each player stays the same player on servers)
#   -GameArgs  passed to every copy (e.g. "--hide-fps")
#
# Profiles: <game folder>\profiles\player<N>\. On first use (or with -Fresh) a profile gets a copy
# of the game folder's Plus1.ini and of its saves (GameData\ms\PSP\SAVEDATA); after that
# each copy keeps its own. The script sets input= in each profile and, when a profile is set to
# full screen, a 1280x720 window so the copies fit side by side. Each window's title ends in
# " - player N". Controllers: SDL's player number, on Windows the XInput slot (the lit LED on an
# Xbox controller); without player numbers, the N-th controller found. A copy reads its own
# keyboard keys only while its window is in front.
# Ours (clean-base), MIT.
param([int]$Players = 2, [int]$Keyboard = 1, [string]$GameDir, [switch]$Fresh, [string]$GameArgs = '')
if ($Players -lt 1 -or $Players -gt 4) { throw "-Players must be 1..4" }
if (-not $GameDir) {
  $GameDir = if (Test-Path (Join-Path $PSScriptRoot 'InfinityPlus1.exe')) { $PSScriptRoot } else { Split-Path $PSScriptRoot -Parent }
}
$GameDir = (Resolve-Path $GameDir).Path
$exe = Join-Path $GameDir 'InfinityPlus1.exe'
if (-not (Test-Path $exe)) { throw "no InfinityPlus1.exe in $GameDir (give -GameDir)" }
$ini0 = Join-Path $GameDir 'Plus1.ini'
if (-not (Test-Path $ini0) -and (Test-Path (Join-Path $GameDir 'psp2i_display.ini'))) { $ini0 = Join-Path $GameDir 'psp2i_display.ini' }   # its old name (the game renames it at its next start)
$saves0 = Join-Path $GameDir 'GameData\ms\PSP\SAVEDATA'

for ($n = 1; $n -le $Players; $n++) {
  $prof = Join-Path $GameDir "profiles\player$n"
  $ini = Join-Path $prof 'Plus1.ini'
  $old = Join-Path $prof 'psp2i_display.ini'   # its old name: renamed here, as the game would, so no setting is lost
  if ((Test-Path $old) -and -not (Test-Path $ini)) { Rename-Item $old 'Plus1.ini'; "player $n`: renamed psp2i_display.ini to Plus1.ini" }
  $new = $Fresh -or -not (Test-Path $prof)
  New-Item -ItemType Directory -Force $prof | Out-Null
  if ($new) {
    if (Test-Path $ini0) { Copy-Item $ini0 $ini -Force }
    if (Test-Path $saves0) {
      New-Item -ItemType Directory -Force (Join-Path $prof 'ms\PSP') | Out-Null
      Copy-Item $saves0 (Join-Path $prof 'ms\PSP') -Recurse -Force
    }
  }
  $lines = if (Test-Path $ini) { @(Get-Content $ini) } else { @() }
  $inp = if ($n -eq $Keyboard) { 'keyboard' } else { "pad$n" }
  $lines = @($lines | Where-Object { $_ -notmatch '^input=' }) + "input=$inp"
  if (-not ($lines -match '^resolution=') -or ($lines -match '^resolution=fullscreen')) {
    $lines = @($lines | Where-Object { $_ -notmatch '^resolution=' }) + 'resolution=1280x720'
  }
  $lines | Set-Content -Encoding ascii $ini
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $exe
  $psi.Arguments = $GameArgs
  $psi.WorkingDirectory = $GameDir
  $psi.UseShellExecute = $false
  $psi.EnvironmentVariables['PSP2I_PROFILE'] = $prof
  $psi.EnvironmentVariables['PSP2I_LOCAL_PLAYER'] = "$n"
  $psi.EnvironmentVariables.Remove('PSP2I_INPUT')
  $p = [System.Diagnostics.Process]::Start($psi)
  "player $n`: pid $($p.Id), input=$inp, profile $prof"
  Start-Sleep -Milliseconds 1500
}
