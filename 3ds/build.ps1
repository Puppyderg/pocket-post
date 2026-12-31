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
$env:DEVKITPRO = $Dkp; $env:DEVKITARM = "$Dkp\devkitARM"

# Sprites, in the order app.h numbers them: idle 0, sleep 8, wave 17, jog 25, cheer 33, worry 41, parcel 50
$order = @(); foreach ($s in @(@('idle', 8), @('sleep', 9), @('wave', 8), @('jog', 8), @('cheer', 8), @('worry', 9))) { 0..($s[1] - 1) | ForEach-Object { $order += "$($s[0])_$_.png" } }
$order += 'parcel.png'
$scene = 0..7 | ForEach-Object { "scene_$_.png" }
foreach ($f in $order + $scene) { Copy-Item "$raw\$f" "$out\sprites\$f" }
Push-Location "$out\sprites"
try {
    Set-Content mascot.t3s (@('--atlas -f rgba8888 -z auto') + $order) -Encoding ascii
    Set-Content scene.t3s (@('--atlas -f rgba8888 -z auto') + $scene) -Encoding ascii
    foreach ($n in 'mascot', 'scene') {
        Invoke-Tool "$Dkp\tools\bin\tex3ds.exe" @('-i', "$n.t3s", '-o', "$n.t3x")
        cmd /c "`"$Dkp\tools\bin\bin2s.exe`" $n.t3x > $n.s"; if ($LASTEXITCODE) { throw 'bin2s failed' }
    }
} finally { Pop-Location }

$arch = '-march=armv6k', '-mtune=mpcore', '-mfloat-abi=hard', '-mtp=soft'
$gcc = "$Dkp\devkitARM\bin\arm-none-eabi-gcc.exe"; $objs = @()
foreach ($c in 'main', 'server', 'ui', 'sha256', 'pake') {
    Invoke-Tool $gcc ($arch + @('-g', '-O2', '-Wall', '-Wextra', '-ffunction-sections', '-D__3DS__', "-I$Dkp\libctru\include", '-c', "$here\source\$c.c", '-o', "$out\$c.o")); $objs += "$out\$c.o"
}
foreach ($n in 'mascot', 'scene') { Invoke-Tool $gcc ($arch + @('-c', "$out\sprites\$n.s", '-o', "$out\$n.o")); $objs += "$out\$n.o" }
Invoke-Tool $gcc ($arch + @('-specs=3dsx.specs', '-Wl,--gc-sections') + $objs + @("-L$Dkp\libctru\lib", '-lcitro2d', '-lcitro3d', '-lctru', '-lm', '-o', "$out\PocketPost.elf"))
Invoke-Tool "$Dkp\tools\bin\smdhtool.exe" @('--create', 'Pocket Post', 'Files and installs, delivered by red panda', 'WillowToy', "$here\..\art\icon.png", "$out\PocketPost.smdh")
Invoke-Tool "$Dkp\tools\bin\3dsxtool.exe" @("$out\PocketPost.elf", "$out\PocketPost.3dsx", "--smdh=$out\PocketPost.smdh")
Invoke-Tool 'magick' @("$here\..\art\banner.png", '-depth', '8', "rgba:$out\banner.rgba")
Invoke-Tool 'python' @('-I', "$here\make_banner.py", "$here\donor-banner.bin", "$out\banner.rgba", "$out\banner.bin")
Invoke-Tool $Makerom @('-f', 'cia', '-o', "$out\PocketPost.cia", '-elf', "$out\PocketPost.elf", '-rsf', "$here\app.rsf", '-icon', "$out\PocketPost.smdh", '-banner', "$out\banner.bin", '-target', 't', '-exefslogo')
Get-Item "$out\PocketPost.cia", "$out\PocketPost.3dsx" | Select-Object Name, Length
