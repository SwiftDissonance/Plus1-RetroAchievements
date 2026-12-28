# build_game.ps1 (in the build kit): builds InfinityPlus1.exe on this PC from
# the player's own EBOOT.BIN, with Zig and the prebuilt kit. Windows PowerShell 5.1; no Python, no CMake.
#   build_game.ps1 -Eboot <EBOOT.BIN> -Zig <zig.exe> -Out <folder for InfinityPlus1.exe> [-Work <folder>] [-Jobs N]
# -Work (default <Out>\build) gets gen\ (the game code, never shipped) and the objects. Zig's caches stay in it.
# -Jobs: parallel compiles and the number of parts (default: this PC's logical processors).
param(
    [Parameter(Mandatory)][string]$Eboot,
    [Parameter(Mandatory)][string]$Zig,
    [Parameter(Mandatory)][string]$Out,
    [string]$Work,
    [int]$Jobs = [int]$env:NUMBER_OF_PROCESSORS
)
$ErrorActionPreference = 'Stop'
$kit = $PSScriptRoot
if (-not $Work) { $Work = Join-Path $Out 'build' }
if ($Jobs -lt 1) { $Jobs = 1 }
New-Item -ItemType Directory -Force $Out, $Work, "$Work\gen", "$Work\obj", "$Work\zigcache" | Out-Null
$env:ZIG_GLOBAL_CACHE_DIR = "$Work\zigcache"
$env:ZIG_LOCAL_CACHE_DIR = "$Work\zigcache"

function Step($name, [scriptblock]$body) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    & $body
    "{0}: {1:N1} s" -f $name, $t.Elapsed.TotalSeconds
}

# 1. The game code, from the player's EBOOT.
Step 'emit' {
    Get-ChildItem "$Work\gen" -Filter *.c -ErrorAction SilentlyContinue | Remove-Item
    $d = "$kit\inputs"
    & "$kit\bin\allegrexrecomp.exe" emit $Eboot "$Work\gen" recomp --hooks "$d\hooks.txt" --fixes "$d\fixes.txt" `
        --switches "$d\switches.txt" --fps30 "$d\fps30.txt" --siteload "$d\siteload.txt" --hook-all --parts $Jobs | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "allegrexrecomp failed ($LASTEXITCODE)" }
}

# 2. Compile it, $Jobs at a time; the largest files first.
Step 'compile' {
    $src = Get-ChildItem "$Work\gen" -Filter *.c | Sort-Object Length -Descending
    $running = @()
    foreach ($s in $src) {
        while (@($running | Where-Object { -not $_.HasExited }).Count -ge $Jobs) { Start-Sleep -Milliseconds 200 }
        $o = "$Work\obj\$($s.BaseName).o"
        $a = @('cc', '-target', 'x86_64-windows-gnu', '-std=gnu11', '-O1', '-DNDEBUG',
               '-I', "`"$Work\gen`"", '-I', "`"$kit\include`"", '-c', "`"$($s.FullName)`"", '-o', "`"$o`"")
        $p = Start-Process -FilePath $Zig -ArgumentList $a -NoNewWindow -PassThru
        $null = $p.Handle   # keeps ExitCode readable after the process ends (Windows PowerShell)
        $running += $p
    }
    $running | ForEach-Object { $_.WaitForExit() }
    $bad = @($running | Where-Object { $_.ExitCode -ne 0 })
    if ($bad.Count) { throw "$($bad.Count) compile(s) failed" }
}

# 3. Link with the kit's prebuilt code (link.rsp: paths relative to the kit folder).
Step 'link' {
    $objs = Get-ChildItem "$Work\obj" -Filter *.o | ForEach-Object { $_.FullName }
    Push-Location $kit
    try {
        & $Zig c++ -target x86_64-windows-gnu -O1 @objs '@link.rsp' -o (Join-Path $Out 'InfinityPlus1.exe')
        if ($LASTEXITCODE -ne 0) { throw "link failed ($LASTEXITCODE)" }
    } finally { Pop-Location }
}
"built: $(Join-Path $Out 'InfinityPlus1.exe')"
