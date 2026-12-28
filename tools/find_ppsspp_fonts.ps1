# The real PSP fonts in a PPSSPP the user has run, wherever it is (a portable copy too).
# Windows lists every program started from the desktop or Explorer in MuiCache
# ("<folder>\PPSSPPWindows64.exe.FriendlyAppName"); PPSSPP keeps the fonts it takes from a game
# disc's updater in <folder>\memstick\PSP\NAND\flash0\font. Prints the first such folder whose
# jpn0.pgf is the real one (1581700 bytes); nothing if there is none.
# For scripts and tests (the setup program, installer\setup.c, makes the same search):
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\find_ppsspp_fonts.ps1
$ErrorActionPreference = 'SilentlyContinue'
$key = 'HKCU:\Software\Classes\Local Settings\Software\Microsoft\Windows\Shell\MuiCache'
foreach ($name in (Get-Item -LiteralPath $key).Property) {
    if ($name -notmatch '^(.+)\\PPSSPP[^\\]*\.exe\.FriendlyAppName$') { continue }
    $dir = $Matches[1]
    if ($dir -match '^([A-Za-z]):' -and -not (Test-Path -LiteralPath ($Matches[1] + ':\'))) { continue }
    $font = Join-Path $dir 'memstick\PSP\NAND\flash0\font'
    $jpn = Get-Item -LiteralPath (Join-Path $font 'jpn0.pgf')
    if ($jpn -and $jpn.Length -eq 1581700) { $font; break }
}
