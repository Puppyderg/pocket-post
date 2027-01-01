# Builds PocketPost.cia (and .3dsx). Calls the compiler directly, because devkitPro's makefiles do not accept spaces in paths.
# Needs devkitPro's 3DS tools, ImageMagick, Python 3, and makerom (on the PATH, in $env:MAKEROM, or given with -Makerom).
param([string]$Dkp = 'C:\devkitPro', [string]$Makerom = $env:MAKEROM)
$ErrorActionPreference = 'Stop'
if (-not $Makerom) { $m = Get-Command makerom -ErrorAction SilentlyContinue; if ($m) { $Makerom = $m.Source } }
if (-not $Makerom -or -not (Test-Path $Makerom)) { throw 'makerom was not found. Get it from the Project_CTR releases and pass its path with -Makerom.' }
if (-not (Test-Path "$Dkp\devkitARM")) { throw "devkitPro was not found in $Dkp. Pass its folder with -Dkp." }
$here = $PSScriptRoot; $out = "$here\build"; $raw = "$here\..\art\raw"
New-Item -ItemType Directory -Force "$out\sprites" | Out-Null
function Invoke-Tool([string]$exe, [string[]]$a) { & $exe @a; if ($LASTEXITCODE) { throw "$(Split-Path $exe -Leaf) failed ($LASTEXITCODE)" } }
Remove-Item "$out\*.s", "$out\sprites\*.s" -ErrorAction SilentlyContinue       # so a step that fails can't leave an old piece behind
$env:DEVKITPRO = $Dkp; $env:DEVKITARM = "$Dkp\devkitARM"

# Sprites, in the order app.h numbers them: idle 0, sleep 8, wave 17, jog 25, cheer 33, worry 41, parcel 50, tea 51, pause 59, play 60
$order = @(); foreach ($s in @(@('idle', 8), @('sleep', 9), @('wave', 8), @('jog', 8), @('cheer', 8), @('worry', 9))) { 0..($s[1] - 1) | ForEach-Object { $order += "$($s[0])_$_.png" } }
$order += 'parcel.png'; 0..7 | ForEach-Object { $order += "tea_$_.png" }; $order += 'pause.png', 'play.png'
$scene = 0..7 | ForEach-Object { "scene_$_.png" }
foreach ($f in $order + $scene) { Copy-Item "$raw\$f" "$out\sprites\$f" }
Push-Location "$out\sprites"
try {
    Set-Content mascot.t3s (@('--atlas -f rgba8888 -z auto') + $order) -Encoding ascii
    Set-Content scene.t3s (@('--atlas -f rgba8888 -z auto') + $scene) -Encoding ascii
    foreach ($n in 'mascot', 'scene') {
        Invoke-Tool "$Dkp\tools\bin\tex3ds.exe" @('-i', "$n.t3s", '-o', "$n.t3x")
        & $env:ComSpec /c "`"$Dkp\tools\bin\bin2s.exe`" $n.t3x > $n.s"; if ($LASTEXITCODE) { throw 'bin2s failed' }
    }
} finally { Pop-Location }

$arch = '-march=armv6k', '-mtune=mpcore', '-mfloat-abi=hard', '-mtp=soft'
$gcc = "$Dkp\devkitARM\bin\arm-none-eabi-gcc.exe"; $objs = @()
$tls = '-DMBEDTLS_CONFIG_FILE=<config.h>', "-I$here\mbedtls", "-I$here\mbedtls\include"       # Mbed TLS, for the update check
foreach ($c in Get-Content "$here\mbedtls\files.txt") {
    $o = Get-Item "$out\tls_$c.o" -ErrorAction SilentlyContinue      # slow, so only when something changed
    if ($o -and $o.Length -and $o.LastWriteTime -gt (Get-Item "$here\mbedtls\config.h").LastWriteTime -and $o.LastWriteTime -gt (Get-Item "$here\build.ps1").LastWriteTime) { $objs += $o.FullName; continue }
    Invoke-Tool $gcc ($arch + $tls + @('-O2', '-ffunction-sections', '-fdata-sections', '-D__3DS__', '-c', "$here\mbedtls\library\$c.c", '-o', "$out\tls_$c.o")); $objs += "$out\tls_$c.o"
}
foreach ($c in 'main', 'server', 'ui', 'sha256', 'pake', 'updates') {
    Invoke-Tool $gcc ($arch + $tls + @('-g', '-O2', '-Wall', '-Wextra', '-ffunction-sections', '-D__3DS__', "-I$Dkp\libctru\include", '-c', "$here\source\$c.c", '-o', "$out\$c.o")); $objs += "$out\$c.o"
}
foreach ($n in 'mascot', 'scene') { Invoke-Tool $gcc ($arch + @('-c', "$out\sprites\$n.s", '-o', "$out\$n.o")); $objs += "$out\$n.o" }
Invoke-Tool 'magick' @("$here\..\art\banner.png", '-depth', '8', "rgba:$out\banner.rgba")
Invoke-Tool 'python' @('-I', "$here\make_banner.py", "$here\donor-banner.bin", "$out\banner.rgba", "$out\banner.bin")
Invoke-Tool 'magick' @("$here\..\art\logo.png", '-depth', '8', "rgba:$out\logo.rgba")
Invoke-Tool 'magick' @("$here\..\art\logo-tile.png", '-depth', '8', "rgba:$out\logo-tile.rgba")
Invoke-Tool 'python' @('-I', "$here\make_logo.py", "$here\donor-logo.lz", "$out\logo.rgba", "$out\logo-tile.rgba", "$out\logo.lz")

# The updater, a tiny app that travels inside this one
(Get-Content "$here\app.rsf" -Raw).Replace(': PocketPost', ': PocketUpdate').Replace('CTR-P-PKPT', 'CTR-P-PKPU').Replace('0xF3C30', '0xF3C31') | Set-Content "$out\updater.rsf" -Encoding ascii
Invoke-Tool $gcc ($arch + @('-O2', '-Wall', '-Wextra', '-D__3DS__', "-I$Dkp\libctru\include", '-specs=3dsx.specs', "$here\updater\main.c", "-L$Dkp\libctru\lib", '-lctru', '-lm', '-o', "$out\updater.elf"))
Invoke-Tool "$Dkp\tools\bin\smdhtool.exe" @('--create', 'Pocket Post Updater', 'Removes itself when it is done', 'WillowToy', "$here\..\art\icon.png", "$out\updater.smdh")
Invoke-Tool $Makerom @('-f', 'cia', '-o', "$out\updater.cia", '-elf', "$out\updater.elf", '-rsf', "$out\updater.rsf", '-icon', "$out\updater.smdh", '-banner', "$out\banner.bin", '-target', 't', '-logo', "$out\logo.lz", '-exefslogo')
Push-Location $out
try { & $env:ComSpec /c "`"$Dkp\tools\bin\bin2s.exe`" updater.cia > updater.s"; if ($LASTEXITCODE) { throw 'bin2s failed' } } finally { Pop-Location }
& "$here\..\plugin\build.ps1" -Dkp $Dkp       # the screen plugin, which travels inside this one too
Copy-Item "$here\..\plugin\build\PocketPost.3gx" "$out\plugin.bin"
Push-Location $out
try { & $env:ComSpec /c "`"$Dkp\tools\bin\bin2s.exe`" plugin.bin > plugin.s"; if ($LASTEXITCODE) { throw 'bin2s failed' } } finally { Pop-Location }
Invoke-Tool $gcc ($arch + @('-c', "$out\plugin.s", '-o', "$out\plugin.o")); $objs += "$out\plugin.o"
Invoke-Tool $gcc ($arch + @('-c', "$out\updater.s", '-o', "$out\updater.o")); $objs += "$out\updater.o"

Invoke-Tool $gcc ($arch + @('-specs=3dsx.specs', '-Wl,--gc-sections') + $objs + @("-L$Dkp\libctru\lib", '-lcitro2d', '-lcitro3d', '-lctru', '-lm', '-o', "$out\PocketPost.elf"))
Invoke-Tool "$Dkp\tools\bin\smdhtool.exe" @('--create', 'Pocket Post', 'Files and installs, delivered by red panda', 'WillowToy', "$here\..\art\icon.png", "$out\PocketPost.smdh")
Invoke-Tool "$Dkp\tools\bin\3dsxtool.exe" @("$out\PocketPost.elf", "$out\PocketPost.3dsx", "--smdh=$out\PocketPost.smdh")
Invoke-Tool $Makerom @('-f', 'cia', '-o', "$out\PocketPost.cia", '-elf', "$out\PocketPost.elf", '-rsf', "$here\app.rsf", '-icon', "$out\PocketPost.smdh", '-banner', "$out\banner.bin", '-target', 't', '-logo', "$out\logo.lz", '-exefslogo')

# Parcel Test, the helper library's example
(Get-Content "$here\app.rsf" -Raw).Replace(': PocketPost', ': ParcelTest').Replace('CTR-P-PKPT', 'CTR-P-PKPX').Replace('0xF3C30', '0xF3C32') | Set-Content "$out\example.rsf" -Encoding ascii
$lib = "$here\..\library"
Invoke-Tool $gcc ($arch + @('-g', '-O2', '-Wall', '-Wextra', '-DPOCKETPOST', '-D__3DS__', "-I$Dkp\libctru\include", '-specs=3dsx.specs', "$lib\example\main.c", "$lib\pocketpost.c", "-L$Dkp\libctru\lib", '-lcitro2d', '-lcitro3d', '-lctru', '-lm', '-o', "$out\ParcelTest.elf"))
Invoke-Tool "$Dkp\tools\bin\smdhtool.exe" @('--create', 'Parcel Test', 'Tries the Pocket Post helper library', 'WillowToy', "$here\..\art\icon.png", "$out\ParcelTest.smdh")
Invoke-Tool $Makerom @('-f', 'cia', '-o', "$out\ParcelTest.cia", '-elf', "$out\ParcelTest.elf", '-rsf', "$out\example.rsf", '-icon', "$out\ParcelTest.smdh", '-banner', "$out\banner.bin", '-target', 't', '-logo', "$out\logo.lz", '-exefslogo')
Get-Item "$out\ParcelTest.cia", "$out\updater.cia", "$out\PocketPost.cia", "$out\PocketPost.3dsx" | Select-Object Name, Length
