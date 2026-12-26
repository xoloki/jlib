#!/bin/sh
# Makes what util_image_test is held to, with libpng, libjpeg-turbo's cjpeg and
# djpeg, and libwebp with its cwebp and webpmux. What it makes is in the tree, and this is so that it can be made
# again, and checked.
#
#     sh generate.sh          in this directory
#
# png/ is PngSuite, by Willem van Schaik, unmodified: http://www.schaik.com/pngsuite/
set -eu

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT INT TERM

cc reference.c $(pkg-config --cflags --libs libpng) -o "$work/reference"

for f in png/*.png; do
    if "$work/reference" "$f" > "$work/pixels" 2> "$work/size"; then
        echo "$(basename "$f") $(cat "$work/size") $(shasum -a 256 < "$work/pixels" | cut -c1-32)"
    else
        echo "$(basename "$f") refused"
    fi
done > png/answers

# A picture with slopes, edges, flat colour and noise in it.
awk 'BEGIN { srand(398); print "P3 67 45 255"
    for(y = 0; y < 45; y++) for(x = 0; x < 67; x++) {
        if(x < 22) print int(255 * x / 22), int(255 * y / 45), 128
        else if(x < 44) print (int(x / 5) + int(y / 7)) % 2 ? "255 255 255" : "20 40 200"
        else if(y < 22) print int(rand() * 256), int(rand() * 256), int(rand() * 256)
        else print "200 30 60" } }' > "$work/a.ppm"

make_one() {
    name=$1; shift
    cjpeg "$@" "$work/a.ppm" > "jpeg/$name.jpg"
    djpeg -dct float -nosmooth -ppm "jpeg/$name.jpg" | magick ppm:- -strip -define png:color-type=2 "jpeg/$name.png"
}

make_one 444 -quality 90 -sample 1x1
make_one 420 -quality 75 -sample 2x2
make_one 422 -quality 50 -sample 2x1
make_one 440 -quality 85 -sample 1x2
make_one 411 -quality 80 -sample 4x1
make_one grey -quality 80 -grayscale
make_one rgb -quality 90 -rgb
make_one worst -quality 5
make_one optimized -optimize -quality 88
make_one restarts -restart 1 -sample 2x2
make_one restarts-blocks -restart 3B
make_one progressive -progressive -sample 2x2
make_one progressive-444 -progressive -sample 1x1 -quality 95
make_one progressive-grey -progressive -grayscale
make_one progressive-restarts -progressive -restart 2B

# In ink, which djpeg does not turn into light. ImageMagick does.
magick "$work/a.ppm" -colorspace CMYK -sampling-factor 1x1 -quality 95 jpeg/ink.jpg
magick jpeg/ink.jpg -colorspace sRGB -strip -define png:color-type=2 jpeg/ink.png

# WebP. Those of webp.py are of noise. The lossy ones are forty that between them
# notice a change to five in six of the numbers in the decoder's tables, and then
# one that sends a macroblock of nothing but zeros, which is not one that is
# skipped, and five that have the filters for how much there is of each pixel.
cc webp.c $(pkg-config --cflags --libs libwebp libwebpdemux) -o "$work/webp"
mkdir -p webp

for seed in 2428 200 1909 1833 1812 1603 3661 3337 861 559 409 2525 2104 243 3980 4417 1761 285 3627 497 567 2401 853 3275 \
    3092 96 582 3295 1789 2341 2723 157 4338 4445 3186 1267 380 4102 1113 3352 1917 2679 2075 1319 138 3257
do python3 webp.py lossy "$seed" > "webp/lossy-$seed.webp"; done

for seed in 2 3 4 6 8 16 23 27 28 30 31 32 35 36 37 45 47 48 49 50 51 52 54 55
do python3 webp.py lossless "$seed" > "webp/lossless-$seed.webp"; done

for seed in 1803 3859
do python3 webp.py noughts "$seed" > "webp/noughts-$seed.webp"; done

# And as they are met with. One moves, and its first picture is not all of it.
magick "$work/a.ppm" "$work/a.png"
magick "$work/a.ppm" \( -size 67x45 radial-gradient:white-black \) -alpha off -compose CopyOpacity -composite "$work/clear.png"
magick -size 21x11 gradient:red-blue "$work/b.png"

cwebp -quiet -q 75 "$work/a.png" -o webp/photo.webp
cwebp -quiet -q 50 "$work/a.png" -o webp/photo-coarse.webp
cwebp -quiet -q 75 "$work/clear.png" -o webp/photo-clear.webp
cwebp -quiet -lossless "$work/a.png" -o webp/exact.webp
cwebp -quiet -lossless -exact "$work/clear.png" -o webp/exact-clear.webp
cwebp -quiet -q 75 "$work/b.png" -o "$work/b.webp"
webpmux -frame "$work/b.webp" +100+4+6 -frame webp/photo-clear.webp +100 -o webp/moves.webp

for f in webp/*.webp; do
    "$work/webp" "$f" > "$work/pixels" 2> "$work/size"
    echo "$(basename "$f") $(cat "$work/size") $(shasum -a 256 < "$work/pixels" | cut -c1-32)"
done > webp/answers
