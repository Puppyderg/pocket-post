#!/bin/bash
# Draws both screens for each situation. Letter shapes are only close to the console's own font.
# usage: previews.sh <host.exe> <output folder>
raw="$(dirname "$(realpath "$0")")/../art/raw"
host=$(realpath "$1"); mkdir -p "$2"; cd "$2" || exit 1
i=0; for s in idle:8 sleep:9 wave:8 jog:8 cheer:8 worry:9; do for ((k=0; k<${s#*:}; k++)); do cp "$raw/${s%:*}_$k.png" "s1_$i.png"; i=$((i+1)); done; done
cp "$raw/parcel.png" s1_50.png; for k in 0 1 2 3 4 5 6 7; do cp "$raw/tea_$k.png" "s1_$((51+k)).png"; done; cp "$raw/pause.png" s1_59.png; cp "$raw/play.png" s1_60.png; for k in 0 1 2 3 4 5 6 7; do cp "$raw/scene_$k.png" "scene$k.png"; done
magick mogrify -filter point -resize 200% scene?.png
magick 's1_%d.png[0-60]' -filter point -resize 200% s2_%d.png
one() {
    "$host" ui "$1" "$2" | tr -d '\r' > "$1.txt"
    sed -n '/^#again/,/^#bottom/p' "$1.txt" | grep -v '^#' > "$1.top"; sed -n '/^#bottom/,$p' "$1.txt" | grep -v '^#' > "$1.bot"
    magick -size 400x240 xc:black -font C:/Windows/Fonts/segoeui.ttf -draw "@$1.top" "$1-t.png" && magick -size 320x240 xc:black -font C:/Windows/Fonts/segoeui.ttf -draw "@$1.bot" "$1-b.png" &&
    magick "$1-t.png" "$1-b.png" -background '#444' -gravity center -append "$1.png"
}
for s in first:3000 idle:900 asleep:2500 pair:400 install:1200 done:2000 oops:1000 mail:700 nowifi:3300 games:900 games-off:900 more:900 queue:1200 paused:1200 lost:1200 update:2500 newest:2500 switches:900 unlocked:900 ask-boot:400; do one "${s%:*}" "${s#*:}" & done; wait
magick montage first.png idle.png asleep.png pair.png install.png done.png oops.png mail.png nowifi.png games.png games-off.png more.png queue.png paused.png lost.png update.png newest.png -tile 6x3 -geometry +6+6 -background '#444' all.png
