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

#include <cstring>
#include <iostream>
#include <string>

#include <jlib/media/AudioFile.hh>
#include <jlib/media/Type.hh>

using jlib::media::AudioFile;

static int failures = 0;

static void expect(const AudioFile& f, int p, int value) {
    const int got = f.get(p);

    if(got != value) {
        std::cerr << "media_audiofile_test: " << f.get_bits_per_sample()
                  << " bit sample " << p << " is " << got << ", not " << value
                  << "\n";
        ++failures;
    }
}

static void refused(const AudioFile& f, int p) {
    try {
        f.get(p);

        std::cerr << "media_audiofile_test: " << f.get_bits_per_sample()
                  << " bit sample " << p << " was not refused\n";
        ++failures;
    }
    catch(AudioFile::exception&) {}
}

int main() {
    const short samples[] = { 0, 1000, -2000, 3000 };
    std::string pcm(sizeof(samples), '\0');
    std::memcpy(&pcm[0], samples, sizeof(samples));

    AudioFile f;
    f.set_format(jlib::media::Type::PCM_S16_LE);
    f.set_bits_per_sample(16);
    f.set_pcm(pcm);

    for(int i = 0; i < 4; i++)
        expect(f, i, samples[i]);

    refused(f, 4);
    refused(f, -1);

    // A trailing odd byte is not a sample.
    f.set_pcm(pcm + "x");
    refused(f, 4);

    f.set_format(jlib::media::Type::PCM_U8);
    f.set_bits_per_sample(8);
    f.set_pcm(std::string("\x00\x7f\xff", 3));

    expect(f, 1, 127);
    expect(f, 2, 255);
    refused(f, 3);

    // Sizes get() does not decode are refused, not read as silence.
    for(int bits : { 0, 4, 24, 32 }) {
        f.set_bits_per_sample(bits);
        refused(f, 0);
    }

    return failures ? 1 : 0;
}
