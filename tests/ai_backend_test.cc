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

// One sequence of operations, every backend, every element type.
//
// This is the test the abstraction exists for.  jlib/cuda/neural.hh was a
// fork of the network that silently missed three fixes because nothing compared it
// against the original (#138); the point of ai::backend is that there is one
// algorithm and the device is a parameter, and the point of this file is to
// keep the parameters honest about each other.
//
// The host backend is the oracle: it is naive, immediate, and made of
// math::matrix, so there is nothing clever in it to be wrong about twice.

#include <jlib/ai/backend.hh>
#include <jlib/ai/attention.hh>

#ifdef HAVE_METAL
#include <jlib/metal/backend.hh>
#endif

#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "confined.hh"

namespace ai = jlib::ai;

using jlib::math::matrix;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

static bool no_gpu = false;

/** Metal did not come up: a failure, but in a sandbox, which has no GPU. */
[[maybe_unused]] static void without_metal(const std::string& why) {
    if(jlib::tests::confined()) no_gpu = true;
    else ok("  the Metal backend comes up", false, why);
}

template<typename T>
static matrix<T> random_matrix(uint m, uint n, std::mt19937& gen) {
    // A modest range on purpose.  fp16 has about three decimal digits and
    // tops out near 65504; a comparison that overflowed one type and not the
    // other would be measuring the range rather than the arithmetic.
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);

    matrix<T> a(m, n);

    for(uint r = 0; r < m; r++)
        for(uint c = 0; c < n; c++)
            a(r, c) = T(d(gen));

    return a;
}

template<typename T>
static double worst(const matrix<T>& a, const matrix<T>& b) {
    if(a.M != b.M || a.N != b.N) return 1e9;

    double w = 0;

    for(uint r = 0; r < a.M; r++)
        for(uint c = 0; c < a.N; c++)
            w = std::max(w, std::fabs(double(float(a(r,c))) - double(float(b(r,c)))));

    return w;
}

/**
 * A forward layer and the start of a backward one, which between them use
 * every operation the interface has.
 */
template<typename T>
static matrix<T> exercise(ai::backend<T>& b, const matrix<T>& w,
                          const matrix<T>& x, const matrix<T>& target)
{
    typename ai::backend<T>::tensor_ptr tw = b.make(w);
    typename ai::backend<T>::tensor_ptr tx = b.make(x);
    typename ai::backend<T>::tensor_ptr tt = b.make(target);

    typename ai::backend<T>::tensor_ptr z = b.make(w.M, x.N);
    typename ai::backend<T>::tensor_ptr a = b.make(w.M, x.N);
    typename ai::backend<T>::tensor_ptr e = b.make(w.M, x.N);
    typename ai::backend<T>::tensor_ptr s = b.make(w.M, x.N);
    typename ai::backend<T>::tensor_ptr g = b.make(w.M, w.N);

    b.multiply(tw, tx, z);                          // z = w x
    b.activate(ai::activation::sigmoid, z, a);      // a = f(z)
    b.subtract(tt, a, e);                           // e = target - a
    b.slope(ai::activation::sigmoid, a, s);         // s = f'(a)
    b.hadamard(e, s, e);                            // e = e * s
    b.multiply_nt(e, tx, g);                        // g = e x^T
    b.add_scaled(T(0.5), g, tw);                    // w += 0.5 g

    b.wait();

    return tw->read();
}

template<typename T>
static void one_type(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\n" << name << ":\n";

    std::mt19937 gen(20260830);

    // Rectangular and all different, because a transpose error cannot make a
    // correctly shaped answer by accident that way.
    const matrix<T> w = random_matrix<T>(5, 3, gen);
    const matrix<T> x = random_matrix<T>(3, 7, gen);
    const matrix<T> t = random_matrix<T>(5, 7, gen);

    std::vector<matrix<T> > results;

    for(ai::backend<T>* b : backends) {
        results.push_back(exercise(*b, w, x, t));

        ok(std::string("  ") + b->name() + " ran the sequence",
           results.back().M == 5 && results.back().N == 3,
           std::to_string(results.back().M) + "x" + std::to_string(results.back().N));
    }

    for(std::size_t i = 1; i < results.size(); i++) {
        const double d = worst(results[0], results[i]);

        // Loose for fp16, which carries about three decimal digits, and the
        // sequence above has a multiply, a sigmoid and another multiply in it.
        // The bound is there to catch a wrong operation, not to measure
        // rounding: a transposed multiply or a swapped operand moves this by
        // whole numbers.
        const double tol = (sizeof(T) == 2) ? 2e-2 : 1e-5;

        ok(std::string("  ") + backends[i]->name() + " agrees with " + backends[0]->name(),
           d < tol, "worst " + std::to_string(d) + ", tolerance " + std::to_string(tol));
    }
}

/** Softmax and RMS norm, which are the first operations that reduce. */
template<typename T>
static void the_reductions(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\nreductions, " << name << ":\n";

    std::mt19937 gen(31);

    // Rectangular, and taller than it is wide, because these reduce down a
    // column: a square would let a rows/cols mix-up produce a plausible answer.
    const matrix<T> x = random_matrix<T>(7, 4, gen);

    matrix<T> w(7, 1);
    for(uint r = 0; r < 7; r++) w(r,0) = T(0.5f + 0.1f * r);

    std::vector<matrix<T> > soft, rms;

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr tx = b->make(x);
        typename ai::backend<T>::tensor_ptr tw = b->make(w);
        typename ai::backend<T>::tensor_ptr ts = b->make(7, 4);
        typename ai::backend<T>::tensor_ptr tr = b->make(7, 4);

        b->softmax(tx, ts);
        b->rms_norm(tx, tw, tr, 1e-5f);
        b->wait();

        soft.push_back(ts->read());
        rms.push_back(tr->read());
    }

    // Each column sums to one, which is the defining property and does not
    // need a second implementation to check.
    for(std::size_t i = 0; i < backends.size(); i++) {
        double furthest = 0;

        for(uint c = 0; c < 4; c++) {
            double sum = 0;

            for(uint r = 0; r < 7; r++) sum += double(float(soft[i](r,c)));

            furthest = std::max(furthest, std::fabs(sum - 1.0));
        }

        ok(std::string("  ") + backends[i]->name() + ": every softmax column sums to one",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-6),
           "furthest from 1 was " + std::to_string(furthest));
    }

    // And RMS norm leaves each column with unit root-mean-square, once the
    // per-feature weight is divided back out.
    for(std::size_t i = 0; i < backends.size(); i++) {
        double furthest = 0;

        for(uint c = 0; c < 4; c++) {
            double ss = 0;

            for(uint r = 0; r < 7; r++) {
                const double v = double(float(rms[i](r,c))) / double(float(w(r,0)));
                ss += v * v;
            }

            furthest = std::max(furthest, std::fabs(std::sqrt(ss / 7.0) - 1.0));
        }

        // Just *under* one, not exactly one, and deliberately: eps sits in the
        // denominator, so the result is scaled by 1/sqrt(1 + eps/ms).  For
        // values in [-1,1] that is about 1.4e-5 low, which is what this
        // measures -- the first version of this assertion used 1e-5 and caught
        // eps rather than a bug.  A real error here is of order one.
        ok(std::string("  ") + backends[i]->name() + ": rms_norm leaves unit RMS",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-3),
           "furthest from 1 was " + std::to_string(furthest));
    }

    for(std::size_t i = 1; i < backends.size(); i++) {
        const double tol = (sizeof(T) == 2) ? 2e-2 : 1e-5;

        ok(std::string("  ") + backends[i]->name() + " agrees on softmax",
           worst(soft[0], soft[i]) < tol, std::to_string(worst(soft[0], soft[i])));

        ok(std::string("  ") + backends[i]->name() + " agrees on rms_norm",
           worst(rms[0], rms[i]) < tol, std::to_string(worst(rms[0], rms[i])));
    }
}

/** The reason softmax subtracts the column maximum. */
template<typename T>
static void softmax_survives_a_large_score(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nsoftmax survives a large score, " << name << ":\n";

    // 800, not 90.  exp(90) overflows a float and this test was written with
    // that in mind -- but the host reference accumulates in double, where
    // exp(90) is about 1.2e39 and perfectly finite, so removing the
    // max-subtraction from the host failed to fail.  exp(800) overflows every
    // type involved, so one value covers both backends.
    //
    // The input itself stays representable: 800 fits in fp16, whose ceiling is
    // 65504.  It is exp() that cannot survive it.
    const float big = 800.0f;

    matrix<T> x(3, 2);
    x(0,0) = T(big);   x(0,1) = T(0.0f);
    x(1,0) = T(0.0f);  x(1,1) = T(big);
    x(2,0) = T(-big);  x(2,1) = T(0.0f);

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr tx = b->make(x);
        typename ai::backend<T>::tensor_ptr ts = b->make(3, 2);

        b->softmax(tx, ts);
        b->wait();

        const matrix<T> got = ts->read();

        bool finite = true;
        double sum0 = 0;

        for(uint r = 0; r < 3; r++) {
            for(uint c = 0; c < 2; c++)
                if(!std::isfinite(float(got(r,c)))) finite = false;

            sum0 += double(float(got(r,0)));
        }

        ok(std::string("  ") + b->name() + ": no nan or inf", finite);

        ok(std::string("  ") + b->name() + ": and the column still sums to one",
           std::fabs(sum0 - 1.0) < ((sizeof(T) == 2) ? 5e-3 : 1e-6),
           std::to_string(sum0));

        // The largest score should take essentially all of the mass.
        ok(std::string("  ") + b->name() + ": with the mass on the largest score",
           double(float(got(0,0))) > 0.99, std::to_string(float(got(0,0))));
    }
}

/** Run one head of attention and bring the result back. */
template<typename T>
static matrix<T> run_attention(ai::backend<T>& b, const matrix<T>& q,
                               const matrix<T>& k, const matrix<T>& v, bool causal)
{
    typename ai::backend<T>::tensor_ptr tq = b.make(q);
    typename ai::backend<T>::tensor_ptr tk = b.make(k);
    typename ai::backend<T>::tensor_ptr tv = b.make(v);

    typename ai::backend<T>::tensor_ptr sc = b.make(k.N, q.N);
    typename ai::backend<T>::tensor_ptr pr = b.make(k.N, q.N);
    typename ai::backend<T>::tensor_ptr out = b.make(v.M, q.N);

    ai::attention(b, tq, tk, tv, sc, pr, out, causal);
    b.wait();

    return out->read();
}

/** Attention: the first composite, built from primitives rather than a virtual. */
template<typename T>
static void the_attention(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\nattention, " << name << ":\n";

    const unsigned int d = 6;
    const unsigned int n = 5;

    std::mt19937 gen(101);

    const matrix<T> q = random_matrix<T>(d, n, gen);
    const matrix<T> k = random_matrix<T>(d, n, gen);
    const matrix<T> v = random_matrix<T>(d, n, gen);

    std::vector<matrix<T> > got;

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr tq = b->make(q);
        typename ai::backend<T>::tensor_ptr tk = b->make(k);
        typename ai::backend<T>::tensor_ptr tv = b->make(v);

        typename ai::backend<T>::tensor_ptr sc = b->make(n, n);
        typename ai::backend<T>::tensor_ptr pr = b->make(n, n);
        typename ai::backend<T>::tensor_ptr out = b->make(d, n);

        ai::attention(*b, tq, tk, tv, sc, pr, out, true);
        b->wait();

        const matrix<T> p = pr->read();

        double furthest = 0;

        for(unsigned int c = 0; c < n; c++) {
            double sum = 0;

            for(unsigned int r = 0; r < n; r++) sum += double(float(p(r,c)));

            furthest = std::max(furthest, std::fabs(sum - 1.0));
        }

        ok(std::string("  ") + b->name() + ": every masked column still sums to one",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-6), std::to_string(furthest));

        // Strictly below the diagonal, which is where a key later than the
        // query lives in this layout.  Exactly zero, not merely small:
        // exp(-inf - m) is 0 for finite m.
        bool clean = true;

        for(unsigned int c = 0; c < n; c++)
            for(unsigned int r = c + 1; r < n; r++)
                if(float(p(r,c)) != 0.0f) clean = false;

        ok(std::string("  ") + b->name() + ": with exactly zero weight on later keys",
           clean);

        got.push_back(out->read());
    }

    for(std::size_t i = 1; i < backends.size(); i++)
        ok(std::string("  ") + backends[i]->name() + " agrees on the output",
           worst(got[0], got[i]) < ((sizeof(T) == 2) ? 2e-2 : 1e-5),
           std::to_string(worst(got[0], got[i])));
}

/**
 * The property the mask exists for, and the one that catches it upside down.
 *
 * A shape check and a sums-to-one check both pass with the triangle inverted.
 * This does not: change a key and a value at the last position, and every
 * *earlier* output has to be untouched.
 */
template<typename T>
static void attention_looks_only_backwards(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nattention looks only backwards, " << name << ":\n";

    const unsigned int d = 4;
    const unsigned int n = 6;

    std::mt19937 gen(7);

    const matrix<T> q = random_matrix<T>(d, n, gen);
    const matrix<T> k = random_matrix<T>(d, n, gen);
    const matrix<T> v = random_matrix<T>(d, n, gen);

    matrix<T> k2 = k;
    matrix<T> v2 = v;

    for(unsigned int r = 0; r < d; r++) {
        k2(r, n - 1) = T(float(k2(r, n - 1)) + 3.0f);
        v2(r, n - 1) = T(float(v2(r, n - 1)) - 2.5f);
    }

    for(ai::backend<T>* b : backends) {
        const matrix<T> base = run_attention(*b, q, k,  v,  true);
        const matrix<T> pert = run_attention(*b, q, k2, v2, true);

        // Bit-identical, not merely close.  The masked score contributes
        // exp(-inf) = 0 to the sum and never wins the max, so the arithmetic
        // for an earlier column is the same arithmetic on the same values.
        bool same = true;

        for(unsigned int c = 0; c + 1 < n; c++)
            for(unsigned int r = 0; r < d; r++)
                if(float(base(r,c)) != float(pert(r,c))) same = false;

        ok(std::string("  ") + b->name() +
           ": changing the last key and value leaves every earlier output alone",
           same);

        // The control.  Without the mask the same change must reach backwards,
        // or the assertion above is passing for some reason of its own.
        const matrix<T> open_base = run_attention(*b, q, k,  v,  false);
        const matrix<T> open_pert = run_attention(*b, q, k2, v2, false);

        bool moved = false;

        for(unsigned int c = 0; c + 1 < n; c++)
            for(unsigned int r = 0; r < d; r++)
                if(float(open_base(r,c)) != float(open_pert(r,c))) moved = true;

        ok(std::string("  ") + b->name() + ": and without the mask it does not",
           moved);
    }
}

/**
 * Zero queries make every score zero, so softmax is uniform and the output is
 * a plain mean -- of the keys a query can see, which under the mask is a
 * running prefix mean.  An exact expected value that owes nothing to a second
 * implementation.
 */
template<typename T>
static void flat_scores_average_the_values(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nflat scores average the values, " << name << ":\n";

    const unsigned int d = 3;
    const unsigned int n = 4;

    std::mt19937 gen(19);

    const matrix<T> q(d, n);            // zeros
    const matrix<T> k = random_matrix<T>(d, n, gen);
    const matrix<T> v = random_matrix<T>(d, n, gen);

    for(ai::backend<T>* b : backends) {
        const matrix<T> got = run_attention(*b, q, k, v, true);

        double furthest = 0;

        for(unsigned int c = 0; c < n; c++) {
            for(unsigned int r = 0; r < d; r++) {
                double mean = 0;

                for(unsigned int j = 0; j <= c; j++) mean += double(float(v(r,j)));

                mean /= double(c + 1);

                furthest = std::max(furthest, std::fabs(mean - double(float(got(r,c)))));
            }
        }

        ok(std::string("  ") + b->name() +
           ": each output is the mean of the values up to it",
           furthest < ((sizeof(T) == 2) ? 2e-2 : 1e-5), std::to_string(furthest));
    }
}

/**
 * The 1/sqrt(d) scale, which nothing else here pins down.
 *
 * Every other attention assertion survives its removal: the prefix-mean test
 * uses zero queries, so the scores are zero at any scale, and the host/GPU
 * comparison drops it on both sides at once.  This is an exact expected value
 * that the scale changes.
 *
 * One query and two keys, chosen so the arithmetic is short.  k_0 is the zero
 * vector and k_1 is all ones against a query of all ones, so the dot products
 * are 0 and d.  Scaled by 1/sqrt(d) with d = 4 the scores are 0 and 2, and the
 * weight on the second key is e^2 / (1 + e^2).  Unscaled they would be 0 and 4,
 * giving 0.982 instead of 0.881.
 *
 * Not causal: with one query at position 0 the mask would hide key 1, which is
 * the whole experiment.
 */
template<typename T>
static void the_scale_is_applied(const char* name,
                                 std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe scale is applied, " << name << ":\n";

    const unsigned int d = 4;

    matrix<T> q(d, 1);
    matrix<T> k(d, 2);
    matrix<T> v(1, 2);

    for(unsigned int r = 0; r < d; r++) {
        q(r,0) = T(1.0f);
        k(r,0) = T(0.0f);
        k(r,1) = T(1.0f);
    }

    v(0,0) = T(0.0f);
    v(0,1) = T(1.0f);

    // exp(2) / (1 + exp(2)), which is the weight the scaled score puts on k_1,
    // and v picks it out because v_0 is 0 and v_1 is 1.
    const double want = std::exp(2.0) / (1.0 + std::exp(2.0));

    for(ai::backend<T>* b : backends) {
        const matrix<T> got = run_attention(*b, q, k, v, false);

        const double diff = std::fabs(double(float(got(0,0))) - want);

        ok(std::string("  ") + b->name() + ": the score is divided by sqrt(d)",
           diff < ((sizeof(T) == 2) ? 5e-3 : 1e-5),
           std::to_string(double(float(got(0,0)))) + " vs " + std::to_string(want));
    }
}

/** The inner product of two columns, in double. */
template<typename T>
static double dot(const matrix<T>& a, uint ca, const matrix<T>& b, uint cb) {
    double d = 0;

    for(uint r = 0; r < a.M; r++)
        d += double(float(a(r,ca))) * double(float(b(r,cb)));

    return d;
}

/**
 * RoPE is a rotation, so it preserves length and is the identity at zero.
 *
 * Both are exact statements about what the operation *is*, and neither needs a
 * second implementation to check.
 */
template<typename T>
static void rope_is_a_rotation(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\nrope is a rotation, " << name << ":\n";

    const uint d = 8;
    const uint n = 4;

    std::mt19937 gen(53);

    const matrix<T> x = random_matrix<T>(d, n, gen);

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr t = b->make(x);

        b->rope(t, 5);
        b->wait();

        const matrix<T> got = t->read();

        double furthest = 0;

        for(uint c = 0; c < n; c++)
            furthest = std::max(furthest,
                                std::fabs(std::sqrt(dot(got,c,got,c)) -
                                          std::sqrt(dot(x,c,x,c))));

        ok(std::string("  ") + b->name() + ": every column keeps its length",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-5), std::to_string(furthest));

        // Position 0 turns through zero radians, so it is exactly the input --
        // and base_pos 0 means column c is at position c, so only the first
        // column is untouched.
        typename ai::backend<T>::tensor_ptr z = b->make(x);

        b->rope(z, 0);
        b->wait();

        const matrix<T> zero = z->read();

        bool identical = true;

        for(uint r = 0; r < d; r++)
            if(float(zero(r,0)) != float(x(r,0))) identical = false;

        ok(std::string("  ") + b->name() + ": and position zero is untouched",
           identical);

        bool moved = false;

        for(uint r = 0; r < d; r++)
            if(float(zero(r,3)) != float(x(r,3))) moved = true;

        ok(std::string("  ") + b->name() + ": while a later position is not",
           moved);
    }
}

/**
 * The property RoPE exists for: the score depends only on the distance.
 *
 * <RoPE(q, m), RoPE(k, n)> is a function of n - m alone, so shifting both
 * positions by the same amount must leave every inner product where it was.
 * This is the one assertion that would fail for almost any other way of mixing
 * position into a vector, and it is why RoPE is used instead of adding a
 * positional vector to the input.
 */
template<typename T>
static void rope_makes_the_score_relative(const char* name,
                                          std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nrope makes the score relative, " << name << ":\n";

    const uint d = 8;
    const uint n = 3;

    std::mt19937 gen(59);

    const matrix<T> q = random_matrix<T>(d, n, gen);
    const matrix<T> k = random_matrix<T>(d, n, gen);

    for(ai::backend<T>* b : backends) {
        std::vector<double> base;
        double furthest = 0;

        // The same pair of columns, rotated from four different starting
        // positions.  Every relative offset is the same in each, so every dot
        // product between them should be too.
        for(unsigned int shift : { 0u, 1u, 7u, 40u }) {
            typename ai::backend<T>::tensor_ptr tq = b->make(q);
            typename ai::backend<T>::tensor_ptr tk = b->make(k);

            b->rope(tq, shift);
            b->rope(tk, shift);
            b->wait();

            const matrix<T> rq = tq->read();
            const matrix<T> rk = tk->read();

            std::vector<double> now;

            for(uint i = 0; i < n; i++)
                for(uint j = 0; j < n; j++)
                    now.push_back(dot(rq, i, rk, j));

            if(shift == 0) {
                base = now;
                continue;
            }

            for(std::size_t at = 0; at < now.size(); at++)
                furthest = std::max(furthest, std::fabs(base[at] - now[at]));
        }

        ok(std::string("  ") + b->name() +
           ": shifting both positions leaves every score alone",
           furthest < ((sizeof(T) == 2) ? 5e-2 : 1e-4), std::to_string(furthest));
    }
}

template<typename T>
static void the_two_rope_layouts_differ(const char* name,
                                        std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe two rope layouts differ, " << name << ":\n";

    std::mt19937 gen(61);

    const matrix<T> x = random_matrix<T>(8, 3, gen);

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr a = b->make(x);
        typename ai::backend<T>::tensor_ptr c = b->make(x);

        b->rope(a, 2, 10000.0f, ai::rope_layout::interleaved);
        b->rope(c, 2, 10000.0f, ai::rope_layout::split);
        b->wait();

        const matrix<T> ia = a->read();
        const matrix<T> sp = c->read();

        ok(std::string("  ") + b->name() + ": interleaved is not split",
           worst(ia, sp) > 1e-3, std::to_string(worst(ia, sp)));

        // And both are rotations, which is what makes them indistinguishable
        // by any property test.
        double la = 0, ls = 0;

        for(uint r = 0; r < 8; r++) {
            la += double(float(ia(r,1))) * double(float(ia(r,1)));
            ls += double(float(sp(r,1))) * double(float(sp(r,1)));
        }

        ok(std::string("  ") + b->name() + ": and both preserve the length",
           std::fabs(std::sqrt(la) - std::sqrt(ls)) < ((sizeof(T) == 2) ? 5e-3 : 1e-5),
           std::to_string(std::fabs(std::sqrt(la) - std::sqrt(ls))));

        typename ai::backend<T>::tensor_ptr odd = b->make(7, 2);

        bool threw = false;
        try { b->rope(odd); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok(std::string("  ") + b->name() + ": an odd number of rows is refused",
           threw);
    }
}

/** The embedding lookup: pick columns out of a table by index. */
/**
 * add_columns broadcasts down the columns rather than matching shapes.
 *
 * A bias belongs to a row of the projection and is the same at every
 * position, so a wrong implementation has two obvious shapes: adding it once
 * (to the first column only) or transposing it (bias[c] instead of bias[r]).
 * The bias values and the matrix values are chosen so that both mistakes give
 * a different answer from the right one rather than colliding with it.
 */
/**
 * tanh and gelu stay finite where the argument is large.
 *
 * MSL's tanh looks to be (exp(2x)-1)/(exp(2x)+1): exp(2x) overflows to
 * infinity past about x=44, and inf/inf is a NaN.  Only for *positive* x --
 * a negative argument drives exp(2x) to zero and comes out at -1 correctly --
 * and that asymmetry is what identified it.
 *
 * It cost a long hunt.  Gemma 2's GeGLU feeds tanh arguments in the hundreds,
 * so every logit came out NaN on the GPU and finite on the CPU, and the
 * obvious reading -- that fp16 could not hold Gemma's activations -- is
 * wrong: metal::backend<float> failed identically.  The comparison against
 * the host is what settled it, which is why this test is a comparison and not
 * a range check.
 */
template<typename T>
static void tanh_survives_a_large_argument(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\ntanh and gelu at a large argument, " << name << ":\n";

    // Past the overflow and well inside what a half holds, so this is about
    // the function and not about the storage.
    const float xs[] = { -1024, -128, -45, -20, -1, 0, 1, 20, 45, 128, 1024 };
    const uint n = sizeof(xs) / sizeof(xs[0]);

    matrix<T> x(n, 1);

    for(uint i = 0; i < n; i++) x(i,0) = T(xs[i]);

    const ai::activation kinds[] = { ai::activation::tanh, ai::activation::gelu };
    const char* named[] = { "tanh", "gelu" };

    for(int k = 0; k < 2; k++) {
        for(ai::backend<T>* b : backends) {
            typename ai::backend<T>::tensor_ptr in = b->make(x);
            typename ai::backend<T>::tensor_ptr out = b->make(n, 1);

            b->activate(kinds[k], in, out);
            b->wait();

            const matrix<T> got = out->read();

            bool finite = true;

            for(uint i = 0; i < n; i++)
                if(std::isnan(float(got(i,0))) || std::isinf(float(got(i,0))))
                    finite = false;

            ok(std::string("  ") + named[k] + " is finite everywhere", finite);

            // And right, not merely finite: tanh saturates to +/-1 and gelu
            // to x and 0.  A clamp that was too tight would pass the finite
            // check and fail these.
            if(k == 0)
                ok("    saturating to +/-1 at the ends",
                   std::fabs(float(got(0,0)) + 1.0f) < 1e-3f &&
                   std::fabs(float(got(n-1,0)) - 1.0f) < 1e-3f,
                   std::to_string(float(got(n-1,0))));
            else
                ok("    approaching x above and 0 below",
                   std::fabs(float(got(n-1,0)) - 1024.0f) < 1.0f &&
                   std::fabs(float(got(0,0))) < 1e-3f,
                   std::to_string(float(got(n-1,0))));
        }
    }
}

template<typename T>
static void a_bias_reaches_every_column(const char* name,
                                        std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nadd_columns, " << name << ":\n";

    const uint rows = 4;
    const uint cols = 3;

    matrix<T> y(rows, cols);
    matrix<T> bias(rows, 1);

    for(uint r = 0; r < rows; r++) {
        bias(r,0) = T(float(r) + 1.0f);              // 1, 2, 3, 4

        for(uint c = 0; c < cols; c++)
            y(r,c) = T(float(r) * 10.0f + float(c)); // all distinct
    }

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr ty = b->make(y);
        typename ai::backend<T>::tensor_ptr tb = b->make(bias);

        b->add_columns(tb, ty);
        b->wait();

        const matrix<T> got = ty->read();

        bool right = true;

        for(uint r = 0; r < rows; r++)
            for(uint c = 0; c < cols; c++)
                if(std::abs(float(got(r,c)) -
                            (float(y(r,c)) + float(bias(r,0)))) > 1e-3f)
                    right = false;

        ok("  every column got the bias for its row", right);

        // Not the first column only: rows differ by their bias, so the last
        // column has to have moved as much as the first.
        ok("  including the last one",
           std::abs(float(got(rows - 1, cols - 1)) -
                    (float(y(rows - 1, cols - 1)) + float(bias(rows - 1, 0))))
           < 1e-3f,
           std::to_string(float(got(rows - 1, cols - 1))));
    }

    // A bias that is not one column of rows entries is a shape error, not
    // something to broadcast some other way.
    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr ty = b->make(y);
        typename ai::backend<T>::tensor_ptr wrong = b->make(cols, 1);

        bool threw = false;

        try { b->add_columns(wrong, ty); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok("  and the wrong shape is refused", threw);
    }
}

template<typename T>
static void the_gather(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\ngather, " << name << ":\n";

    const uint d = 5;
    const uint vocab = 7;

    matrix<T> table(d, vocab);

    // Distinct per column, so a gather that took the wrong one is visible.
    for(uint c = 0; c < vocab; c++)
        for(uint r = 0; r < d; r++)
            table(r,c) = T(float(c) * 10.0f + float(r));

    // Out of order and with a repeat, because a token can occur twice and
    // nothing says the ids ascend.
    const std::vector<int> ids{ 3, 0, 6, 3 };

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr t = b->make(table);
        typename ai::backend<T>::tensor_ptr out = b->make(d, uint(ids.size()));

        b->gather(t, ids, out);
        b->wait();

        const matrix<T> got = out->read();

        double furthest = 0;

        for(std::size_t i = 0; i < ids.size(); i++)
            for(uint r = 0; r < d; r++)
                furthest = std::max(furthest,
                                    std::fabs(double(float(got(r, uint(i)))) -
                                              double(float(table(r, uint(ids[i]))))));

        ok(std::string("  ") + b->name() + ": every column is the one asked for",
           furthest == 0.0, std::to_string(furthest));

        // An id off the end reads whatever is next in the buffer if nothing
        // checks it, which is a wrong token rather than a crash -- so it is
        // checked, and on the GPU it has to be checked before the kernel runs.
        bool threw = false;

        try { b->gather(t, std::vector<int>{ 0, 7 }, out); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok(std::string("  ") + b->name() + ": an id past the end is refused", threw);

        threw = false;

        try { b->gather(t, std::vector<int>{ 0, -1 }, out); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok(std::string("  ") + b->name() + ": and so is a negative one", threw);
    }
}

/**
 * The same gather, from a table that was never dequantised.
 *
 * The reference is the *plain* gather over the unpacked table, so this asks
 * exactly the question #300 rests on: does reading a column out of the file's
 * encoding give what dequantising the whole table and then reading it gives.
 *
 * All three formats, because the device path gathers blocks and then unpacks
 * them with the format's own kernel -- one shared copy and three unpacks, so
 * a format could be wrong on its own.
 *
 * The ids repeat and descend on purpose: a token occurs twice in most
 * sentences, and nothing says they ascend.
 */
template<typename T>
static void the_quantised_gather(const char* name,
                                 std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nquantised gather, " << name << ":\n";

    const ai::quant formats[] = { ai::quant::q8_0, ai::quant::q4_K,
                                  ai::quant::q6_K };

    for(ai::quant fmt : formats) {
        // A multiple of the block size in rows, and a few columns to pick
        // from.  512 covers both 32 and 256.
        const uint d = 512;
        const uint vocab = 9;

        std::mt19937 gen(8081);

        const std::size_t vals = ai::quant_values(fmt);
        const std::size_t size = ai::quant_bytes(fmt);
        const std::size_t nb = (std::size_t(d) * vocab) / vals;

        std::vector<char> raw(nb * size);

        for(char& c : raw) c = char(gen() & 0xFF);

        for(std::size_t b = 0; b < nb; b++) {
            char* p = raw.data() + b * size;

            const _Float16 dd = _Float16(0.002 + (gen() % 100) / 50000.0);

            if(fmt == ai::quant::q4_K) {
                const _Float16 dm = _Float16(0.001 + (gen() % 50) / 50000.0);

                std::memcpy(p, &dd, sizeof(dd));
                std::memcpy(p + 2, &dm, sizeof(dm));
            }
            else if(fmt == ai::quant::q6_K)
                std::memcpy(p + 208, &dd, sizeof(dd));
            else
                std::memcpy(p, &dd, sizeof(dd));
        }

        const std::vector<int> ids{ 3, 0, 8, 3 };

        for(ai::backend<T>* b : backends) {
            typename ai::backend<T>::quantised_ptr q =
                b->make_quantised(fmt, d, vocab, raw.data(), raw.size());

            typename ai::backend<T>::tensor_ptr got =
                b->make(d, uint(ids.size()));

            b->gather(q, ids, got);

            // The reference: unpack the whole table, then gather plainly.
            matrix<T> table(d, vocab);

            {
                std::vector<float> block(vals);

                for(std::size_t bl = 0; bl < nb; bl++) {
                    ai::dequantise_block(fmt, raw.data() + bl * size,
                                         block.data());

                    for(std::size_t i = 0; i < vals; i++) {
                        const std::size_t at = bl * vals + i;

                        table(uint(at % d), uint(at / d)) = T(block[i]);
                    }
                }
            }

            typename ai::backend<T>::tensor_ptr t = b->make(table);
            typename ai::backend<T>::tensor_ptr want =
                b->make(d, uint(ids.size()));

            b->gather(t, ids, want);
            b->wait();

            ok(std::string("  ") + b->name() + ": " + ai::quant_name(fmt) +
               " columns match dequantising the whole table first",
               worst(got->read(), want->read()) == 0.0,
               std::to_string(worst(got->read(), want->read())));

            // The bounds check has to happen before the kernel runs, same as
            // the plain gather -- a bad id reads another column silently.
            bool threw = false;

            try { b->gather(q, std::vector<int>{ 0, 9 }, got); b->wait(); }
            catch(std::exception&) { threw = true; }

            ok(std::string("  ") + b->name() + ": " + ai::quant_name(fmt) +
               " an id past the end is refused", threw);

            threw = false;

            try { b->gather(q, std::vector<int>{ 0, -1 }, got); b->wait(); }
            catch(std::exception&) { threw = true; }

            ok(std::string("  ") + b->name() + ": " + ai::quant_name(fmt) +
               " and so is a negative one", threw);
        }
    }
}

/** The write half of gather: columns placed where they are asked for. */
template<typename T>
static void the_column_copy(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\ncopy_columns, " << name << ":\n";

    const uint d = 4;

    matrix<T> src(d, 2);

    for(uint c = 0; c < 2; c++)
        for(uint r = 0; r < d; r++)
            src(r,c) = T(float(c) * 10.0f + float(r) + 1.0f);

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr s = b->make(src);
        typename ai::backend<T>::tensor_ptr dst = b->make(d, 6);

        b->copy_columns(s, dst, 3);
        b->wait();

        const matrix<T> got = dst->read();

        bool placed = true;

        for(uint c = 0; c < 2; c++)
            for(uint r = 0; r < d; r++)
                if(float(got(r, 3 + c)) != float(src(r,c))) placed = false;

        ok(std::string("  ") + b->name() + ": the columns land where asked",
           placed);

        // Everything else untouched, which is what makes this an append rather
        // than a write.
        bool rest_zero = true;

        for(uint c = 0; c < 6; c++) {
            if(c >= 3 && c < 5) continue;

            for(uint r = 0; r < d; r++)
                if(float(got(r,c)) != 0.0f) rest_zero = false;
        }

        ok(std::string("  ") + b->name() + ": and nothing else moves", rest_zero);

        bool threw = false;

        try { b->copy_columns(s, dst, 5); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok(std::string("  ") + b->name() + ": columns that would not fit are refused",
           threw);
    }
}

/**
 * The offset mask, which has to do two jobs with one number.
 *
 * With a key-value cache the queries are the tail of the sequence, so query
 * column c sits at absolute position `offset + c` and the causal test becomes
 * `row > col + offset`. The second job is free: a cache is allocated for the
 * whole context and filled as it goes, so rows past what has been written hold
 * zeros -- and the same test masks them, because a row at or beyond the
 * cache's length always exceeds `offset + col`.
 *
 * That is the property the whole design rests on, so it is asserted directly
 * rather than inferred from attention working.
 */
/** Which rows of a one-column mask survived, for a failure to read. */
template<typename T>
static std::string kept(const matrix<T>& m) {
    std::string out;

    for(uint r = 0; r < m.M; r++)
        if(std::isfinite(float(m(r,0))))
            out += (out.empty() ? "" : ",") + std::to_string(r);

    return out.empty() ? "(none)" : out;
}

/**
 * The sliding window, which is the other bound on the mask (#181).
 *
 * Gemma 2 alternates local and global attention by layer:
 * `gemma2.attention.sliding_window` is 4096 against a context of 8192, so half
 * its layers may see only the last 4096 keys. Everything else -- and a file
 * that mentions no window -- wants no window at all, which is why zero means
 * "unbounded" rather than "a window of zero".
 *
 * The case asserted is the one from the issue, because it is small enough to
 * check by hand: with `window = 4`, the query at position 10 attends to keys
 * 7, 8, 9 and 10, and not to 6. Written as the full mask rather than those
 * five entries so that the causal bound is asserted at the same time -- a
 * window that also dropped the upper bound would pass a test that only looked
 * below the diagonal.
 */
template<typename T>
static void the_window_mask(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\nthe window mask, " << name << ":\n";

    // Sixteen keys, one query at absolute position 10, reached as a cache of
    // ten keys with one new token -- the shape a decode step actually has.
    const uint keys = 16;
    const uint queries = 1;
    const uint offset = 10;
    const uint window = 4;

    for(ai::backend<T>* b : backends) {
        matrix<T> ones(keys, queries);

        for(uint r = 0; r < keys; r++) ones(r,0) = T(1.0f);

        typename ai::backend<T>::tensor_ptr t = b->make(ones);

        b->causal_mask(t, offset, queries, window);
        b->wait();

        const matrix<T> got = t->read();

        // Keys 7..10 survive, 0..6 and 11..15 do not.
        bool right = true;

        for(uint r = 0; r < keys; r++) {
            const bool masked = !std::isfinite(float(got(r,0)));
            const bool want   = r > offset || r + window <= offset;

            if(masked != want) right = false;
        }

        ok(std::string("  ") + b->name() +
           ": query 10 with window 4 sees keys 7 to 10", right, "kept " + kept(got));

        // And the window is off by default, so every other architecture is
        // unaffected by this parameter existing.
        typename ai::backend<T>::tensor_ptr u = b->make(ones);

        b->causal_mask(u, offset, queries);
        b->wait();

        const matrix<T> none = u->read();

        bool unbounded = true;

        for(uint r = 0; r <= offset; r++)
            if(!std::isfinite(float(none(r,0)))) unbounded = false;

        ok(std::string("  ") + b->name() +
           ": and no window means every earlier key, not none", unbounded,
           "kept " + kept(none));

        // A window can never empty a column, which is what would turn softmax
        // into nan: the query's own key is at distance zero.
        typename ai::backend<T>::tensor_ptr v = b->make(ones);

        b->causal_mask(v, offset, queries, 1);
        b->wait();

        const matrix<T> tight = v->read();

        ok(std::string("  ") + b->name() +
           ": a window of one keeps the query's own key", 
           std::isfinite(float(tight(offset,0))), "kept " + kept(tight));
    }
}

template<typename T>
static void the_offset_mask(const char* name, std::vector<ai::backend<T>*>& backends) {
    std::cout << "\nthe offset mask, " << name << ":\n";

    // Eight rows of keys, three columns of queries: a cache of six valid keys
    // with three new tokens just written, in a buffer sized for eight.
    const uint keys = 8;
    const uint queries = 3;
    const uint valid = 6;
    const uint offset = valid - queries;

    for(ai::backend<T>* b : backends) {
        matrix<T> ones(keys, queries);

        for(uint r = 0; r < keys; r++)
            for(uint c = 0; c < queries; c++)
                ones(r,c) = T(1.0f);

        typename ai::backend<T>::tensor_ptr t = b->make(ones);

        b->causal_mask(t, offset);
        b->wait();

        const matrix<T> got = t->read();

        bool right = true;

        for(uint c = 0; c < queries; c++)
            for(uint r = 0; r < keys; r++) {
                const bool masked = !std::isfinite(float(got(r,c)));

                if(masked != (r > c + offset)) right = false;
            }

        ok(std::string("  ") + b->name() + ": masks exactly row > col + offset",
           right);

        // The second job, stated on its own: nothing beyond the cache's length
        // survives in any column.
        bool beyond_gone = true;

        for(uint c = 0; c < queries; c++)
            for(uint r = valid; r < keys; r++)
                if(std::isfinite(float(got(r,c)))) beyond_gone = false;

        ok(std::string("  ") + b->name() +
           ": so the rows past the cache are masked in every column", beyond_gone);

        // And the diagonal survives, or a column would be entirely -inf and
        // softmax would give nan.
        bool diagonal = true;

        for(uint c = 0; c < queries; c++)
            if(!std::isfinite(float(got(c + offset, c)))) diagonal = false;

        ok(std::string("  ") + b->name() + ": while each query still sees itself",
           diagonal);
    }
}

/**
 * A beta of zero does not read the output, which is not the same as
 * multiplying it by zero.
 *
 * BLAS specifies it that way so that whatever is already in C -- uninitialised
 * memory, or -infinity left by a previous caller -- cannot affect the result.
 * `0 * -inf` is nan, and a host implementation that wrote the formula out
 * literally produced one.
 *
 * Found through a key-value cache reusing one score matrix across steps: the
 * mask writes -infinity into the rows past the cache, the next step recomputes
 * with beta zero, and every logit came back nan. MPS follows the convention,
 * so the GPU was right and the host was not -- which is exactly the sort of
 * difference a two-backend comparison exists to find, and did not, because
 * nothing had ever left -infinity in an output before.
 */
template<typename T>
static void beta_zero_does_not_read_the_output(const char* name,
                                               std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nbeta zero does not read the output, " << name << ":\n";

    std::mt19937 gen(83);

    const matrix<T> a = random_matrix<T>(4, 3, gen);
    const matrix<T> b_ = random_matrix<T>(3, 5, gen);

    // What the answer is when the output starts clean.
    matrix<T> poisoned(4, 5);

    for(uint r = 0; r < 4; r++)
        for(uint c = 0; c < 5; c++)
            poisoned(r,c) = T(-std::numeric_limits<float>::infinity());

    for(ai::backend<T>* bk : backends) {
        typename ai::backend<T>::tensor_ptr ta = bk->make(a);
        typename ai::backend<T>::tensor_ptr tb = bk->make(b_);

        typename ai::backend<T>::tensor_ptr clean = bk->make(4, 5);
        typename ai::backend<T>::tensor_ptr dirty = bk->make(poisoned);

        bk->multiply(ta, tb, clean, T(1), T(0));
        bk->multiply(ta, tb, dirty, T(1), T(0));
        bk->wait();

        const matrix<T> c1 = clean->read();
        const matrix<T> c2 = dirty->read();

        bool finite = true;

        for(uint r = 0; r < 4; r++)
            for(uint c = 0; c < 5; c++)
                if(!std::isfinite(float(c2(r,c)))) finite = false;

        ok(std::string("  ") + bk->name() + ": no infinity survives into the result",
           finite);

        ok(std::string("  ") + bk->name() + ": which is what it would have been anyway",
           worst(c1, c2) == 0.0, std::to_string(worst(c1, c2)));

        // And the transposing forms, which go through the same blend.
        typename ai::backend<T>::tensor_ptr tn = bk->make(3, 4);
        typename ai::backend<T>::tensor_ptr d2 = bk->make(poisoned);

        tn->write(random_matrix<T>(3, 4, gen));

        bk->multiply_tn(tn, tb, d2, T(1), T(0));
        bk->wait();

        bool finite_tn = true;

        const matrix<T> got = d2->read();

        for(uint r = 0; r < 4; r++)
            for(uint c = 0; c < 5; c++)
                if(!std::isfinite(float(got(r,c)))) finite_tn = false;

        ok(std::string("  ") + bk->name() + ": and the transposing form agrees",
           finite_tn);
    }
}

/**
 * Encode a matrix the way a GGUF file would: blocks of 32 down the columns.
 *
 * Rows must be a multiple of 32 so a block never straddles two columns, which
 * is true of every weight in a real file and is checked when one is made.
 */
template<typename T>
static std::vector<char> as_q8_0(const matrix<T>& m) {
    const std::size_t n = std::size_t(m.M) * m.N;

    std::vector<char> out((n / 32) * 34);

    for(std::size_t b = 0; b < n / 32; b++) {
        float amax = 0;

        for(std::size_t i = 0; i < 32; i++) {
            const std::size_t at = b * 32 + i;

            amax = std::max(amax, std::fabs(float(m(uint(at % m.M), uint(at / m.M)))));
        }

        const float scale = amax / 127.0f;
        const _Float16 d = _Float16(scale);

        char* p = out.data() + b * 34;

        std::memcpy(p, &d, sizeof(d));

        for(std::size_t i = 0; i < 32; i++) {
            const std::size_t at = b * 32 + i;
            const float v = float(m(uint(at % m.M), uint(at / m.M)));
            const int q = scale > 0 ? int(std::lround(double(v / scale))) : 0;

            p[2 + i] = char(q < -127 ? -127 : (q > 127 ? 127 : q));
        }
    }

    return out;
}

/** And decode it again, which is what a weight kept quantised has to match. */
template<typename T>
static matrix<T> from_q8_0(const std::vector<char>& raw, uint rows, uint cols) {
    matrix<T> m(rows, cols);

    for(std::size_t b = 0; b < raw.size() / 34; b++) {
        const char* p = raw.data() + b * 34;

        _Float16 d;

        std::memcpy(&d, p, sizeof(d));

        for(std::size_t i = 0; i < 32; i++) {
            const std::size_t at = b * 32 + i;

            m(uint(at % rows), uint(at / rows)) =
                T(float(d) * float(reinterpret_cast<const signed char*>(p + 2)[i]));
        }
    }

    return m;
}

/**
 * The quantised multiply is right at a tile boundary and either side of one.
 *
 * The kernel carries Q8_TILE columns per thread (8), so the interesting
 * counts are the ones that do not divide by it: a partial tile takes a
 * different path through the tail, and 1 is the decode case where the tile
 * loop runs once.  #158 tiled this and the shapes below are what a tiling bug
 * would show up in.
 *
 * **And either side of a second threshold now.**  Above `q8_dequant_above()`
 * -- 32 -- the Metal backend stops using that kernel at all: it unpacks the
 * weight and hands the multiply to MPS, which is eight times faster at a
 * prefill batch (#286).  Every count here used to be below 32, so the path
 * that now carries every prefill was covered by nothing.
 */
static const unsigned int Q8_COLUMN_COUNTS[] = {
    1, 5, 7, 8, 9, 16, 17,          // the tile boundary, and the gemv path
    31, 32, 33, 64, 129             // the dequantise-and-GEMM path
};

/**
 * Output widths that land either side of the SIMD-reduction threshold.
 *
 * The q8 multiply has **two** kernels now, chosen by how many units a
 * dispatch produces -- a unit being one output row for one tile of columns.
 * Below the threshold a SIMD group shares a row and folds with `simd_sum`;
 * above it, one thread owns a row outright.
 *
 * 8 rows is far below and 16384 is at the line, so between them these two
 * cover both kernels.  The previous version of this test used 8 alone, which
 * meant the path every prefill takes was never run here.
 */
static const unsigned int Q8_ROW_COUNTS[] = { 8, 16384 };

/**
 * A weight kept quantised multiplies like the same weight dequantised.
 *
 * That is the whole contract: the kernel dequantises as it reads, so what
 * comes out has to be what would have come out if the dequantising had
 * happened first. Not approximately -- the same numbers, to whatever the
 * element type can hold.
 *
 * It is checked against a *dequantised* reference rather than against the
 * original matrix, deliberately. Quantising loses precision and there is no
 * point measuring that here; what is being tested is that the two orders of
 * doing the same arithmetic agree.
 */
/**
 * A K-quantised weight multiplies the same way the host says it does.
 *
 * **No quantiser is needed and none exists here.** Any 144 bytes are a valid
 * q4_K block and any 210 are a valid q6_K one, so the weight is random bytes
 * with only the f16 scales fixed up -- left random those would occasionally be
 * inf or NaN, and an assertion about NaN is not an assertion.
 *
 * The reference is `ai::dequantise_block` and the host backend, which is the
 * same C++ the Metal kernels were transliterated from. That is exactly what
 * wants testing: the two K-quant formats each have a device kernel now (#196)
 * and a transliteration is the kind of thing that is wrong in one nibble.
 *
 * Both column counts matter and the list straddles the threshold: below it
 * the multiply goes through `k_q4k_gemv`/`k_q6k_gemv`, above it through
 * `k_q4k_dequant`/`k_q6k_dequant` and MPS. They are separate ports of the
 * same arithmetic and either can be wrong alone -- verified by breaking each
 * and watching only its own column counts fail.
 *
 * **The float instantiation is the load-bearing one.** Dropping q4_K's affine
 * min term -- a real bug, and the one this format invites -- moves the worst
 * case to 0.036, which fp16's 5e-2 tolerance does not catch at every shape.
 * float's 1e-3 catches it everywhere. A K-quant kernel that passed only at
 * fp16 would not have been tested.
 */
/**
 * A prefill multiply gives the same answer however many blocks it is cut into.
 *
 * Above the column threshold a quantised weight is unpacked a block of output
 * rows at a time and each block multiplied into its own rows of the result
 * (#292). The cut is supposed to be invisible, and this is the assertion that
 * it is: the same multiply at a budget that makes one block, and at budgets
 * that make several, against the same reference.
 *
 * **The default budget makes every testable shape a single block.** 64 MB
 * against a 64-row weight is a width of half a million, so the loop this
 * exercises would otherwise never run in `make check` -- which is exactly how
 * the path #286 added went untested. Hence the knob.
 *
 * The last block is deliberately partial: 1000 columns at a width of 128 is
 * seven whole blocks and one of 104, and an off-by-one in the tail would
 * survive a count that divided evenly.
 *
 * **The host assertions here cannot fail, and are not evidence.** `backends`
 * carries host as well, and the host multiply does not read the budget --
 * blocking is a Metal implementation detail -- so its three comparisons are of
 * a result against itself. They are kept because every test in this file loops
 * over the backends the same way, and a vacuous pass is not a false one; but a
 * reader should not take them for coverage of host blocking, because there is
 * no host blocking. The same reasoning is why #318 deleted this test's
 * `#else`-branch call outright rather than guarding it.
 */
// **The guard has to be here, not only on the call sites.**
//
// This sets jlib::metal::dequant_budget(), which is the thing it is about, so
// it has no meaning without Metal.
//
// It is tempting to think a template body is only checked where it is
// instantiated, and to guard the calls instead. That is true of *dependent*
// names, and `jlib::metal::dequant_budget()` is not one -- it does not mention
// T, so two-phase lookup resolves it when the template is defined. On a
// machine without Metal the name is simply not there, and the definition fails
// whether or not anything ever calls it.
//
// Measured, not reasoned: guarding only the call sites left the build failing
// at 1415, 1419 and 1433 with `'jlib::metal' has not been declared`, which is
// where these lines are.
//
// Guarding it here also puts the error at the point of the mistake rather than
// at some call site far away, which is how #309 reached master -- every line
// of it compiles on a Mac.
#ifdef HAVE_METAL
template<typename T>
static void a_blocked_multiply_is_one_multiply(const char* name,
                                               std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\na blocked prefill multiply, " << name << ":\n";

    const uint K = 256;
    const uint N = 1000;              // not a multiple of any width below
    const uint ncols = 32;            // above the unpack threshold

    std::mt19937 gen(5150);

    const matrix<T> w = random_matrix<T>(K, N, gen);
    const std::vector<char> raw = as_q8_0(w);
    const matrix<T> unpacked = from_q8_0<T>(raw, K, N);
    const matrix<T> x = random_matrix<T>(K, ncols, gen);

    const unsigned long was = jlib::metal::dequant_budget();

    for(ai::backend<T>* b : backends) {
        // The reference: one block, which is what the default budget gives.
        jlib::metal::dequant_budget(was);

        typename ai::backend<T>::tensor_ptr tx = b->make(x);
        typename ai::backend<T>::tensor_ptr td = b->make(unpacked);
        typename ai::backend<T>::tensor_ptr want = b->make(N, ncols);

        b->multiply_tn(td, tx, want);
        b->wait();

        const matrix<T> reference = want->read();

        // K * sizeof(T) is 512 bytes a column, so these are widths of 128,
        // 256 and 512 -- eight blocks, four, and two.
        for(unsigned long budget : { 64ul * 1024, 128ul * 1024, 256ul * 1024 }) {
            jlib::metal::dequant_budget(budget);

            typename ai::backend<T>::quantised_ptr q =
                b->make_quantised(ai::quant::q8_0, K, N, raw.data(), raw.size());

            typename ai::backend<T>::tensor_ptr got = b->make(N, ncols);

            b->multiply_tn(q, tx, got);
            b->wait();

            ok(std::string("  ") + b->name() + ": a " +
               std::to_string(budget / 1024) +
               " KB budget gives the same answer as one block",
               worst(got->read(), reference) < ((sizeof(T) == 2) ? 5e-2 : 1e-3),
               std::to_string(worst(got->read(), reference)));
        }
    }

    jlib::metal::dequant_budget(was);
}
#endif

template<typename T>
static void a_kquant_weight_multiplies(const char* name,
                                       std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\na K-quantised weight multiplies, " << name << ":\n";

    // A multiple of 256, which is what a super-block covers.
    const uint K = 512;

    const ai::quant formats[] = { ai::quant::q4_K, ai::quant::q6_K };

    for(ai::quant fmt : formats) {
        for(uint N : { 8u, 64u }) {
            std::mt19937 gen(4241 + N);

            const std::size_t vals = ai::quant_values(fmt);
            const std::size_t size = ai::quant_bytes(fmt);
            const std::size_t nb = (std::size_t(K) * N) / vals;

            std::vector<char> raw(nb * size);

            for(char& c : raw) c = char(gen() & 0xFF);

            // The scales, so nothing in here is inf or NaN.  q4_K carries two
            // at the front -- the scale of the scales and the scale of the
            // mins -- and q6_K one at byte 208.
            for(std::size_t b = 0; b < nb; b++) {
                char* p = raw.data() + b * size;

                // Small, so a 512-term dot product stays inside fp16's
                // 65504.  A q6_K value is d * sc * q with sc up to 127 and q
                // up to 32, so a scale of 0.1 would reach 400 a value and
                // overflow the reference to infinity -- which compares equal
                // to nothing and would read as a kernel bug.
                const _Float16 d = _Float16(0.0002 + (gen() % 100) / 500000.0);

                if(fmt == ai::quant::q4_K) {
                    const _Float16 dm = _Float16(0.0001 + (gen() % 50) / 500000.0);

                    std::memcpy(p, &d, sizeof(d));
                    std::memcpy(p + 2, &dm, sizeof(dm));
                }
                else
                    std::memcpy(p + 208, &d, sizeof(d));
            }

            // The reference matrix, straight from the shared unpacking.
            matrix<T> want(K, N);

            {
                std::vector<float> block(vals);

                for(std::size_t b = 0; b < nb; b++) {
                    ai::dequantise_block(fmt, raw.data() + b * size,
                                         block.data());

                    for(std::size_t i = 0; i < vals; i++) {
                        const std::size_t at = b * vals + i;

                        want(uint(at % K), uint(at / K)) = T(block[i]);
                    }
                }
            }

            for(uint ncols : { 1u, 8u, 64u }) {
                const matrix<T> x = random_matrix<T>(K, ncols, gen);

                for(ai::backend<T>* b : backends) {
                    typename ai::backend<T>::quantised_ptr q =
                        b->make_quantised(fmt, K, N, raw.data(), raw.size());

                    ok(std::string("  ") + b->name() + ": " +
                       ai::quant_name(fmt) + " knows its own shape and format",
                       q->rows() == K && q->cols() == N &&
                       q->format() == fmt);

                    typename ai::backend<T>::tensor_ptr tx = b->make(x);
                    typename ai::backend<T>::tensor_ptr got = b->make(N, ncols);

                    b->multiply_tn(q, tx, got);

                    typename ai::backend<T>::tensor_ptr td = b->make(want);
                    typename ai::backend<T>::tensor_ptr ref = b->make(N, ncols);

                    b->multiply_tn(td, tx, ref);
                    b->wait();

                    const matrix<T> gm = got->read(), rm = ref->read();

                    // **Relative, where the q8_0 test above is absolute.**
                    // The kernel unpacks to float and accumulates in float;
                    // the reference rounds every weight to T first and then
                    // multiplies. At fp16 those genuinely differ, and over a
                    // 512-term dot product the difference scales with the
                    // result rather than sitting at some fixed size -- so an
                    // absolute bound would be measuring the magnitude of the
                    // test data and not the correctness of the kernel.
                    double mag = 0;

                    for(uint r = 0; r < rm.M; r++)
                        for(uint c = 0; c < rm.N; c++)
                            mag = std::max(mag,
                                           std::fabs(double(float(rm(r, c)))));

                    const double d = worst(gm, rm) / std::max(1.0, mag);

                    ok(std::string("  ") + b->name() + ": " +
                       ai::quant_name(fmt) + " " + std::to_string(N) +
                       " rows x " + std::to_string(ncols) +
                       " column(s) match unpacking first",
                       d < ((sizeof(T) == 2) ? 5e-2 : 1e-3), std::to_string(d));
                }
            }

            // Bytes that do not match the shape are refused rather than read
            // past -- the block size differs per format and this is where a
            // wrong one would show up.
            for(ai::backend<T>* b : backends) {
                bool threw = false;

                try { b->make_quantised(fmt, K, N, raw.data(), raw.size() - 1); }
                catch(std::exception&) { threw = true; }

                ok(std::string("  ") + b->name() + ": " + ai::quant_name(fmt) +
                   " bytes that do not match the shape are refused", threw);
            }
        }
    }
}

template<typename T>
static void a_quantised_weight_multiplies(const char* name,
                                          std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\na quantised weight multiplies, " << name << ":\n";

    const uint K = 64;

    for(uint N : Q8_ROW_COUNTS) {

        std::mt19937 gen(97);

        const matrix<T> w = random_matrix<T>(K, N, gen);

        const std::vector<char> raw = as_q8_0(w);
        const matrix<T> dequantised = from_q8_0<T>(raw, K, N);

        for(uint ncols : Q8_COLUMN_COUNTS) {
            const matrix<T> x = random_matrix<T>(K, ncols, gen);

            for(ai::backend<T>* b : backends) {
                typename ai::backend<T>::quantised_ptr q =
                    b->make_quantised(ai::quant::q8_0, K, N, raw.data(), raw.size());

                    ok(std::string("  ") + b->name() + ": it knows its own shape",
                   q->rows() == K && q->cols() == N);

                typename ai::backend<T>::tensor_ptr tx = b->make(x);
                typename ai::backend<T>::tensor_ptr got = b->make(N, ncols);

                b->multiply_tn(q, tx, got);

                // The reference: dequantise first, then the ordinary multiply.
                typename ai::backend<T>::tensor_ptr td = b->make(dequantised);
                typename ai::backend<T>::tensor_ptr want = b->make(N, ncols);

                b->multiply_tn(td, tx, want);
                b->wait();

                const double d = worst(got->read(), want->read());

                ok(std::string("  ") + b->name() + ": " + std::to_string(N) +
                   " rows x " + std::to_string(ncols) +
                   " column(s) match dequantising first",
                   d < ((sizeof(T) == 2) ? 5e-2 : 1e-3), std::to_string(d));
            }
        }

        // **Two weights of one shape, both encoded before either is read.**
        //
        // Metal's backend unpacks a quantised weight into a scratch tensor
        // shared by every weight of the same shape, so this is the case where
        // the second unpack could land on top of the first one's operand.  It
        // does not, because a command buffer runs its encoders in the order
        // they were created and the first multiply is encoded before the
        // second unpack -- but that is an argument, and this is the test.
        //
        // A model reaches it on every layer: each layer's wq has the shape of
        // the last one's, and nothing waits in between.
        {
            std::mt19937 gen(31337);

            const matrix<T> w1 = random_matrix<T>(K, N, gen);
            const matrix<T> w2 = random_matrix<T>(K, N, gen);

            const std::vector<char> r1 = as_q8_0(w1), r2 = as_q8_0(w2);
            const matrix<T> d1 = from_q8_0<T>(r1, K, N);
            const matrix<T> d2 = from_q8_0<T>(r2, K, N);

            const unsigned int wide = 64;
            const matrix<T> x = random_matrix<T>(K, wide, gen);

            for(ai::backend<T>* b : backends) {
                typename ai::backend<T>::tensor_ptr tx = b->make(x);

                typename ai::backend<T>::tensor_ptr g1 = b->make(N, wide);
                typename ai::backend<T>::tensor_ptr g2 = b->make(N, wide);

                // Both encoded, then one wait.  Reading g1 first would hide
                // the bug by forcing the flush this is trying to do without.
                b->multiply_tn(b->make_quantised(ai::quant::q8_0, K, N, r1.data(), r1.size()), tx, g1);
                b->multiply_tn(b->make_quantised(ai::quant::q8_0, K, N, r2.data(), r2.size()), tx, g2);

                typename ai::backend<T>::tensor_ptr w1d = b->make(d1);
                typename ai::backend<T>::tensor_ptr w2d = b->make(d2);
                typename ai::backend<T>::tensor_ptr e1 = b->make(N, wide);
                typename ai::backend<T>::tensor_ptr e2 = b->make(N, wide);

                b->multiply_tn(w1d, tx, e1);
                b->multiply_tn(w2d, tx, e2);
                b->wait();

                const double tol = (sizeof(T) == 2) ? 5e-2 : 1e-3;

                ok(std::string("  ") + b->name() + ": the first of two weights "
                   "sharing a shape is not overwritten by the second",
                   worst(g1->read(), e1->read()) < tol,
                   std::to_string(worst(g1->read(), e1->read())));

                ok(std::string("  ") + b->name() + ": and the second is right too",
                   worst(g2->read(), e2->read()) < tol,
                   std::to_string(worst(g2->read(), e2->read())));
            }
        }

        for(ai::backend<T>* b : backends) {
            bool threw = false;

            try { b->make_quantised(ai::quant::q8_0, K, N, raw.data(), raw.size() - 34); }
            catch(std::exception&) { threw = true; }

            ok(std::string("  ") + b->name() + ": bytes that do not match the shape "
               "are refused", threw);

            // And a weight from the other backend is refused rather than read.
            if(backends.size() > 1) {
                ai::backend<T>* other = (b == backends[0]) ? backends[1] : backends[0];

                typename ai::backend<T>::quantised_ptr foreign =
                    other->make_quantised(ai::quant::q8_0, K, N, raw.data(), raw.size());

                typename ai::backend<T>::tensor_ptr tx = b->make(K, 1);
                typename ai::backend<T>::tensor_ptr out = b->make(N, 1);

                threw = false;

                try { b->multiply_tn(foreign, tx, out); b->wait(); }
                catch(std::exception&) { threw = true; }

                ok(std::string("  ") + b->name() + ": and one from another backend is too",
                   threw);
            }
        }
    }
}
/**
 * Every head at once gives what one head at a time gave.
 *
 * The per-head loop it replaces was 77% of the time to produce a token -- 4928
 * small multiplies each costing about 16us to ask for and almost nothing to do.
 * This is the same arithmetic with the head index moved inside the kernel, and
 * the reference here is that arithmetic written out per head by hand.
 */
template<typename T>
static void every_head_at_once(const char* name,
                               std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nevery head at once, " << name << ":\n";

    const uint heads = 4;
    const uint kv_heads = 2;
    const uint dh = 6;
    const uint queries = 3;
    const uint keys = 5;

    std::mt19937 gen(131);

    const matrix<T> q = random_matrix<T>(heads * dh, queries, gen);
    const matrix<T> k = random_matrix<T>(kv_heads * dh, keys, gen);
    const matrix<T> v = random_matrix<T>(kv_heads * dh, keys, gen);

    const float scale = 0.5f;

    // Written out by hand, head by head, which is what the block used to do.
    matrix<T> want_s(keys, queries * heads);
    matrix<T> want_o(heads * dh, queries);

    const uint group = heads / kv_heads;

    for(uint h = 0; h < heads; h++) {
        const uint g = h / group;

        for(uint i = 0; i < queries; i++)
            for(uint j = 0; j < keys; j++) {
                double sum = 0;

                for(uint d = 0; d < dh; d++)
                    sum += double(float(q(h * dh + d, i))) *
                           double(float(k(g * dh + d, j)));

                want_s(j, h * queries + i) = T(float(sum) * scale);
            }
    }

    // The weighted sum uses the scores as its probabilities, which is not what
    // attention does but is what makes this a test of the multiply alone.
    for(uint h = 0; h < heads; h++) {
        const uint g = h / group;

        for(uint i = 0; i < queries; i++)
            for(uint d = 0; d < dh; d++) {
                double sum = 0;

                for(uint j = 0; j < keys; j++)
                    sum += double(float(v(g * dh + d, j))) *
                           double(float(want_s(j, h * queries + i)));

                want_o(h * dh + d, i) = T(sum);
            }
    }

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr tq = b->make(q);
        typename ai::backend<T>::tensor_ptr tk = b->make(k);
        typename ai::backend<T>::tensor_ptr tv = b->make(v);

        typename ai::backend<T>::tensor_ptr ts = b->make(keys, queries * heads);
        typename ai::backend<T>::tensor_ptr to = b->make(heads * dh, queries);

        b->attention_scores(tq, tk, ts, heads, kv_heads, dh, T(scale));
        b->attention_weighted(tv, ts, to, heads, kv_heads, dh);
        b->wait();

        const double ds = worst(ts->read(), want_s);
        const double dobj = worst(to->read(), want_o);

        ok(std::string("  ") + b->name() + ": the scores match head by head",
           ds < ((sizeof(T) == 2) ? 2e-2 : 1e-4), std::to_string(ds));

        ok(std::string("  ") + b->name() + ": and so does the weighted sum",
           dobj < ((sizeof(T) == 2) ? 1e-1 : 1e-3), std::to_string(dobj));
    }
}

/** The mask, when every head's scores sit side by side. */
template<typename T>
static void the_mask_knows_where_a_head_ends(const char* name,
                                             std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe mask knows where a head ends, " << name << ":\n";

    const uint keys = 6;
    const uint queries = 3;
    const uint heads = 2;
    const uint offset = 2;

    for(ai::backend<T>* b : backends) {
        matrix<T> ones(keys, queries * heads);

        for(uint r = 0; r < keys; r++)
            for(uint c = 0; c < queries * heads; c++)
                ones(r,c) = T(1.0f);

        typename ai::backend<T>::tensor_ptr t = b->make(ones);

        b->causal_mask(t, offset, queries);
        b->wait();

        const matrix<T> got = t->read();

        bool right = true;

        for(uint c = 0; c < queries * heads; c++) {
            const uint i = c % queries;      // which query, within its head

            for(uint r = 0; r < keys; r++)
                if((!std::isfinite(float(got(r,c)))) != (r > i + offset))
                    right = false;
        }

        ok(std::string("  ") + b->name() + ": each head is masked from its own "
           "first query", right);

        // Without the width it would treat the whole row of columns as one
        // head, and the second head would be masked as though it came later.
        typename ai::backend<T>::tensor_ptr u = b->make(ones);

        b->causal_mask(u, offset);
        b->wait();

        ok(std::string("  ") + b->name() + ": which is not what it does without "
           "being told the width", worst(got, u->read()) > 0.0);
    }
}

static void a_tensor_from_the_wrong_backend_is_refused() {
    std::cout << "\na tensor from the wrong backend is refused:\n";

#ifdef HAVE_METAL
    ai::host_backend<float> host;

    std::shared_ptr<jlib::metal::backend<float> > gpu;

    try { gpu.reset(new jlib::metal::backend<float>); }
    catch(std::exception&) { std::cout << "  skip  no device\n"; return; }

    ai::backend<float>::tensor_ptr h = host.make(2, 2);
    ai::backend<float>::tensor_ptr d = gpu->make(2, 2);

    bool threw = false;

    // The two are the same static type, so nothing but a runtime check stands
    // between this and reading a GPU buffer as host memory.
    try { ai::backend<float>::tensor_ptr o = gpu->make(2,2); gpu->multiply(h, d, o); }
    catch(std::exception&) { threw = true; }

    ok("a host tensor handed to the GPU backend", threw);

    threw = false;

    try { ai::backend<float>::tensor_ptr o = host.make(2,2); host.multiply(d, h, o); }
    catch(std::exception&) { threw = true; }

    ok("and a device tensor handed to the host backend", threw);
#else
    std::cout << "  skip  no Metal in this build, so there is only one backend\n";
#endif
}

/**
 * Every activation survives being named and read back.
 *
 * `name_of` handled four of the six and let silu and gelu fall through to
 * "sigmoid", which `activation_from_name` would then refuse -- so the two
 * newest activations could not round-trip at all, and one of them is what
 * llama uses.  Nothing in the tree calls either function today, which is why
 * it went unnoticed; the Xcode 27 -Wswitch warning is what found it.
 */
static void every_activation_round_trips() {
    std::cout << "\nevery activation round-trips through its name:\n";

    const ai::activation all[] = {
        ai::activation::sigmoid, ai::activation::tanh,
        ai::activation::relu,    ai::activation::leaky_relu,
        ai::activation::silu,    ai::activation::gelu
    };

    for(std::size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        const std::string name = ai::name_of(all[i]);

        bool back = false;
        std::string why;

        try { back = ai::activation_from_name(name) == all[i]; }
        catch(std::exception& e) { why = e.what(); }

        ok("  " + name + " names itself and reads back", back,
           why.empty() ? name : why);
    }

    // The specific shape of the bug: two different activations sharing a name.
    ok("  and no two share a name",
       ai::name_of(ai::activation::silu) != ai::name_of(ai::activation::sigmoid),
       ai::name_of(ai::activation::silu) + " vs " +
       ai::name_of(ai::activation::sigmoid));
}

int main() {
    std::cout << std::unitbuf;

    every_activation_round_trips();

    {
        ai::host_backend<float> h;
        std::vector<ai::backend<float>*> b{ &h };

#ifdef HAVE_METAL
        std::shared_ptr<jlib::metal::backend<float> > g;
        try { g.reset(new jlib::metal::backend<float>); b.push_back(g.get()); }
        catch(std::exception& e) {
            // A failure, not a note.  HAVE_METAL means Metal was found when
            // this was configured, so the backend not coming up is a bug here
            // -- most likely a kernel that no longer compiles.  Reported as a
            // note, this test went on to pass with only the host backend and
            // exit 0, which is how a broken kernel reaches a green run.
            without_metal(e.what());
        }
        one_type<float>("float", b);
        the_reductions<float>("float", b);
        softmax_survives_a_large_score<float>("float", b);
        the_attention<float>("float", b);
        attention_looks_only_backwards<float>("float", b);
        flat_scores_average_the_values<float>("float", b);
        the_scale_is_applied<float>("float", b);
        rope_is_a_rotation<float>("float", b);
        rope_makes_the_score_relative<float>("float", b);
        the_two_rope_layouts_differ<float>("float", b);
        tanh_survives_a_large_argument<float>("float", b);
        a_bias_reaches_every_column<float>("float", b);
        the_gather<float>("float", b);
        the_quantised_gather<float>("float", b);
        the_column_copy<float>("float", b);
        the_offset_mask<float>("float", b);
        the_window_mask<float>("float", b);
        beta_zero_does_not_read_the_output<float>("float", b);
        a_quantised_weight_multiplies<float>("float", b);
        a_kquant_weight_multiplies<float>("float", b);
        a_blocked_multiply_is_one_multiply<float>("float", b);
        every_head_at_once<float>("float", b);
        the_mask_knows_where_a_head_ends<float>("float", b);
#else
        one_type<float>("float", b);
        the_reductions<float>("float", b);
        softmax_survives_a_large_score<float>("float", b);
        the_attention<float>("float", b);
        attention_looks_only_backwards<float>("float", b);
        flat_scores_average_the_values<float>("float", b);
        the_scale_is_applied<float>("float", b);
        rope_is_a_rotation<float>("float", b);
        rope_makes_the_score_relative<float>("float", b);
        the_two_rope_layouts_differ<float>("float", b);
        tanh_survives_a_large_argument<float>("float", b);
        a_bias_reaches_every_column<float>("float", b);
        the_gather<float>("float", b);
        the_quantised_gather<float>("float", b);
        the_column_copy<float>("float", b);
        the_offset_mask<float>("float", b);
        the_window_mask<float>("float", b);
        beta_zero_does_not_read_the_output<float>("float", b);
        a_quantised_weight_multiplies<float>("float", b);
        a_kquant_weight_multiplies<float>("float", b);
        // Not here.  This is the #else of a HAVE_METAL block -- the branch
        // that runs when there is no Metal -- and the function it called
        // reads and sets jlib::metal::dequant_budget(), which does not exist
        // on such a build. #309 added the call to both branches.
        //
        // Deleted rather than guarded, because the test has nothing to say
        // without Metal: what it checks is that a multiply split by the
        // dequant budget matches one that was not split, and the budget is
        // the mechanism it is testing. With no budget there is no blocking
        // and no claim left to make.
        every_head_at_once<float>("float", b);
        the_mask_knows_where_a_head_ends<float>("float", b);
#endif
    }

    {
        ai::host_backend<_Float16> h;
        std::vector<ai::backend<_Float16>*> b{ &h };

#ifdef HAVE_METAL
        std::shared_ptr<jlib::metal::backend<_Float16> > g;
        try { g.reset(new jlib::metal::backend<_Float16>); b.push_back(g.get()); }
        catch(std::exception& e) { without_metal(e.what()); }

        // **Inside the guard, with the float call sites above.**
        //
        // a_blocked_multiply_is_one_multiply reads and sets
        // jlib::metal::dequant_budget(), which is the thing it is about -- so
        // instantiating it needs Metal to exist. Its two float call sites are
        // already in a block like this one; the _Float16 call was a few lines
        // below the #endif, which compiles on a machine with Metal and stops
        // the build on one without:
        //
        //     ai_backend_test.cc:1415:37: error: 'jlib::metal' has not been
        //         declared
        //
        // A template only fails where it is instantiated, which is why the
        // definition could sit unguarded and only this line mattered.
        a_blocked_multiply_is_one_multiply<_Float16>("_Float16", b);
#endif
        one_type<_Float16>("_Float16", b);
        the_reductions<_Float16>("_Float16", b);
        softmax_survives_a_large_score<_Float16>("_Float16", b);
        the_attention<_Float16>("_Float16", b);
        attention_looks_only_backwards<_Float16>("_Float16", b);
        flat_scores_average_the_values<_Float16>("_Float16", b);
        the_scale_is_applied<_Float16>("_Float16", b);
        rope_is_a_rotation<_Float16>("_Float16", b);
        rope_makes_the_score_relative<_Float16>("_Float16", b);
        the_two_rope_layouts_differ<_Float16>("_Float16", b);
        tanh_survives_a_large_argument<_Float16>("_Float16", b);
        a_bias_reaches_every_column<_Float16>("_Float16", b);
        the_gather<_Float16>("_Float16", b);
        the_quantised_gather<_Float16>("_Float16", b);
        the_column_copy<_Float16>("_Float16", b);
        the_offset_mask<_Float16>("_Float16", b);
        the_window_mask<_Float16>("_Float16", b);
        beta_zero_does_not_read_the_output<_Float16>("_Float16", b);
        a_quantised_weight_multiplies<_Float16>("_Float16", b);
        a_kquant_weight_multiplies<_Float16>("_Float16", b);
        every_head_at_once<_Float16>("_Float16", b);
        the_mask_knows_where_a_head_ends<_Float16>("_Float16", b);
    }

    a_tensor_from_the_wrong_backend_is_refused();

    // What a green run does not establish.
    //
    // That either backend is right, only that they agree.  The host one is
    // written to be obvious rather than fast for that reason, but two
    // implementations of the same misunderstanding would still pass this.
    // metal_tensor_test compares the GPU against hand-written CPU loops, which
    // is the other half of the argument.
    //
    // Not fp16's suitability for training.  It is exercised here because the
    // interface carries it, and gradients underflow in fp16 -- training in it
    // needs loss scaling and an fp32 master copy of the weights, neither of
    // which exists.  fp16 is for inference.
    //
    // Not double, which Metal has no type for and cannot be given one.
    //
    // For attention specifically: that a fused kernel would agree.  This is a
    // composite of primitives, and the checks below are against the properties
    // of the operation rather than against a reference implementation, so a
    // FlashAttention-style kernel would have to be re-verified rather than
    // assumed.  Nor multi-head anything -- heads here are separate tensors and
    // separate calls, and nothing tests that a caller splits them correctly.
    //
    // The agreement assertions above would not, on their own, have caught a
    // missing max-subtraction: at the magnitudes random_matrix produces, both
    // backends give the same answer with or without it.  That is what
    // softmax_survives_a_large_score is for, and it was checked by deleting the
    // subtraction from each backend in turn and confirming each deletion fails
    // the test.  No other assertion here has been mutation-checked, so the rest
    // carry only the usual claim: they pass.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    if(!failures && no_gpu) {
        std::cout << "SKIP: this is in a sandbox, where there is no GPU, so only the host was tried\n";

        return 77;
    }

    return failures ? 1 : 0;
}
