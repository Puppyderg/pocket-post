# Builds plugin/build/PocketPost.3gx. Run from the project folder in Git Bash. A test: see main.c.
D=C:/devkitPro; A=/c/devkitPro/devkitARM/bin/arm-none-eabi; F="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft"; O=plugin/build; mkdir -p $O
$A-gcc $F -g -O2 -Wall -Wextra -Wno-unused-variable -ffunction-sections -fdata-sections -D__3DS__ -DPOCKETPOST -DPP_PLUGIN -I$D/libctru/include plugin/main.c library/pocketpost.c -nostartfiles -T plugin/plugin.ld -Wl,--gc-sections,--use-blx,-Map,$O/p.map -L$D/libctru/lib -lctru -lm -o $O/plugin.elf 2>&1 | grep -vE "GNU-stack|NOTE: This" | head -20
python -I plugin/pack.py $O/plugin.elf $O/PocketPost.3gx && ls -l $O/PocketPost.3gx
