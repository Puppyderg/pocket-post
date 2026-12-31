# Builds plugin/build/PocketPost.3gx, the screen plugin. 3ds/build.ps1 runs this and packs the result inside Pocket Post.
param([string]$Dkp = 'C:\devkitPro')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot; $out = "$here\build"; $lib = "$here\..\library"
New-Item -ItemType Directory -Force $out | Out-Null
& "$Dkp\devkitARM\bin\arm-none-eabi-gcc.exe" -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -g -O2 -Wall -Wextra -Wno-unused-variable -ffunction-sections -fdata-sections -D__3DS__ -DPOCKETPOST -DPP_PLUGIN "-I$Dkp\libctru\include" "$here\main.c" "$lib\pocketpost.c" -nostartfiles -T "$here\plugin.ld" "-Wl,--gc-sections,--use-blx,--no-warn-rwx-segments,--no-warn-execstack" "-L$Dkp\libctru\lib" -lctru -lm -o "$out\plugin.elf"
if ($LASTEXITCODE) { throw 'The plugin did not build.' }
& python -I "$here\pack.py" "$out\plugin.elf" "$out\PocketPost.3gx"
if ($LASTEXITCODE) { throw 'The plugin could not be packed.' }
