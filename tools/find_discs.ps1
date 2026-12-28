# Which of the .iso files in the given folders is which game, by the disc ID in its
# UMD_DATA.BIN (in the image's first sectors). Prints one line per recognised image:
#   PSP2I|<path>      Phantasy Star Portable 2 Infinity (NPJH-50332) with a decrypted EBOOT
#                     (the English-patched one): the game
#   PSP2I_ENC|<path>  the same disc with its original, encrypted EBOOT (not patched)
#   PSP2US|<path>     Phantasy Star Portable 2, US release (ULUS-10529): the English voices
#   OTHER|<id>|<path>
# For scripts and tests:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\find_discs.ps1 <folder> [<folder> ...]
$ErrorActionPreference = 'SilentlyContinue'

function Read-Bytes($s, [long]$at, [int]$n) {
    $b = New-Object byte[] $n
    [void]$s.Seek($at, 'Begin')
    $got = 0
    while ($got -lt $n) { $k = $s.Read($b, $got, $n - $got); if ($k -le 0) { break }; $got += $k }
    return $b
}

# The first 4 bytes of PSP_GAME/SYSDIR/EBOOT.BIN in an ISO9660 image, or $null.
function Get-EbootMagic($s) {
    $pvd = Read-Bytes $s (16 * 2048) 2048
    $lba = [BitConverter]::ToUInt32($pvd, 158); $len = [BitConverter]::ToUInt32($pvd, 166)
    foreach ($part in 'PSP_GAME', 'SYSDIR', 'EBOOT.BIN') {
        if ($len -gt 4MB) { return $null }
        $d = Read-Bytes $s ([long]$lba * 2048) ([int]$len)
        $found = $false; $i = 0
        while ($i -lt $len) {
            $n = $d[$i]
            if ($n -eq 0) { $i = ([math]::Floor($i / 2048) + 1) * 2048; continue }
            $name = [Text.Encoding]::ASCII.GetString($d, $i + 33, $d[$i + 32]).Split(';')[0]
            if ($name -ieq $part) {
                $lba = [BitConverter]::ToUInt32($d, $i + 2); $len = [BitConverter]::ToUInt32($d, $i + 10)
                $found = $true; break
            }
            $i += $n
        }
        if (-not $found) { return $null }
    }
    return [Text.Encoding]::ASCII.GetString((Read-Bytes $s ([long]$lba * 2048) 4))
}

foreach ($dir in $args) {
    if (-not $dir -or -not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
    foreach ($f in Get-ChildItem -LiteralPath $dir -Filter '*.iso' -File | Sort-Object Name) {
        $s = $null
        try {
            $s = [IO.File]::OpenRead($f.FullName)
            $b = Read-Bytes $s 0 131072
            $t = [Text.Encoding]::ASCII.GetString($b)
            $m = [regex]::Match($t, '[A-Z]{4}-[0-9]{5}(?=\|)')
            if (-not $m.Success) { continue }
            switch ($m.Value) {
                'NPJH-50332' {
                    if ((Get-EbootMagic $s) -eq ([char]0x7F + 'ELF')) { "PSP2I|$($f.FullName)" } else { "PSP2I_ENC|$($f.FullName)" }
                }
                'ULUS-10529' { "PSP2US|$($f.FullName)" }
                default      { "OTHER|$($m.Value)|$($f.FullName)" }
            }
        } catch { continue } finally { if ($s) { $s.Close() } }
    }
}
