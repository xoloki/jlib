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

// VP8, for a lossy WebP: RFC 6386, by its sections. Key frames only, as there
// are no others in a picture.
//
// The RFC says what every number is up to the colours, and this is held to
// libwebp to the bit. Where the two are not the same it is as libwebp has it,
// which is what wrote the picture and what a browser shows it with, and says so.

#include <jlib/util/image_vp8.hh>

#include <algorithm>
#include <bit>
#include <cstdlib>

namespace jlib {
namespace util {
namespace image {

namespace {

typedef std::uint8_t u8;

/** 11.2, in the order of the RFC. */
enum { B_DC, B_TM, B_VE, B_HE, B_LD, B_RD, B_VR, B_VL, B_HD, B_HU, MODES };

/** Of a whole block, by the ones above that they are taken for beside a B_PRED: 11.3. */
enum { DC = B_DC, TM = B_TM, V = B_VE, H = B_HE };

/** 11.5, by the mode above and then the one to the left. */
const u8 MODE_PROBABILITY[MODES * MODES * (MODES - 1)] = {
    231, 120, 48, 89, 115, 113, 120, 152, 112, 152, 179, 64, 126, 170, 118, 46, 70, 95, 175, 69, 143, 80, 85, 82, 72, 155, 103,
    56, 58, 10, 171, 218, 189, 17, 13, 152, 144, 71, 10, 38, 171, 213, 144, 34, 26, 114, 26, 17, 163, 44, 195, 21, 10, 173,
    121, 24, 80, 195, 26, 62, 44, 64, 85, 170, 46, 55, 19, 136, 160, 33, 206, 71, 63, 20, 8, 114, 114, 208, 12, 9, 226,
    81, 40, 11, 96, 182, 84, 29, 16, 36, 134, 183, 89, 137, 98, 101, 106, 165, 148, 72, 187, 100, 130, 157, 111, 32, 75, 80,
    66, 102, 167, 99, 74, 62, 40, 234, 128, 41, 53, 9, 178, 241, 141, 26, 8, 107, 104, 79, 12, 27, 217, 255, 87, 17, 7,
    74, 43, 26, 146, 73, 166, 49, 23, 157, 65, 38, 105, 160, 51, 52, 31, 115, 128, 87, 68, 71, 44, 114, 51, 15, 186, 23,
    47, 41, 14, 110, 182, 183, 21, 17, 194, 66, 45, 25, 102, 197, 189, 23, 18, 22, 88, 88, 147, 150, 42, 46, 45, 196, 205,
    43, 97, 183, 117, 85, 38, 35, 179, 61, 39, 53, 200, 87, 26, 21, 43, 232, 171, 56, 34, 51, 104, 114, 102, 29, 93, 77,
    107, 54, 32, 26, 51, 1, 81, 43, 31, 39, 28, 85, 171, 58, 165, 90, 98, 64, 34, 22, 116, 206, 23, 34, 43, 166, 73,
    68, 25, 106, 22, 64, 171, 36, 225, 114, 34, 19, 21, 102, 132, 188, 16, 76, 124, 62, 18, 78, 95, 85, 57, 50, 48, 51,
    193, 101, 35, 159, 215, 111, 89, 46, 111, 60, 148, 31, 172, 219, 228, 21, 18, 111, 112, 113, 77, 85, 179, 255, 38, 120, 114,
    40, 42, 1, 196, 245, 209, 10, 25, 109, 100, 80, 8, 43, 154, 1, 51, 26, 71, 88, 43, 29, 140, 166, 213, 37, 43, 154,
    61, 63, 30, 155, 67, 45, 68, 1, 209, 142, 78, 78, 16, 255, 128, 34, 197, 171, 41, 40, 5, 102, 211, 183, 4, 1, 221,
    51, 50, 17, 168, 209, 192, 23, 25, 82, 125, 98, 42, 88, 104, 85, 117, 175, 82, 95, 84, 53, 89, 128, 100, 113, 101, 45,
    75, 79, 123, 47, 51, 128, 81, 171, 1, 57, 17, 5, 71, 102, 57, 53, 41, 49, 115, 21, 2, 10, 102, 255, 166, 23, 6,
    38, 33, 13, 121, 57, 73, 26, 1, 85, 41, 10, 67, 138, 77, 110, 90, 47, 114, 101, 29, 16, 10, 85, 128, 101, 196, 26,
    57, 18, 10, 102, 102, 213, 34, 20, 43, 117, 20, 15, 36, 163, 128, 68, 1, 26, 138, 31, 36, 171, 27, 166, 38, 44, 229,
    67, 87, 58, 169, 82, 115, 26, 59, 179, 63, 59, 90, 180, 59, 166, 93, 73, 154, 40, 40, 21, 116, 143, 209, 34, 39, 175,
    57, 46, 22, 24, 128, 1, 54, 17, 37, 47, 15, 16, 183, 34, 223, 49, 45, 183, 46, 17, 33, 183, 6, 98, 15, 32, 183,
    65, 32, 73, 115, 28, 128, 23, 128, 205, 40, 3, 9, 115, 51, 192, 18, 6, 223, 87, 37, 9, 115, 59, 77, 64, 21, 47,
    104, 55, 44, 218, 9, 54, 53, 130, 226, 64, 90, 70, 205, 40, 41, 23, 26, 57, 54, 57, 112, 184, 5, 41, 38, 166, 213,
    30, 34, 26, 133, 152, 116, 10, 32, 134, 75, 32, 12, 51, 192, 255, 160, 43, 51, 39, 19, 53, 221, 26, 114, 32, 73, 255,
    31, 9, 65, 234, 2, 15, 1, 118, 73, 88, 31, 35, 67, 102, 85, 55, 186, 85, 56, 21, 23, 111, 59, 205, 45, 37, 192,
    55, 38, 70, 124, 73, 102, 1, 34, 98, 102, 61, 71, 37, 34, 53, 31, 243, 192, 69, 60, 71, 38, 73, 119, 28, 222, 37,
    68, 45, 128, 34, 1, 47, 11, 245, 171, 62, 17, 19, 70, 146, 85, 55, 62, 70, 75, 15, 9, 9, 64, 255, 184, 119, 16,
    37, 43, 37, 154, 100, 163, 85, 160, 1, 63, 9, 92, 136, 28, 64, 32, 201, 85, 86, 6, 28, 5, 64, 255, 25, 248, 1,
    56, 8, 17, 132, 137, 255, 55, 116, 128, 58, 15, 20, 82, 135, 57, 26, 121, 40, 164, 50, 31, 137, 154, 133, 25, 35, 218,
    51, 103, 44, 131, 131, 123, 31, 6, 158, 86, 40, 64, 135, 148, 224, 45, 183, 128, 22, 26, 17, 131, 240, 154, 14, 1, 209,
    83, 12, 13, 54, 192, 255, 68, 47, 28, 45, 16, 21, 91, 64, 222, 7, 1, 197, 56, 21, 39, 155, 60, 138, 23, 102, 213,
    85, 26, 85, 85, 128, 128, 32, 146, 171, 18, 11, 7, 63, 144, 171, 4, 4, 246, 35, 27, 10, 146, 174, 171, 12, 26, 128,
    190, 80, 35, 99, 180, 80, 126, 54, 45, 85, 126, 47, 87, 176, 51, 41, 20, 32, 101, 75, 128, 139, 118, 146, 116, 128, 85,
    56, 41, 15, 176, 236, 85, 37, 9, 62, 146, 36, 19, 30, 171, 255, 97, 27, 20, 71, 30, 17, 119, 118, 255, 17, 18, 138,
    101, 38, 60, 138, 55, 70, 43, 26, 142, 138, 45, 61, 62, 219, 1, 81, 188, 64, 32, 41, 20, 117, 151, 142, 20, 21, 163,
    112, 19, 12, 61, 195, 128, 48, 4, 24
};

/** By what kind of block it is of, where in that, what is beside it, and the place in the tree: 13.3. */
const std::size_t PROBABILITIES = 4 * 8 * 3 * 11;

/** 13.4. */
const u8 UPDATE_PROBABILITY[PROBABILITIES] = {
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    176, 246, 255, 255, 255, 255, 255, 255, 255, 255, 255, 223, 241, 252, 255, 255, 255, 255, 255, 255, 255, 255, 249, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 244, 252, 255, 255, 255, 255, 255, 255, 255, 255, 234, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 246, 254, 255, 255, 255, 255, 255, 255, 255, 255, 239, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255, 251, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 251, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 254, 253, 255, 254, 255, 255, 255, 255, 255, 255, 250, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    217, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 225, 252, 241, 253, 255, 255, 254, 255, 255, 255, 255, 234, 250, 241, 250, 253, 255, 253, 254, 255, 255, 255,
    255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 223, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 238, 253, 254, 254, 255, 255, 255, 255, 255, 255, 255,
    255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255, 249, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 247, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255, 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    186, 251, 250, 255, 255, 255, 255, 255, 255, 255, 255, 234, 251, 244, 254, 255, 255, 255, 255, 255, 255, 255, 251, 251, 243, 253, 254, 255, 254, 255, 255, 255, 255,
    255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 236, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 251, 253, 253, 254, 254, 255, 255, 255, 255, 255, 255,
    255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 254, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    248, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 250, 254, 252, 254, 255, 255, 255, 255, 255, 255, 255, 248, 254, 249, 253, 255, 255, 255, 255, 255, 255, 255,
    255, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255, 246, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255, 252, 254, 251, 254, 254, 255, 255, 255, 255, 255, 255,
    255, 254, 252, 255, 255, 255, 255, 255, 255, 255, 255, 248, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255, 253, 255, 254, 254, 255, 255, 255, 255, 255, 255, 255,
    255, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255, 245, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255, 253, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 251, 253, 255, 255, 255, 255, 255, 255, 255, 255, 252, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 249, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255
};

/** 13.5. */
const u8 DEFAULT_PROBABILITY[PROBABILITIES] = {
    128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
    253, 136, 254, 255, 228, 219, 128, 128, 128, 128, 128, 189, 129, 242, 255, 227, 213, 255, 219, 128, 128, 128, 106, 126, 227, 252, 214, 209, 255, 255, 128, 128, 128,
    1, 98, 248, 255, 236, 226, 255, 255, 128, 128, 128, 181, 133, 238, 254, 221, 234, 255, 154, 128, 128, 128, 78, 134, 202, 247, 198, 180, 255, 219, 128, 128, 128,
    1, 185, 249, 255, 243, 255, 128, 128, 128, 128, 128, 184, 150, 247, 255, 236, 224, 128, 128, 128, 128, 128, 77, 110, 216, 255, 236, 230, 128, 128, 128, 128, 128,
    1, 101, 251, 255, 241, 255, 128, 128, 128, 128, 128, 170, 139, 241, 252, 236, 209, 255, 255, 128, 128, 128, 37, 116, 196, 243, 228, 255, 255, 255, 128, 128, 128,
    1, 204, 254, 255, 245, 255, 128, 128, 128, 128, 128, 207, 160, 250, 255, 238, 128, 128, 128, 128, 128, 128, 102, 103, 231, 255, 211, 171, 128, 128, 128, 128, 128,
    1, 152, 252, 255, 240, 255, 128, 128, 128, 128, 128, 177, 135, 243, 255, 234, 225, 128, 128, 128, 128, 128, 80, 129, 211, 255, 194, 224, 128, 128, 128, 128, 128,
    1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128, 246, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128, 255, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
    198, 35, 237, 223, 193, 187, 162, 160, 145, 155, 62, 131, 45, 198, 221, 172, 176, 220, 157, 252, 221, 1, 68, 47, 146, 208, 149, 167, 221, 162, 255, 223, 128,
    1, 149, 241, 255, 221, 224, 255, 255, 128, 128, 128, 184, 141, 234, 253, 222, 220, 255, 199, 128, 128, 128, 81, 99, 181, 242, 176, 190, 249, 202, 255, 255, 128,
    1, 129, 232, 253, 214, 197, 242, 196, 255, 255, 128, 99, 121, 210, 250, 201, 198, 255, 202, 128, 128, 128, 23, 91, 163, 242, 170, 187, 247, 210, 255, 255, 128,
    1, 200, 246, 255, 234, 255, 128, 128, 128, 128, 128, 109, 178, 241, 255, 231, 245, 255, 255, 128, 128, 128, 44, 130, 201, 253, 205, 192, 255, 255, 128, 128, 128,
    1, 132, 239, 251, 219, 209, 255, 165, 128, 128, 128, 94, 136, 225, 251, 218, 190, 255, 255, 128, 128, 128, 22, 100, 174, 245, 186, 161, 255, 199, 128, 128, 128,
    1, 182, 249, 255, 232, 235, 128, 128, 128, 128, 128, 124, 143, 241, 255, 227, 234, 128, 128, 128, 128, 128, 35, 77, 181, 251, 193, 211, 255, 205, 128, 128, 128,
    1, 157, 247, 255, 236, 231, 255, 255, 128, 128, 128, 121, 141, 235, 255, 225, 227, 255, 255, 128, 128, 128, 45, 99, 188, 251, 195, 217, 255, 224, 128, 128, 128,
    1, 1, 251, 255, 213, 255, 128, 128, 128, 128, 128, 203, 1, 248, 255, 255, 128, 128, 128, 128, 128, 128, 137, 1, 177, 255, 224, 255, 128, 128, 128, 128, 128,
    253, 9, 248, 251, 207, 208, 255, 192, 128, 128, 128, 175, 13, 224, 243, 193, 185, 249, 198, 255, 255, 128, 73, 17, 171, 221, 161, 179, 236, 167, 255, 234, 128,
    1, 95, 247, 253, 212, 183, 255, 255, 128, 128, 128, 239, 90, 244, 250, 211, 209, 255, 255, 128, 128, 128, 155, 77, 195, 248, 188, 195, 255, 255, 128, 128, 128,
    1, 24, 239, 251, 218, 219, 255, 205, 128, 128, 128, 201, 51, 219, 255, 196, 186, 128, 128, 128, 128, 128, 69, 46, 190, 239, 201, 218, 255, 228, 128, 128, 128,
    1, 191, 251, 255, 255, 128, 128, 128, 128, 128, 128, 223, 165, 249, 255, 213, 255, 128, 128, 128, 128, 128, 141, 124, 248, 255, 255, 128, 128, 128, 128, 128, 128,
    1, 16, 248, 255, 255, 128, 128, 128, 128, 128, 128, 190, 36, 230, 255, 236, 255, 128, 128, 128, 128, 128, 149, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128,
    1, 226, 255, 128, 128, 128, 128, 128, 128, 128, 128, 247, 192, 255, 128, 128, 128, 128, 128, 128, 128, 128, 240, 128, 255, 128, 128, 128, 128, 128, 128, 128, 128,
    1, 134, 252, 255, 255, 128, 128, 128, 128, 128, 128, 213, 62, 250, 255, 255, 128, 128, 128, 128, 128, 128, 55, 93, 255, 128, 128, 128, 128, 128, 128, 128, 128,
    128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
    202, 24, 213, 235, 186, 191, 220, 160, 240, 175, 255, 126, 38, 182, 232, 169, 184, 228, 174, 255, 187, 128, 61, 46, 138, 219, 151, 178, 240, 170, 255, 216, 128,
    1, 112, 230, 250, 199, 191, 247, 159, 255, 255, 128, 166, 109, 228, 252, 211, 215, 255, 174, 128, 128, 128, 39, 77, 162, 232, 172, 180, 245, 178, 255, 255, 128,
    1, 52, 220, 246, 198, 199, 249, 220, 255, 255, 128, 124, 74, 191, 243, 183, 193, 250, 221, 255, 255, 128, 24, 71, 130, 219, 154, 170, 243, 182, 255, 255, 128,
    1, 182, 225, 249, 219, 240, 255, 224, 128, 128, 128, 149, 150, 226, 252, 216, 205, 255, 171, 128, 128, 128, 28, 108, 170, 242, 183, 194, 254, 223, 255, 255, 128,
    1, 81, 230, 252, 204, 203, 255, 192, 128, 128, 128, 123, 102, 209, 247, 188, 196, 255, 233, 128, 128, 128, 20, 95, 153, 243, 164, 173, 255, 203, 128, 128, 128,
    1, 222, 248, 255, 216, 213, 128, 128, 128, 128, 128, 168, 175, 246, 252, 235, 205, 255, 255, 128, 128, 128, 47, 116, 215, 255, 211, 212, 255, 255, 128, 128, 128,
    1, 121, 236, 253, 212, 214, 255, 255, 128, 128, 128, 141, 84, 213, 252, 201, 202, 255, 219, 128, 128, 128, 42, 80, 160, 240, 162, 185, 255, 205, 128, 128, 128,
    1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128, 244, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128, 238, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128
};

/** 14.1. */
const u8 DC_STEP[128] = {
    4, 5, 6, 7, 8, 9, 10, 10, 11, 12, 13, 14, 15, 16, 17, 17, 18, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 25, 25, 26, 27, 28,
    29, 30, 31, 32, 33, 34, 35, 36, 37, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58,
    59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89,
    91, 93, 95, 96, 98, 100, 101, 102, 104, 106, 108, 110, 112, 114, 116, 118, 122, 124, 126, 128, 130, 132, 134, 136, 138, 140, 143, 145,
    148, 151, 154, 157
};

const std::uint16_t AC_STEP[128] = {
    4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
    36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76,
    78, 80, 82, 84, 86, 88, 90, 92, 94, 96, 98, 100, 102, 104, 106, 108, 110, 112, 114, 116, 119, 122, 125, 128, 131, 134, 137, 140,
    143, 146, 149, 152, 155, 158, 161, 164, 167, 170, 173, 177, 181, 185, 189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 234,
    239, 245, 249, 254, 259, 264, 269, 274, 279, 284
};

/** Which probabilities a coefficient has by where it is, and where that is: 13.3, and 13. */
const u8 BAND[16] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7 };
const u8 ZIGZAG[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };

int between(int v, int least, int most) { return v < least ? least : v > most ? most : v; }
u8 to8(int v) { return u8(between(v, 0, 255)); }

/** The boolean decoder: 7. */
class bools {
public:
    bools(std::string_view s = "") : m_s(s) {}

    int get(int probability) {
        if(m_have < 0) fill();

        const std::uint32_t split = 1 + ((m_range - 1) * std::uint32_t(probability) >> 8);
        const std::uint64_t at = std::uint64_t(split) << m_have;
        const bool one = m_value >= at;

        if(one) {
            m_value -= at;
            m_range -= split;
        }
        else m_range = split;

        // The range is never nothing, so that this is seven at the most.
        const int by = std::countl_zero(u8(m_range));

        m_range <<= by;
        m_have -= by;

        return one;
    }

    int bit() { return get(128); }

    int number(int bits) {
        int v = 0;
        while(bits--) v = v << 1 | bit();
        return v;
    }

    /** One that has its sign after it. */
    int with_sign(int bits) {
        const int v = number(bits);
        return bit() ? -v : v;
    }

    /** One that is only there if it says so. */
    int maybe(int bits) { return bit() ? with_sign(bits) : 0; }

    /** Whether it has been asked for more than there was. */
    bool over() const { return m_over; }

private:
    void fill() {
        do {
            if(m_at < m_s.size()) m_value = m_value << 8 | u8(m_s[m_at++]);
            else if(m_have < 0) {
                m_value <<= 8;
                m_over = true;
            }
            else return;

            m_have += 8;
        } while(m_have < 40);
    }

    std::string_view m_s;
    std::size_t m_at = 0;
    std::uint64_t m_value = 0;
    std::uint32_t m_range = 255;
    int m_have = -8;                ///< bits there are beneath the eight that are compared
    bool m_over = false;
};

/** One of the three, with a column before it and a row above, and four more to the right: 12. */
struct plane {
    std::size_t stride = 0;
    std::vector<u8> all;

    void make(std::size_t width, std::size_t height) {
        stride = width + 5;
        all.assign(stride * (height + 1), 0);
        std::fill_n(all.begin(), stride, u8(127));
        for(std::size_t y = 1; y <= height; y++) all[y * stride] = 129;
    }

    u8* at(std::size_t x, std::size_t y) { return &all[(y + 1) * stride + x + 1]; }
};

// -- Prediction: 12.2 and 12.3

void flat(u8* p, std::size_t stride, int n, int v) { for(int y = 0; y < n; y++) std::fill_n(p + std::size_t(y) * stride, n, u8(v)); }

/** L + A - P. */
void motion(u8* p, std::size_t stride, int n) {
    const u8* const above = p - stride;

    for(int y = 0; y < n; y++, p += stride) {
        const int by = int(p[-1]) - above[-1];
        for(int x = 0; x < n; x++) p[x] = to8(above[x] + by);
    }
}

/** A whole block of n by n, which is 16 or 8. */
void predict(u8* p, std::size_t stride, int n, int mode, bool top, bool left) {
    const u8* const above = p - stride;

    if(mode == TM) return motion(p, stride, n);

    if(mode == DC) {
        int sum = 0, of = 0;

        if(!top) { for(int i = 0; i < n; i++) sum += above[i]; of += n; }
        if(!left) { for(int i = 0; i < n; i++) sum += *(p + std::size_t(i) * stride - 1); of += n; }

        return flat(p, stride, n, of ? (sum + of / 2) / of : 128);
    }

    for(int y = 0; y < n; y++, p += stride) {
        if(mode == V) std::copy_n(above, n, p);
        else std::fill_n(p, n, p[-1]);
    }
}

/** One of four by four. @param right the four that are above it and to the right */
void predict_part(u8* p, std::size_t stride, int mode, const u8* right) {
    // The edge, from the bottom of the left up and then along the top.
    u8 edge[13];
    for(std::size_t i = 0; i < 4; i++) {
        edge[3 - i] = *(p + i * stride - 1);
        edge[5 + i] = *(p - stride + i);
        edge[9 + i] = right[i];
    }
    edge[4] = *(p - stride - 1);

    const u8* const E = edge;
    const u8* const A = edge + 5;

    const auto two = [](const u8* q) { return u8((q[0] + q[1] + 1) >> 1); };
    const auto three = [](const u8* q) { return u8((q[-1] + 2 * q[0] + q[1] + 2) >> 2); };
    const auto last = [](int a, int b) { return u8((a + 3 * b + 2) >> 2); };        // of which there is no next
    const auto B = [p, stride](std::size_t y, std::size_t x) -> u8& { return p[y * stride + x]; };

    switch(mode) {
    case B_DC: {
        int sum = 4;
        for(int i = 0; i < 4; i++) sum += A[i] + E[i];
        flat(p, stride, 4, sum >> 3);
        break;
    }
    case B_TM: motion(p, stride, 4); break;
    case B_VE:
        for(std::size_t x = 0; x < 4; x++) B(0, x) = B(1, x) = B(2, x) = B(3, x) = three(A + x);
        break;
    case B_HE:
        for(std::size_t y = 0; y < 4; y++) std::fill_n(&B(y, 0), 4, y == 3 ? last(E[1], E[0]) : three(E + 3 - y));
        break;
    case B_LD:
        B(0, 0) = three(A + 1);
        B(0, 1) = B(1, 0) = three(A + 2);
        B(0, 2) = B(1, 1) = B(2, 0) = three(A + 3);
        B(0, 3) = B(1, 2) = B(2, 1) = B(3, 0) = three(A + 4);
        B(1, 3) = B(2, 2) = B(3, 1) = three(A + 5);
        B(2, 3) = B(3, 2) = three(A + 6);
        B(3, 3) = last(A[6], A[7]);
        break;
    case B_RD:
        B(3, 0) = three(E + 1);
        B(3, 1) = B(2, 0) = three(E + 2);
        B(3, 2) = B(2, 1) = B(1, 0) = three(E + 3);
        B(3, 3) = B(2, 2) = B(1, 1) = B(0, 0) = three(E + 4);
        B(2, 3) = B(1, 2) = B(0, 1) = three(E + 5);
        B(1, 3) = B(0, 2) = three(E + 6);
        B(0, 3) = three(E + 7);
        break;
    case B_VR:
        B(3, 0) = three(E + 2);
        B(2, 0) = three(E + 3);
        B(3, 1) = B(1, 0) = three(E + 4);
        B(2, 1) = B(0, 0) = two(E + 4);
        B(3, 2) = B(1, 1) = three(E + 5);
        B(2, 2) = B(0, 1) = two(E + 5);
        B(3, 3) = B(1, 2) = three(E + 6);
        B(2, 3) = B(0, 2) = two(E + 6);
        B(1, 3) = three(E + 7);
        B(0, 3) = two(E + 7);
        break;
    case B_VL:
        B(0, 0) = two(A);
        B(1, 0) = three(A + 1);
        B(2, 0) = B(0, 1) = two(A + 1);
        B(1, 1) = B(3, 0) = three(A + 2);
        B(2, 1) = B(0, 2) = two(A + 2);
        B(3, 1) = B(1, 2) = three(A + 3);
        B(2, 2) = B(0, 3) = two(A + 3);
        B(3, 2) = B(1, 3) = three(A + 4);
        B(2, 3) = three(A + 5);
        B(3, 3) = three(A + 6);
        break;
    case B_HD:
        B(3, 0) = two(E);
        B(3, 1) = three(E + 1);
        B(2, 0) = B(3, 2) = two(E + 1);
        B(2, 1) = B(3, 3) = three(E + 2);
        B(2, 2) = B(1, 0) = two(E + 2);
        B(2, 3) = B(1, 1) = three(E + 3);
        B(1, 2) = B(0, 0) = two(E + 3);
        B(1, 3) = B(0, 1) = three(E + 4);
        B(0, 2) = three(E + 5);
        B(0, 3) = three(E + 6);
        break;
    default:
        B(0, 0) = two(E + 2);
        B(0, 1) = three(E + 2);
        B(0, 2) = B(1, 0) = two(E + 1);
        B(0, 3) = B(1, 1) = three(E + 1);
        B(1, 2) = B(2, 0) = two(E);
        B(1, 3) = B(2, 1) = last(E[1], E[0]);
        B(2, 2) = B(2, 3) = B(3, 0) = B(3, 1) = B(3, 2) = B(3, 3) = E[0];
        break;
    }
}

// -- What is added to it: 14

/** 14.3, to the first of each of sixteen. What is between is of sixteen bits, as it is there. */
void walsh(const std::int16_t* in, std::int16_t (*to)[16]) {
    std::int16_t some[16];

    for(int i = 0; i < 4; i++) {
        const int a = in[i] + in[12 + i], b = in[4 + i] + in[8 + i], c = in[4 + i] - in[8 + i], d = in[i] - in[12 + i];

        some[i] = std::int16_t(a + b);
        some[4 + i] = std::int16_t(c + d);
        some[8 + i] = std::int16_t(a - b);
        some[12 + i] = std::int16_t(d - c);
    }

    for(int i = 0; i < 4; i++) {
        const std::int16_t* const s = some + 4 * i;
        const int a = s[0] + s[3], b = s[1] + s[2], c = s[1] - s[2], d = s[0] - s[3];

        to[4 * i][0] = std::int16_t((a + b + 3) >> 3);
        to[4 * i + 1][0] = std::int16_t((c + d + 3) >> 3);
        to[4 * i + 2][0] = std::int16_t((a - b + 3) >> 3);
        to[4 * i + 3][0] = std::int16_t((d - c + 3) >> 3);
    }
}

/** 14.4 and 14.5. */
void add(const std::int16_t* in, u8* p, std::size_t stride) {
    const auto cosine = [](int v) { return v + (v * 20091 >> 16); };
    const auto sine = [](int v) { return v * 35468 >> 16; };

    std::int16_t some[16];

    for(int i = 0; i < 4; i++) {
        const int a = in[i] + in[8 + i], b = in[i] - in[8 + i];
        const int c = sine(in[4 + i]) - cosine(in[12 + i]), d = cosine(in[4 + i]) + sine(in[12 + i]);

        some[i] = std::int16_t(a + d);
        some[4 + i] = std::int16_t(b + c);
        some[8 + i] = std::int16_t(b - c);
        some[12 + i] = std::int16_t(a - d);
    }

    for(int i = 0; i < 4; i++, p += stride) {
        const std::int16_t* const s = some + 4 * i;
        const int a = s[0] + s[2] + 4, b = s[0] - s[2] + 4, c = sine(s[1]) - cosine(s[3]), d = cosine(s[1]) + sine(s[3]);

        p[0] = to8(p[0] + ((a + d) >> 3));
        p[1] = to8(p[1] + ((b + c) >> 3));
        p[2] = to8(p[2] + ((b - c) >> 3));
        p[3] = to8(p[3] + ((a - d) >> 3));
    }
}

// -- The loop filter: 15

/** What decides about an edge: 15.4. */
struct limits { int edge = 0, inside = 0, variance = 0; };

int signed8(int v) { return between(v, -128, 127); }

/** @param by from one side of the edge to the other. @return what the two beside it were moved by */
int adjust(u8* p, std::ptrdiff_t by, bool outer) {
    const int p1 = p[-2 * by], p0 = p[-by], q0 = p[0], q1 = p[by];
    const int a = signed8((outer ? signed8(p1 - q1) : 0) + 3 * (q0 - p0));
    const int f = signed8(a + 4) >> 3;

    p[-by] = to8(p0 + (signed8(a + 3) >> 3));
    p[0] = to8(q0 - f);

    return f;
}

bool near(const u8* p, std::ptrdiff_t by, int edge) { return std::abs(p[-by] - p[0]) * 2 + std::abs(p[-2 * by] - p[by]) / 2 <= edge; }

/** 15.2. */
void simple(u8* p, std::ptrdiff_t along, std::ptrdiff_t by, int edge) {
    for(int i = 0; i < 16; i++, p += along) if(near(p, by, edge)) adjust(p, by, true);
}

/** 15.3. @param whole between two macroblocks, and not in one */
void normal(u8* p, std::ptrdiff_t along, std::ptrdiff_t by, int n, const limits& l, bool whole) {
    const int edge = whole ? l.edge + 4 : l.edge;

    for(int i = 0; i < n; i++, p += along) {
        const auto step = [p, by](int k) { return std::abs(p[k * by] - p[(k + 1) * by]); };

        if(!near(p, by, edge) || step(-4) > l.inside || step(-3) > l.inside || step(-2) > l.inside ||
           step(0) > l.inside || step(1) > l.inside || step(2) > l.inside) continue;

        if(step(-2) > l.variance || step(0) > l.variance) adjust(p, by, true);
        else if(!whole) {
            const int p1 = p[-2 * by], q1 = p[by], a = (adjust(p, by, false) + 1) >> 1;

            p[-2 * by] = to8(p1 + a);
            p[by] = to8(q1 - a);
        }
        else {
            const int w = signed8(signed8(p[-2 * by] - p[by]) + 3 * (p[0] - p[-by]));

            for(int k = 0; k < 3; k++) {
                const int a = signed8(((27 - 9 * k) * w + 63) >> 7);

                p[k * by] = to8(p[k * by] - a);
                p[(-1 - k) * by] = to8(p[(-1 - k) * by] + a);
            }
        }
    }
}

class decoder {
public:
    decoder(std::string_view s, std::size_t most) : m_s(s), m_most(most) {}

    picture run(std::size_t& rows) {
        header();

        std::size_t y = 0;
        while(y < m_down && row(y)) y++;

        if(!y) throw error("it ends too soon");

        if(m_filter) for(std::size_t v = 0; v < y; v++) for(std::size_t x = 0; x < m_across; x++) filter(x, v);

        rows = std::min(m_height, y * 16);

        return pixels(rows);
    }

private:
    std::size_t byte(std::size_t at) const { return u8(m_s[at]); }

    /** 9.2 to 9.11, and 19.2. */
    void header() {
        if(m_s.size() < 10) throw error("it ends too soon");

        const std::size_t tag = byte(0) | byte(1) << 8 | byte(2) << 16, first = tag >> 5;

        // 9.1. Zero is a key frame.
        if((tag & 1) || (tag >> 1 & 7) > 3 || !(tag >> 4 & 1) || m_s.substr(3, 3) != "\x9d\x01\x2a") throw error("a header that is not one");

        m_width = (byte(6) | byte(7) << 8) & 0x3FFF;
        m_height = (byte(8) | byte(9) << 8) & 0x3FFF;

        if(!m_width || !m_height) throw error("a picture of no size");
        if(m_width > m_most / m_height) throw error("larger than it may be");
        if(first > m_s.size() - 10) throw error("it ends too soon");

        bools& in = m_modes = bools(m_s.substr(10, first));

        in.number(2);                       // the colours, of which there is one kind, and whether they need clamping

        // 9.3
        int level[4] = {}, step[4] = {};

        // Whether what is said of them is instead of what there is for all of it,
        // or on top of that. Where nothing is said it is instead, and nothing:
        // libwebp has it so, and the RFC's own decoder the other way.
        bool instead = true;

        m_segments = in.bit();

        if(m_segments) {
            m_map = in.bit();

            if(in.bit()) {
                instead = in.bit();
                for(int& v : step) v = in.maybe(7);
                for(int& v : level) v = in.maybe(6);
            }

            if(m_map) for(int& v : m_segment) v = in.bit() ? in.number(8) : 255;
        }

        // 9.4
        m_simple = in.bit();

        const int whole = in.number(6), sharp = in.number(3);
        int by_mode[2] = {};

        if(in.bit() && in.bit()) {
            int all[8];
            for(int& v : all) v = in.maybe(6);

            by_mode[0] = all[0];            // for a frame that is made of itself
            by_mode[1] = all[4];            // and for B_PRED
        }

        m_filter = whole != 0;

        // 9.5
        const std::size_t parts = std::size_t(1) << in.number(2);

        std::string_view left = m_s.substr(10 + first);

        if(left.size() < 3 * (parts - 1)) throw error("it ends too soon");

        const std::string_view sizes = left.substr(0, 3 * (parts - 1));

        left.remove_prefix(sizes.size());

        for(std::size_t i = 0; i < parts; i++) {
            const std::size_t at = 3 * i;
            const std::size_t n = i + 1 == parts ? left.size() :
                std::min(left.size(), std::size_t(u8(sizes[at])) | std::size_t(u8(sizes[at + 1])) << 8 | std::size_t(u8(sizes[at + 2])) << 16);

            m_parts.push_back(bools(left.substr(0, n)));
            left.remove_prefix(n);
        }

        // 9.6, and 14.1 for what is made of them.
        const int base = in.number(7);
        int more[5];
        for(int& v : more) v = in.maybe(4);

        for(int i = 0; i < 4; i++) {
            const int q = m_segments ? (instead ? 0 : base) + step[i] : base;

            const auto dc = [q](int d) { return int(DC_STEP[between(q + d, 0, 127)]); };
            const auto ac = [q](int d) { return int(AC_STEP[between(q + d, 0, 127)]); };

            steps& s = m_steps[i];

            s.y[0] = dc(more[0]);
            s.y[1] = ac(0);
            s.y2[0] = dc(more[1]) * 2;
            s.y2[1] = std::max(8, ac(more[2]) * 155 / 100);
            s.uv[0] = std::min(132, dc(more[3]));
            s.uv[1] = ac(more[4]);

            // 15.4. Not kept between 0 and 63 before the second of them is
            // added, where the RFC's own decoder does that.
            for(int b = 0; b < 2; b++) {
                const int f = between((m_segments ? (instead ? 0 : whole) + level[i] : whole) + by_mode[0] + (b ? by_mode[1] : 0), 0, 63);

                limits& l = m_limits[i][b];

                if(!f) continue;

                l.inside = f;
                if(sharp) l.inside = std::min(f >> (sharp > 4 ? 2 : 1), 9 - sharp);
                l.inside = std::max(1, l.inside);
                l.edge = 2 * f + l.inside;
                l.variance = f >= 40 ? 2 : f >= 15 ? 1 : 0;
            }
        }

        in.bit();                           // whether to keep what is next for another frame

        for(std::size_t i = 0; i < PROBABILITIES; i++)
            m_probability[i / 264][i / 33 % 8][i / 11 % 3][i % 11] = in.get(UPDATE_PROBABILITY[i]) ? u8(in.number(8)) : DEFAULT_PROBABILITY[i];

        // 9.11
        m_skips = in.bit();
        if(m_skips) m_skip = in.number(8);

        if(in.over()) throw error("it ends too soon");

        m_across = (m_width + 15) / 16;
        m_down = (m_height + 15) / 16;

        m_y.make(m_across * 16, m_down * 16);
        m_u.make(m_across * 8, m_down * 8);
        m_v.make(m_across * 8, m_down * 8);

        m_blocks.resize(m_across * m_down);
        m_above.resize(m_across);
    }

    /** What the blocks beside one have to know of it: 11.3 and 13.3. */
    struct beside {
        u8 modes[4] = {};                   ///< B_DC
        bool y[4] = {}, u[2] = {}, v[2] = {}, y2 = false;
    };

    /** A row of macroblocks. @return false if it ended before there was all of it */
    bool row(std::size_t y) {
        bools& in = m_parts[y & (m_parts.size() - 1)];
        beside left;

        for(std::size_t x = 0; x < m_across; x++) {
            macroblock(in, x, y, left, m_above[x]);

            if(m_modes.over() || in.over()) return false;
        }

        return true;
    }

    /** 11 and 19.3, and then 13. */
    void macroblock(bools& in, std::size_t x, std::size_t y, beside& left, beside& above) {
        bools& m = m_modes;

        const int segment = !m_map ? 0 : m.get(m_segment[0]) ? 2 + m.get(m_segment[2]) : m.get(m_segment[1]);
        const bool skip = m_skips && m.get(m_skip);
        const bool parts = !m.get(145);

        int mode = DC;
        u8 modes[16];

        if(parts) {
            for(int i = 0; i < 16; i++) {
                u8& a = above.modes[i & 3];
                u8& l = left.modes[i >> 2];

                modes[i] = a = l = u8(part(MODE_PROBABILITY + (a * MODES + l) * (MODES - 1)));
            }
        }
        else {
            mode = m.get(156) ? (m.get(128) ? TM : H) : m.get(163) ? V : DC;

            std::fill_n(above.modes, 4, u8(mode));
            std::fill_n(left.modes, 4, u8(mode));
        }

        const int colours = !m.get(142) ? DC : !m.get(114) ? V : m.get(183) ? TM : H;

        std::int16_t c[24][16] = {};
        bool any = false;

        if(!skip) any = residue(in, m_steps[segment], !parts, c, left, above);
        else {
            // 13.3: one that has no Y2 says nothing about it to the next.
            std::fill_n(left.y, 4, false);
            std::fill_n(above.y, 4, false);
            for(std::size_t i = 0; i < 2; i++) left.u[i] = left.v[i] = above.u[i] = above.v[i] = false;
            if(!parts) left.y2 = above.y2 = false;
        }

        m_blocks[y * m_across + x] = { u8(segment), parts, any || parts };

        u8* const p = m_y.at(x * 16, y * 16);
        const std::size_t stride = m_y.stride;

        if(parts) {
            // The four above to the right, which are for those down the right
            // side as well: there is nothing beside those yet. After the last
            // in a row it is the one before them, four times.
            u8 beyond[4];
            const u8* const over = p - stride + 16;

            if(y && x + 1 == m_across) std::fill_n(beyond, 4, over[-1]);
            else std::copy_n(over, 4, beyond);

            for(std::size_t i = 0; i < 16; i++) {
                u8* const q = p + (i >> 2) * 4 * stride + (i & 3) * 4;
                u8 right[4];

                std::copy_n((i & 3) == 3 ? beyond : q - stride + 4, 4, right);

                predict_part(q, stride, modes[i], right);
                if(any) add(c[i], q, stride);
            }
        }
        else {
            predict(p, stride, 16, mode, !y, !x);
            if(any) for(std::size_t i = 0; i < 16; i++) add(c[i], p + (i >> 2) * 4 * stride + (i & 3) * 4, stride);
        }

        for(plane* const of : { &m_u, &m_v }) {
            u8* const q = of->at(x * 8, y * 8);
            const std::int16_t (* const in_it)[16] = c + (of == &m_u ? 16 : 20);

            predict(q, of->stride, 8, colours, !y, !x);
            if(any) for(std::size_t i = 0; i < 4; i++) add(in_it[i], q + (i >> 1) * 4 * of->stride + (i & 1) * 4, of->stride);
        }
    }

    /** The tree of 11.2. */
    int part(const u8* p) {
        bools& m = m_modes;

        if(!m.get(p[0])) return B_DC;
        if(!m.get(p[1])) return B_TM;
        if(!m.get(p[2])) return B_VE;
        if(!m.get(p[3])) return !m.get(p[4]) ? B_HE : !m.get(p[5]) ? B_RD : B_VR;
        if(!m.get(p[6])) return B_LD;
        if(!m.get(p[7])) return B_VL;
        return !m.get(p[8]) ? B_HD : B_HU;
    }

    struct steps { int y[2], y2[2], uv[2]; };

    /**
     * @return whether there is anything in it, by libwebp's rule: a block has
     *         something if it goes on past the first, though it be noughts to
     *         the end, or if there is a first after the Y2 has been put in. The
     *         RFC asks whether anything was sent.
     */
    bool residue(bools& in, const steps& s, bool whole, std::int16_t (*c)[16], beside& left, beside& above) {
        int first = 0;
        bool any = false;

        if(whole) {
            std::int16_t dc[16] = {};
            const int n = coefficients(in, m_probability[1], left.y2 + above.y2, s.y2, 0, dc);

            left.y2 = above.y2 = n > 0;
            walsh(dc, c);
            first = 1;
        }

        const auto one = [&](const u8 (*p)[3][11], const int* by, bool& l, bool& a, std::int16_t* to) {
            const int n = coefficients(in, p, l + a, by, first, to);

            l = a = n > first;
            any = any || n > 1 || to[0];
        };

        for(std::size_t i = 0; i < 16; i++) one(m_probability[whole ? 0 : 3], s.y, left.y[i >> 2], above.y[i & 3], c[i]);

        first = 0;

        for(std::size_t i = 0; i < 4; i++) one(m_probability[2], s.uv, left.u[i >> 1], above.u[i & 1], c[16 + i]);
        for(std::size_t i = 0; i < 4; i++) one(m_probability[2], s.uv, left.v[i >> 1], above.v[i & 1], c[20 + i]);

        return any;
    }

    /** 13.2. @return where it ended: after the last of them, or 16 */
    static int coefficients(bools& in, const u8 (*p)[3][11], int beside, const int* by, int n, std::int16_t* to) {
        const u8* q = p[BAND[n]][beside];

        while(in.get(q[0])) {
            while(!in.get(q[1])) {
                if(++n == 16) return 16;
                q = p[BAND[n]][0];
            }

            int v = 1;

            if(in.get(q[2])) v = larger(in, q);

            // Of sixteen bits, and what is more than there is room for is lost.
            to[ZIGZAG[n]] = std::int16_t((in.bit() ? -v : v) * by[n > 0]);

            if(++n == 16) return 16;

            q = p[BAND[n]][v > 1 ? 2 : 1];
        }

        return n;
    }

    static int larger(bools& in, const u8* p) {
        if(!in.get(p[3])) return !in.get(p[4]) ? 2 : 3 + in.get(p[5]);

        static const u8 MORE[6][12] = {
            { 159 }, { 165, 145 }, { 173, 148, 140 }, { 176, 155, 140, 135 }, { 180, 157, 141, 134, 130 },
            { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129 }
        };
        static const int LEAST[6] = { 5, 7, 11, 19, 35, 67 };

        int kind;

        if(!in.get(p[6])) kind = in.get(p[7]);
        else {
            const int high = in.get(p[8]);
            kind = 2 + 2 * high + in.get(p[9 + high]);
        }

        int v = 0;
        for(const u8* q = MORE[kind]; *q; q++) v = 2 * v + in.get(*q);

        return LEAST[kind] + v;
    }

    /** 15.1, one macroblock. */
    void filter(std::size_t x, std::size_t y) {
        const block& b = m_blocks[y * m_across + x];
        const limits& l = m_limits[b.segment][b.parts];

        if(!l.edge) return;

        const std::ptrdiff_t down = std::ptrdiff_t(m_y.stride), less = std::ptrdiff_t(m_u.stride);
        u8* const p = m_y.at(x * 16, y * 16);

        if(m_simple) {
            if(x) simple(p, down, 1, l.edge + 4);
            if(b.inside) for(int i = 4; i < 16; i += 4) simple(p + i, down, 1, l.edge);
            if(y) simple(p, 1, down, l.edge + 4);
            if(b.inside) for(int i = 4; i < 16; i += 4) simple(p + i * down, 1, down, l.edge);
            return;
        }

        u8* const of[2] = { m_u.at(x * 8, y * 8), m_v.at(x * 8, y * 8) };

        if(x) {
            normal(p, down, 1, 16, l, true);
            for(u8* const q : of) normal(q, less, 1, 8, l, true);
        }
        if(b.inside) {
            for(int i = 4; i < 16; i += 4) normal(p + i, down, 1, 16, l, false);
            for(u8* const q : of) normal(q + 4, less, 1, 8, l, false);
        }
        if(y) {
            normal(p, 1, down, 16, l, true);
            for(u8* const q : of) normal(q, 1, less, 8, l, true);
        }
        if(b.inside) {
            for(int i = 4; i < 16; i += 4) normal(p + i * down, 1, down, 16, l, false);
            for(u8* const q : of) normal(q + 4 * less, 1, less, 8, l, false);
        }
    }

    // -- Pixels, of which the RFC says nothing. What follows is libwebp's way:
    // Copyright (c) 2010, Google Inc. All rights reserved. See NOTICE.

    /** A row of colours made as wide as the picture, out of the nearer row of them and the further. */
    void wider(const u8* near, const u8* far, std::vector<u8>& to) const {
        const std::size_t half = (m_width - 1) / 2;

        to[0] = u8((3 * near[0] + far[0] + 2) >> 2);

        for(std::size_t i = 1; i <= half; i++) {
            const int all = near[i - 1] + near[i] + far[i - 1] + far[i] + 8;
            const int one = (all + 2 * (near[i] + far[i - 1])) >> 3, other = (all + 2 * (near[i - 1] + far[i])) >> 3;

            to[2 * i - 1] = u8((one + near[i - 1]) >> 1);
            to[2 * i] = u8((other + near[i]) >> 1);
        }

        if(m_width % 2 == 0) to[m_width - 1] = u8((3 * near[half] + far[half] + 2) >> 2);
    }

    picture pixels(std::size_t rows) {
        picture out;

        out.width = m_width;
        out.height = m_height;
        out.rgba.resize(m_width * m_height * 4);

        std::vector<u8> us(m_width), vs(m_width);
        const std::size_t half = (rows + 1) / 2;

        const auto clip = [](int v) { return v < 0 ? u8(0) : v >= 256 << 6 ? u8(255) : u8(v >> 6); };

        for(std::size_t y = 0; y < rows; y++) {
            const std::size_t near = y / 2, far = y % 2 ? std::min(near + 1, half - 1) : near ? near - 1 : 0;

            wider(m_u.at(0, near), m_u.at(0, far), us);
            wider(m_v.at(0, near), m_v.at(0, far), vs);

            const u8* const from = m_y.at(0, y);
            u8* to = &out.rgba[y * m_width * 4];

            for(std::size_t x = 0; x < m_width; x++, to += 4) {
                const int l = from[x] * 19077 >> 8, u = us[x], v = vs[x];

                to[0] = clip(l + (v * 26149 >> 8) - 14234);
                to[1] = clip(l - (u * 6419 >> 8) - (v * 13320 >> 8) + 8708);
                to[2] = clip(l + (u * 33050 >> 8) - 17685);
                to[3] = 255;
            }
        }

        return out;
    }

    /** Of a macroblock, for the filter. */
    struct block { u8 segment; bool parts, inside; };

    const std::string_view m_s;
    const std::size_t m_most;

    std::size_t m_width = 0, m_height = 0;
    std::size_t m_across = 0, m_down = 0;       ///< in macroblocks

    bools m_modes;                              ///< the first partition
    std::vector<bools> m_parts;

    bool m_segments = false, m_map = false, m_skips = false;
    int m_segment[3] = { 255, 255, 255 }, m_skip = 0;
    steps m_steps[4] = {};
    u8 m_probability[4][8][3][11];

    bool m_filter = false, m_simple = false;
    limits m_limits[4][2];                      ///< by the segment, and whether it is in parts

    plane m_y, m_u, m_v;
    std::vector<block> m_blocks;
    std::vector<beside> m_above;
};

}

picture vp8(std::string_view s, std::size_t most, std::size_t& rows) { return decoder(s, most).run(rows); }

}
}
}
