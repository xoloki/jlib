/* -*- mode: C++ c-basic-offset: 4  -*-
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
 *
 */
#ifndef JLIB_TESTS_KQUANT_VALUES_HH
#define JLIB_TESTS_KQUANT_VALUES_HH

/**
 * Real dequantised weights from a real K-quantised file.
 *
 * From the official `gguf` Python package's `dequantize()` reading
 * Qwen2.5-Coder-7B-Instruct-Q4_K_M.gguf, by the Qwen team and under the Apache
 * License 2.0 -- not from this code, and not by hand. A
 * dequantiser is exactly the kind of thing that can look right and be wrong
 * in the fourth decimal, and round-tripping cannot catch it because there is
 * nothing to round-trip against.
 *
 * The two tensors are chosen because Q4_K_M is a **mixture** -- `ffn_gate` is
 * q4_K and `ffn_down` is q6_K in the same file -- so one file exercises both
 * formats, which is also why reading such a file needs both.
 *
 * The expected values are exact, not approximate: dequantisation is integer
 * arithmetic and two f16 multiplies, so a correct implementation reproduces
 * them bit for bit. Any tolerance here would be hiding something.
 */
struct kquant_case {
    const char* tensor;
    const char* type;
    int count;
    float first[64];
};

static const kquant_case KQUANT[] = {
    { "blk.0.ffn_gate.weight", "q4_K", 64, {
        -0.0176804066f, -0.0332679749f, -0.00728869438f, 0.01349473f,
        -0.0280721188f, 0.0082988739f, -0.00209283829f, -0.0124845505f,
        -0.0124845505f, 0.00310301781f, -0.0176804066f, 0.00310301781f,
        0.01349473f, 0.0082988739f, -0.00209283829f, -0.0228762627f,
        0.01349473f, 0.0082988739f, 0.01349473f, 0.0394740105f,
        -0.0228762627f, -0.00728869438f, -0.0332679749f, -0.00209283829f,
        -0.0124845505f, -0.0124845505f, -0.00209283829f, 0.0186905861f,
        0.00310301781f, -0.0176804066f, 0.00310301781f, 0.0446698666f,
        -0.00618219376f, -0.0163004398f, 0.00899517536f, 0.0241725445f,
        0.00899517536f, -0.0213595629f, 0.00393605232f, -0.0163004398f,
        0.00899517536f, 0.0140542984f, -0.00112307072f, -0.00618219376f,
        -0.00112307072f, -0.0112413168f, 0.0241725445f, -0.0264186859f,
        0.00899517536f, -0.0163004398f, -0.00618219376f, 0.0140542984f,
        0.0140542984f, 0.00393605232f, 0.00899517536f, 0.0140542984f,
        -0.0264186859f, -0.0163004398f, 0.0494681597f, 0.0342907906f,
        0.00393605232f, -0.0213595629f, -0.0112413168f, 0.0241725445f,
    } },
    { "blk.0.ffn_down.weight", "q6_K", 64, {
        -0.0118093491f, -0.0132855177f, 0.0118093491f, -0.0044285059f,
        0.0206663609f, -0.00516659021f, 0.0f, -0.0154997706f,
        -0.000738084316f, -0.0228806138f, -0.0169759393f, 0.0088570118f,
        -0.016237855f, 0.00664275885f, 0.00147616863f, 0.00959509611f,
        0.00234735012f, 0.0129104257f, -0.00234735012f, -0.00117367506f,
        0.0164314508f, -0.0258208513f, -0.00352102518f, -0.00704205036f,
        0.0105630755f, 0.00234735012f, -0.0117367506f, 0.00234735012f,
        0.0117367506f, -0.00234735012f, 0.0375576019f, -0.0164314508f,
        -0.0106477737f, 0.0f, 0.0f, -0.0138421059f,
        -0.034072876f, -0.00319433212f, -0.0042591095f, 0.00212955475f,
        0.0f, 0.017036438f, 0.00745344162f, 0.0138421059f,
        -0.00319433212f, -0.00319433212f, -0.0319433212f, -0.0159716606f,
        0.0326693058f, -0.00653386116f, 0.0182948112f, 0.016988039f,
        0.0300557613f, 0.0130677223f, -0.0039203167f, -0.0405099392f,
        0.00261354446f, 0.0182948112f, 0.0130677223f, -0.016988039f,
        -0.00261354446f, -0.0039203167f, -0.00261354446f, -0.0300557613f,
    } },
};

#endif // JLIB_TESTS_KQUANT_VALUES_HH
