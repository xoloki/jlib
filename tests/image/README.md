What `util_image_test` is held to.

`png/` is [PngSuite](http://www.schaik.com/pngsuite/) by Willem van Schaik, unmodified and under the licence beside it: every kind of PNG that there is, and fourteen that are broken. `png/answers` is what libpng makes of each, as a size and the first half of the SHA-256 of its pixels, or that it refuses it.

`jpeg/` is one picture written as sixteen kinds of JPEG by libjpeg-turbo's `cjpeg`, each with what its `djpeg` makes of that, as a PNG.

`webp/` is what `webp.py` writes out of nothing but a number, and six as cwebp and webpmux write them. `webp/answers` is what libwebp makes of each, as for PNG. `webp.py` follows RFC 6386 and RFC 9649 and uses all that they allow, which cwebp does not. Google's own [test files](https://chromium.googlesource.com/webm/libwebp-test-data) come out as libwebp has them as well, but do not say under what licence they are, and so are not here.

`generate.sh` makes all of it but PngSuite again.
