What `util_image_test` is held to.

`png/` is [PngSuite](http://www.schaik.com/pngsuite/) by Willem van Schaik, unmodified and under the licence beside it: every kind of PNG that there is, and fourteen that are broken. `png/answers` is what libpng makes of each, as a size and the first half of the SHA-256 of its pixels, or that it refuses it.

`jpeg/` is one picture written as sixteen kinds of JPEG by libjpeg-turbo's `cjpeg`, each with what its `djpeg` makes of that, as a PNG.

`generate.sh` makes all of it but PngSuite again.
