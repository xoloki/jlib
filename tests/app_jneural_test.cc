/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2026 Joey Yandle <xoloki@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// A CSV that is not as wide as the network.
//
// This drives the program rather than a library, the way app_jchat_test does,
// because the check it covers is in the app: jneural's MNIST loader
// takes the input width from the file and its training loop took it from -r
// and -c, whose defaults belong to the image mode.  Nothing compared them, so
// an MNIST row was read 10016 doubles past its end, once per sample (#243).
//
// The reason it is worth a test at all is that the failure was loud once and
// stopped being: the pre-batch code multiplied the sample straight in and
// libjmath refused the shape, and the batch path (#132) copies element by
// element, where there is no shape to disagree with.  A guard against a
// silent failure needs something that would notice it going silent again.

#include <jlib/apps/neural_input.hh>
#include <jlib/sys/sys.hh>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace sys = jlib::sys;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static bool exists(const std::string& p) {
    std::ifstream f(p, std::ios::binary);

    return bool(f);
}

/**
 * The app itself, beside this test in the build tree.
 *
 * The same three candidates app_jchat_test uses, and not $PATH for the same
 * reason: an installed jneural from an older build would be tested
 * instead of the one just compiled, and it would pass.
 */
static std::string find_jneural_alpha() {
    const char* names[] = {
        "../jlib/apps/jneural",
        "./jlib/apps/jneural",
        "../../build/jlib/apps/jneural"
    };

    for(const char* n : names)
        if(exists(n))
            return n;

    return "";
}

/** A captured stream, flattened, so a failing assertion stays one line. */
static std::string oneline(std::string s) {
    for(char& c : s)
        if(c == '\n' || c == '\r')
            c = ' ';

    while(!s.empty() && s.back() == ' ')
        s.pop_back();

    return s;
}

/** Two MNIST-shaped rows: a label, then 784 pixels. */
static void write_csv(const std::string& path) {
    std::ofstream ofs(path);

    for(int row = 0; row < 2; row++) {
        ofs << row;

        for(int i = 0; i < 784; i++)
            ofs << "," << ((i + row) % 256);

        ofs << "\n";
    }
}

/** One colour all over. */
static jlib::util::image::picture filled(std::size_t width, std::size_t height,
                                         int red, int green, int blue, int there = 255) {
    jlib::util::image::picture p;

    p.width = width;
    p.height = height;

    for(std::size_t i = 0; i < width * height; i++)
        for(int v : { red, green, blue, there })
            p.rgba.push_back(std::uint8_t(v));

    return p;
}

/** Whether every input is what it should be, and which is the first that is not. */
template<typename F>
static void inputs(const std::string& what, const jlib::util::image::picture& p,
                   std::size_t r, std::size_t c, F expected) {
    const jlib::math::matrix<float> in = jlib::apps::neural_input(p, r, c);
    std::string wrong;

    for(std::size_t y = 0; y < r && wrong.empty(); y++)
        for(std::size_t x = 0; x < c && wrong.empty(); x++)
            // Within one step of 255, which is what a mean is rounded to.
            if(std::abs(in(y * c + x, 0) - expected(y, x)) > 0.004)
                wrong = "row " + std::to_string(y) + " column " + std::to_string(x) + " is "
                    + std::to_string(in(y * c + x, 0)) + " and not " + std::to_string(expected(y, x));

    ok(what, wrong.empty(), wrong);
}

/** What a picture is to a network. */
static void pictures_as_inputs() {
    std::cout << "\na picture as an input:\n";

    const double white = 0.01, black = 1;

    inputs("black is 1", filled(4, 4, 0, 0, 0), 4, 4, [&](int, int) { return black; });
    inputs("white is 0.01", filled(4, 4, 255, 255, 255), 4, 4, [&](int, int) { return white; });
    inputs("red is as dark as it looks", filled(4, 4, 255, 0, 0), 4, 4, [&](int, int) { return 0.78947; });
    inputs("green too", filled(4, 4, 0, 255, 0), 4, 4, [&](int, int) { return 0.29199; });
    inputs("and blue", filled(4, 4, 0, 0, 255), 4, 4, [&](int, int) { return 0.92854; });
    inputs("what is not to be seen is white", filled(4, 4, 0, 0, 0, 0), 4, 4, [&](int, int) { return white; });
    inputs("and half of it half", filled(4, 4, 0, 0, 0, 128), 4, 4, [&](int, int) { return 0.50694; });

    // Twice the size of the network, which is not square, and black on the left.
    // ImageMagick was asked for this with the sides the wrong way round (#633).
    jlib::util::image::picture left = filled(24, 18, 255, 255, 255);

    for(std::size_t y = 0; y < 18; y++)
        for(std::size_t x = 0; x < 12; x++)
            for(std::size_t k = 0; k < 3; k++) left.rgba[(y * 24 + x) * 4 + k] = 0;

    inputs("one that is wider than it is high keeps its shape", left, 9, 12,
           [&](int, int x) { return x < 6 ? black : white; });

    inputs("a smaller one is put in the middle, and not made larger", filled(2, 2, 0, 0, 0), 4, 4,
           [&](int y, int x) { return y > 0 && y < 3 && x > 0 && x < 3 ? black : white; });

    // On white it is 8 by 8, with black in the fourth row and in the fifth.
    inputs("a long one is not stretched", filled(8, 2, 0, 0, 0), 4, 4,
           [&](int y, int) { return y > 0 && y < 3 ? 0.505 : white; });

    // Sides that are no multiple of the network's: 6 of 4 is on 8, and there from
    // the second to the seventh. A row of the network is half of the first.
    inputs("one that does not divide is all there, high", filled(2, 6, 0, 0, 0), 4, 4,
           [&](int y, int x) { return x < 1 || x > 2 ? white : y > 0 && y < 3 ? 0.505 : 0.2575; });
    inputs("  and wide", filled(6, 2, 0, 0, 0), 4, 4,
           [&](int y, int x) { return y < 1 || y > 2 ? white : x > 0 && x < 3 ? 0.505 : 0.2575; });

    bool refused = false;

    try { jlib::apps::neural_input(filled(100000, 1, 0, 0, 0), 4, 4); }
    catch(jlib::util::image::error&) { refused = true; }

    ok("one that would want far too much white is refused", refused);
}

/** The program, and files that are pictures and are not. */
static void files(const std::string& alpha) {
    std::cout << "\npictures out of files:\n";

    const std::filesystem::path dir = "jneural_pictures";
    const char* const src = std::getenv("srcdir");

    std::filesystem::remove_all(dir);
    std::filesystem::create_directory(dir);
    std::filesystem::copy_file(std::filesystem::path(src ? src : "../../tests") / "image/png/basn2c08.png",
                               dir / "a-1-.png");

    const std::vector<std::string> argv{
        alpha, "--test-my-path", dir.string(), "--hidden-nodes", "8", "--output-nodes", "10"
    };
    std::string out, err;

    const int good = sys::run(argv, out, err);

    ok("a PNG is read", good == 0 && out.find("success rate") != std::string::npos,
       "exit " + std::to_string(good) + " " + oneline(err));

    std::filesystem::remove(dir / "a-1-.png");
    std::ofstream(dir / "b-1-.gif") << "GIF89a and so on";

    const int bad = sys::run(argv, out, err);

    ok("a GIF is an error", bad == 1, "exit " + std::to_string(bad));
    ok("  that names the file", err.find("b-1-.gif") != std::string::npos, oneline(err));
    ok("  and says what can be read", err.find("PNG, JPEG and WebP") != std::string::npos, oneline(err));

    std::filesystem::remove_all(dir);
}

int main() {
    std::cout << std::unitbuf;

    pictures_as_inputs();

    const std::string alpha = find_jneural_alpha();

    if(alpha.empty()) {
        std::cerr << "no jneural built here, so nothing to drive\n";

        return failures ? 1 : 77;
    }

    std::cout << "app_jneural_alpha_test: " << alpha << "\n";

    const std::string csv = "jneural_alpha_width_test.csv";

    write_csv(csv);

    std::string out, err;

    const std::vector<std::string> common{
        alpha, "--train-mnist-path", csv,
        "--train-epochs", "1", "--hidden-nodes", "8", "--output-nodes", "10"
    };

    std::cout << "\na file narrower than the network:\n";

    try {
        std::vector<std::string> argv = common;

        const int rc = sys::run(argv, out, err);

        ok("the run is refused", rc != 0, "exit " + std::to_string(rc));

        ok("  naming the width the file has", err.find("784") != std::string::npos, oneline(err));

        ok("  and the width the flags asked for",
           err.find("10800") != std::string::npos, oneline(err));

        // The load-bearing one.  Refusing *eventually* is what the old shape
        // check did, after parsing 110 MB; this says the guard fires on the
        // first row, before any sample is copied anywhere.
        ok("  before a single epoch is trained",
           out.find("Training epoch") == std::string::npos, oneline(out));

        argv = common;
        argv.push_back("-r");
        argv.push_back("28");
        argv.push_back("-c");
        argv.push_back("28");

        const int good = sys::run(argv, out, err);

        ok("and 28 x 28 is accepted", good == 0,
           "exit " + std::to_string(good) + " " + oneline(err));

        ok("  reaching the training loop",
           out.find("Training epoch") != std::string::npos, oneline(out));

        files(alpha);
    }
    catch(std::exception& e) {
        std::cerr << "app_jneural_alpha_test: " << e.what() << "\n";
        std::remove(csv.c_str());

        return 1;
    }

    std::remove(csv.c_str());

    // What a green run does not establish.
    //
    // That the arithmetic is right.  Two rows train one epoch of an 8-unit
    // network; nothing here looks at a weight.  This is about the guard on the
    // way in, and the accuracy question belongs to a dataset (#131).
    //
    // Nor that math::matrix would catch the overrun.  It would not -- its
    // operator() is `rep[c * M + r]` with no bounds check, which is why the
    // caller has to do the comparing and why breaking this guard is silent
    // rather than a crash.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
