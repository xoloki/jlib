#!/bin/sh
# Makes what util_image_test is held to, with libpng and libjpeg-turbo's cjpeg
# and djpeg. What it makes is in the tree, and this is so that it can be made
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
