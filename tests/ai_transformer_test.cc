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
 *
 */

#include <jlib/ai/transformer.hh>

#ifdef HAVE_METAL
#include <jlib/metal/backend.hh>
#endif

#include <cmath>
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
static matrix<T> random_matrix(uint m, uint n, std::mt19937& gen, float scale = 1.0f) {
    std::uniform_real_distribution<float> d(-scale, scale);

    matrix<T> a(m, n);

    for(uint r = 0; r < m; r++)
        for(uint c = 0; c < n; c++)
            a(r, c) = T(d(gen));

    return a;
}

template<typename T>
static double worst(const matrix<T>& a, const matrix<T>& b) {
    double w = 0;

    for(uint r = 0; r < a.M; r++)
        for(uint c = 0; c < a.N; c++)
            w = std::max(w, std::fabs(double(float(a(r,c))) - double(float(b(r,c)))));

    return w;
}

static const unsigned int D = 8;
static const unsigned int H = 2;
static const unsigned int F = 16;
static const unsigned int N = 5;

/**
 * Every weight in a block, so two backends can be given the same one.
 *
 * Sized by heads *and* by kv heads, which are not the same count: wq and wo
 * are per query head, wk and wv per key-value head.
 */
template<typename T>
struct weights {
    unsigned int heads, kv, dh;

    // One matrix each, in the file's orientation: wq is d_model by every
    // head's width, wo the other way round with the heads on its input side.
    matrix<T> wq, wk, wv, wo, w1, w3, w2, an, fn;

    weights(std::mt19937& gen, unsigned int nh = H, unsigned int nkv = H)
        : heads(nh), kv(nkv), dh(D / nh),
          wq(D, nh * (D / nh)), wk(D, nkv * (D / nh)), wv(D, nkv * (D / nh)),
          wo(nh * (D / nh), D),
          w1(D, F), w3(D, F), w2(F, D), an(D, 1), fn(D, 1)
    {
        wq = random_matrix<T>(D, heads * dh, gen, 0.5f);
        wk = random_matrix<T>(D, kv * dh, gen, 0.5f);
        wv = random_matrix<T>(D, kv * dh, gen, 0.5f);
        wo = random_matrix<T>(heads * dh, D, gen, 0.5f);

        w1 = random_matrix<T>(D, F, gen, 0.5f);
        w3 = random_matrix<T>(D, F, gen, 0.5f);
        w2 = random_matrix<T>(F, D, gen, 0.5f);

        for(unsigned int r = 0; r < D; r++) { an(r,0) = T(1.0f); fn(r,0) = T(1.0f); }
    }

    /** Head h's own columns of wq, which is where it reads its queries from. */
    void bump_query_head(unsigned int h, float by) {
        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = h * dh; c < (h + 1) * dh; c++)
                wq(r,c) = T(float(wq(r,c)) + by);
    }

    /** And head h's own *rows* of wo, which is where it reaches the output. */
    void silence_output_head(unsigned int h) {
        for(unsigned int r = h * dh; r < (h + 1) * dh; r++)
            for(unsigned int c = 0; c < D; c++)
                wo(r,c) = T(0.0f);
    }

    void bump_kv_head(unsigned int g, float by) {
        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = g * dh; c < (g + 1) * dh; c++)
                wk(r,c) = T(float(wk(r,c)) + by);
    }
};

template<typename T>
static void load(ai::block<T>& blk, const weights<T>& w) {
    blk.wq()->write(w.wq);
    blk.wk()->write(w.wk);
    blk.wv()->write(w.wv);
    blk.wo()->write(w.wo);

    blk.w_gate()->write(w.w1);
    blk.w_up()->write(w.w3);
    blk.w_down()->write(w.w2);
    blk.attn_norm()->write(w.an);
    blk.ffn_norm()->write(w.fn);
}

template<typename T>
static matrix<T> run(ai::backend<T>& b, const weights<T>& w, const matrix<T>& x,
                     bool causal = true, bool rope = false,
                     unsigned int base_pos = 0)
{
    ai::block<T> blk(b, D, w.heads, w.kv, F);

    load(blk, w);

    if(rope) blk.set_rope(true);

    blk.reserve(N);

    typename ai::backend<T>::tensor_ptr tx = b.make(x);
    typename ai::backend<T>::tensor_ptr out = b.make(D, N);

    blk.forward(tx, out, causal, base_pos);
    b.wait();

    return out->read();
}

/**
 * With both output projections zeroed, the block is the identity.
 *
 * Exactly the identity, not nearly: out = x + Wo(...) + W2(...), and both
 * terms are a multiply by a zero matrix.  Everything else still runs -- the
 * norms, the attention, the whole feed-forward -- so this says the residual
 * path is a clean sum and nothing leaks into it.
 */
template<typename T>
static void a_zeroed_block_is_the_identity(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\na zeroed block is the identity, " << name << ":\n";

    std::mt19937 gen(3);

    weights<T> w(gen);

    for(unsigned int h = 0; h < H; h++) w.silence_output_head(h);

    for(unsigned int r = 0; r < F; r++)
        for(unsigned int c = 0; c < D; c++)
            w.w2(r,c) = T(0.0f);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    for(ai::backend<T>* b : backends) {
        const matrix<T> got = run(*b, w, x);

        ok(std::string("  ") + b->name() + ": out is bit-identical to x",
           worst(got, x) == 0.0, std::to_string(worst(got, x)));
    }
}

/**
 * The whole block looks only backwards.
 *
 * Attention is masked, and everything else -- both norms and the entire
 * feed-forward -- is position-wise, so a change at the last position must not
 * reach any earlier output at all.  Bit-identical again, for the same reason
 * it was in the attention test: a masked score contributes exactly zero.
 *
 * This is the assertion that covers the assembly rather than the parts.
 */
template<typename T>
static void the_block_looks_only_backwards(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe block looks only backwards, " << name << ":\n";

    std::mt19937 gen(11);

    const weights<T> w(gen);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    matrix<T> x2 = x;

    for(unsigned int r = 0; r < D; r++)
        x2(r, N - 1) = T(float(x2(r, N - 1)) + 2.0f);

    for(ai::backend<T>* b : backends) {
        const matrix<T> base = run(*b, w, x,  true);
        const matrix<T> pert = run(*b, w, x2, true);

        bool same = true;

        for(unsigned int c = 0; c + 1 < N; c++)
            for(unsigned int r = 0; r < D; r++)
                if(float(base(r,c)) != float(pert(r,c))) same = false;

        ok(std::string("  ") + b->name() +
           ": a change at the last position leaves every earlier one alone", same);

        // The control, as in the attention test: without the mask it must
        // reach backwards, or the assertion above is passing on its own.
        const matrix<T> ob = run(*b, w, x,  false);
        const matrix<T> op = run(*b, w, x2, false);

        bool moved = false;

        for(unsigned int c = 0; c + 1 < N; c++)
            for(unsigned int r = 0; r < D; r++)
                if(float(ob(r,c)) != float(op(r,c))) moved = true;

        ok(std::string("  ") + b->name() + ": and uncausal it does not", moved);
    }
}

/**
 * Heads are separate, and each is routed through its own output projection.
 *
 * With head 1's output projection zeroed, head 1's query projection cannot
 * reach the output -- and head 0's still must, or the test would pass on a
 * block that ignored its input entirely.
 */
template<typename T>
static void heads_are_routed_separately(const char* name,
                                        std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nheads are routed separately, " << name << ":\n";

    std::mt19937 gen(23);

    weights<T> w(gen);

    w.silence_output_head(1);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    weights<T> bumped_1 = w;
    weights<T> bumped_0 = w;

    bumped_1.bump_query_head(1, 1.0f);
    bumped_0.bump_query_head(0, 1.0f);

    for(ai::backend<T>* b : backends) {
        const matrix<T> base = run(*b, w, x);

        ok(std::string("  ") + b->name() +
           ": a silenced head's query projection cannot reach the output",
           worst(base, run(*b, bumped_1, x)) == 0.0);

        ok(std::string("  ") + b->name() + ": while a live head's still does",
           worst(base, run(*b, bumped_0, x)) > 0.0);
    }
}

/**
 * The heads are summed, not overwritten.
 *
 * Give both heads identical weights.  Then routing everything through head 0
 * and splitting it evenly between the two must give the same answer, since
 * Wo*o == (Wo/2)*o + (Wo/2)*o.  That is the GEMM's beta accumulation, which is
 * the one part of the head machinery a per-head test cannot see.
 */
template<typename T>
static void the_heads_are_summed(const char* name,
                                 std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe heads are summed, " << name << ":\n";

    std::mt19937 gen(29);

    weights<T> one(gen);

    // Both heads given the same weights, so they compute the same thing.
    for(unsigned int r = 0; r < D; r++)
        for(unsigned int c = 0; c < one.dh; c++) {
            one.wq(r, one.dh + c) = one.wq(r, c);
            one.wk(r, one.dh + c) = one.wk(r, c);
            one.wv(r, one.dh + c) = one.wv(r, c);
        }

    for(unsigned int r = 0; r < one.dh; r++)
        for(unsigned int c = 0; c < D; c++)
            one.wo(one.dh + r, c) = one.wo(r, c);

    weights<T> split = one;

    for(unsigned int r = 0; r < one.dh; r++)
        for(unsigned int c = 0; c < D; c++) {
            const float half = float(one.wo(r,c)) * 0.5f;

            split.wo(r,c) = T(half);
            split.wo(one.dh + r, c) = T(half);
        }

    // And the single-head reference: all of it through head 0, none through 1.
    weights<T> only_0 = one;

    only_0.silence_output_head(1);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    for(ai::backend<T>* b : backends) {
        const double d = worst(run(*b, only_0, x), run(*b, split, x));

        ok(std::string("  ") + b->name() +
           ": one head at full weight equals two at half",
           d < ((sizeof(T) == 2) ? 5e-3 : 1e-6), std::to_string(d));
    }
}

/** silu, and the one thing it cannot do. */
template<typename T>
static void silu_is_x_times_sigmoid(const char* name,
                                    std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nsilu is x times sigmoid, " << name << ":\n";

    std::mt19937 gen(31);

    const matrix<T> x = random_matrix<T>(4, 3, gen, 4.0f);

    for(ai::backend<T>* b : backends) {
        typename ai::backend<T>::tensor_ptr tx = b->make(x);
        typename ai::backend<T>::tensor_ptr ty = b->make(4, 3);

        b->activate(ai::activation::silu, tx, ty);
        b->wait();

        const matrix<T> got = ty->read();

        double furthest = 0;

        for(unsigned int r = 0; r < 4; r++)
            for(unsigned int c = 0; c < 3; c++) {
                const double v = double(float(x(r,c)));
                const double want = v / (1.0 + std::exp(-v));

                furthest = std::max(furthest, std::fabs(want - double(float(got(r,c)))));
            }

        ok(std::string("  ") + b->name() + ": matches x / (1 + exp(-x))",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-6), std::to_string(furthest));

        // silu is not injective -- it dips to about -0.278 near x = -1.278 and
        // rises on both sides -- so its derivative is not a function of its
        // output, and slope() has nothing but the output.  Refused rather than
        // answered wrongly.
        bool threw = false;

        try { b->slope(ai::activation::silu, ty, tx); b->wait(); }
        catch(std::exception&) { threw = true; }

        ok(std::string("  ") + b->name() + ": and its slope is refused, not guessed",
           threw);
    }
}

/**
 * Normalising the *branch input* makes the branch scale-invariant.
 *
 * rms_norm divides a column by its own RMS, so rms_norm(c*x) is rms_norm(x) --
 * which means the attention branch sees the same thing whatever x is scaled
 * by, while the residual path scales with it.  So block(c*x) - c*x must equal
 * block(x) - x.
 *
 * This is what tells pre-norm from no norm at all.  Every other assertion here
 * survives replacing rms_norm with a plain copy -- verified by mutation --
 * because a block without normalisation is still causal, still additive, and
 * still agrees with itself on both backends.
 *
 * The feed-forward is switched off for it, since the second residual's input is
 * not a clean multiple of the first's and the argument does not carry through.
 * Not exact: eps sits inside the square root, so rms_norm(c*x) and rms_norm(x)
 * differ by about eps/2 * (1 - 1/c^2).
 */
template<typename T>
static void the_branch_input_is_normalised(const char* name,
                                           std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe branch input is normalised, " << name << ":\n";

    std::mt19937 gen(41);

    weights<T> w(gen);

    for(unsigned int r = 0; r < F; r++)
        for(unsigned int c = 0; c < D; c++)
            w.w2(r,c) = T(0.0f);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    matrix<T> x2 = x;

    for(unsigned int r = 0; r < D; r++)
        for(unsigned int c = 0; c < N; c++)
            x2(r,c) = T(float(x(r,c)) * 2.0f);

    for(ai::backend<T>* b : backends) {
        const matrix<T> a = run(*b, w, x);
        const matrix<T> d = run(*b, w, x2);

        double furthest = 0;

        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = 0; c < N; c++) {
                const double one = double(float(a(r,c))) - double(float(x(r,c)));
                const double two = double(float(d(r,c))) - double(float(x2(r,c)));

                furthest = std::max(furthest, std::fabs(one - two));
            }

        ok(std::string("  ") + b->name() +
           ": doubling the input leaves the attention branch where it was",
           furthest < ((sizeof(T) == 2) ? 2e-2 : 1e-4), std::to_string(furthest));
    }
}

/**
 * Position, which the block did not have until now.
 *
 * Without a positional encoding and without the mask, a block is
 * permutation-equivariant: it treats its input columns as a set, so reordering
 * them just reorders the outputs.  That is not a defect to be worked around --
 * it is what attention *is*, and it is exactly why a position has to be mixed
 * in somewhere.
 *
 * So this asserts the property both ways round.  Without rope the block
 * commutes with a permutation; with rope it does not, which is the whole
 * reason rope exists.  The uncausal run is the one to test on, since the mask
 * already breaks the symmetry by itself.
 */
template<typename T>
static void rope_gives_the_block_a_sense_of_position(
    const char* name, std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nrope gives the block a sense of position, " << name << ":\n";

    std::mt19937 gen(43);

    const weights<T> w(gen);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    // One swap is enough to be a permutation, and keeping it simple keeps the
    // inverse obvious.
    const unsigned int i = 1;
    const unsigned int j = 3;

    matrix<T> swapped = x;

    for(unsigned int r = 0; r < D; r++) {
        swapped(r,i) = x(r,j);
        swapped(r,j) = x(r,i);
    }

    for(ai::backend<T>* b : backends) {
        const matrix<T> plain = run(*b, w, x,       false, false);
        const matrix<T> perm  = run(*b, w, swapped, false, false);

        // block(swap(x)) should be swap(block(x)).
        double furthest = 0;

        for(unsigned int c = 0; c < N; c++) {
            const unsigned int from = (c == i) ? j : (c == j) ? i : c;

            for(unsigned int r = 0; r < D; r++)
                furthest = std::max(furthest,
                                    std::fabs(double(float(perm(r,c))) -
                                              double(float(plain(r,from)))));
        }

        ok(std::string("  ") + b->name() +
           ": without rope the block treats its input as a set",
           furthest < ((sizeof(T) == 2) ? 5e-3 : 1e-5), std::to_string(furthest));

        const matrix<T> rplain = run(*b, w, x,       false, true);
        const matrix<T> rperm  = run(*b, w, swapped, false, true);

        double moved = 0;

        for(unsigned int c = 0; c < N; c++) {
            const unsigned int from = (c == i) ? j : (c == j) ? i : c;

            for(unsigned int r = 0; r < D; r++)
                moved = std::max(moved,
                                 std::fabs(double(float(rperm(r,c))) -
                                           double(float(rplain(r,from)))));
        }

        ok(std::string("  ") + b->name() + ": and with rope it does not",
           moved > 1e-3, std::to_string(moved));
    }
}

/**
 * A shared key-value head is exactly a duplicated one.
 *
 * The definition of grouping, stated as an equality that can be checked: a
 * block with one key-value head must equal a block with one *per* query head
 * whose key and value weights all happen to be identical.  Same arithmetic
 * either way, so the outputs are bit-identical, and any mistake in which query
 * head reads which key-value head breaks it.
 *
 * This is the assertion that could not exist before the branch -- there was
 * nothing to be equal to.
 */
/**
 * Sliding the whole sequence along must change nothing.
 *
 * Every score is an inner product between a rotated query and a rotated key, so
 * it depends on the difference of their positions and not on either one.  Move
 * the whole window from position 0 to position 7 and every difference is the
 * same, so the output is the same.  The causal mask is by index rather than by
 * position, so it does not move either.
 *
 * This is the block-level form of what rope_makes_the_score_relative checks on
 * the primitive, and it is here because the other rope test was not enough:
 * measured, dropping the rotation of the *keys* and rotating only the queries
 * fails nothing else.  The block is still position-dependent that way -- so the
 * permutation test still passes -- while the property that made rope worth
 * having is gone.
 */
template<typename T>
static void sliding_the_window_changes_nothing(
    const char* name, std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nsliding the window changes nothing, " << name << ":\n";

    std::mt19937 gen(67);

    const weights<T> w(gen);
    const matrix<T> x = random_matrix<T>(D, N, gen);

    for(ai::backend<T>* b : backends) {
        const matrix<T> at0 = run(*b, w, x, true, true, 0);
        const matrix<T> at7 = run(*b, w, x, true, true, 7);

        // Close rather than identical: the angles really are different, and it
        // is only their differences that agree, so the two arrive at the same
        // number by different roundings.
        ok(std::string("  ") + b->name() +
           ": the same sequence at position 7 gives the same answer",
           worst(at0, at7) < ((sizeof(T) == 2) ? 3e-2 : 1e-4),
           std::to_string(worst(at0, at7)));

        // The control: without rope, base_pos is not consulted at all, so this
        // would pass for a block that ignored position entirely.
        const matrix<T> flat0 = run(*b, w, x, true, false, 0);
        const matrix<T> flat7 = run(*b, w, x, true, false, 7);

        ok(std::string("  ") + b->name() +
           ": and without rope it is ignored rather than honoured",
           worst(flat0, flat7) == 0.0);
    }
}

template<typename T>
static void sharing_a_head_equals_duplicating_it(
    const char* name, std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nsharing a key-value head equals duplicating it, " << name << ":\n";

    std::mt19937 gen(71);

    // Four query heads, one key-value head between them.
    weights<T> grouped(gen, 4, 1);

    // And the same thing spelled out: four query heads with four key-value
    // heads that are all copies of the one above.
    // The same key and value repeated across four heads, which is what one
    // shared between four means.
    weights<T> spelled(gen, 4, 4);

    spelled.wq = grouped.wq;
    spelled.wo = grouped.wo;
    spelled.w1 = grouped.w1;
    spelled.w3 = grouped.w3;
    spelled.w2 = grouped.w2;

    for(unsigned int g = 0; g < 4; g++)
        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = 0; c < spelled.dh; c++) {
                spelled.wk(r, g * spelled.dh + c) = grouped.wk(r, c);
                spelled.wv(r, g * spelled.dh + c) = grouped.wv(r, c);
            }

    const matrix<T> x = random_matrix<T>(D, N, gen);

    for(ai::backend<T>* b : backends) {
        const matrix<T> a = run(*b, grouped, x);
        const matrix<T> c = run(*b, spelled, x);

        ok(std::string("  ") + b->name() + ": bit-identical to the duplicated form",
           worst(a, c) == 0.0, std::to_string(worst(a, c)));
    }
}

/**
 * The grouping is contiguous, and which query heads share is not arbitrary.
 *
 * With four query heads over two key-value heads, heads 0 and 1 read key-value
 * head 0 and heads 2 and 3 read key-value head 1.  Silence heads 2 and 3 at the
 * output and key-value head 1 can no longer reach anything -- while key-value
 * head 0 still must, or the test would pass on a block that ignored its keys.
 *
 * What this pins is the shape of the mapping, not the choice of it: striping
 * (h % kv_heads) instead of grouping (h / group) would fail this, but only
 * because this test was written to match the implementation.  Which convention
 * a *file* means is settled by comparing generated text with a reference.  See
 * block::kv_heads().
 */
template<typename T>
static void the_grouping_is_contiguous(const char* name,
                                       std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe grouping is contiguous, " << name << ":\n";

    std::mt19937 gen(73);

    weights<T> w(gen, 4, 2);

    w.silence_output_head(2);
    w.silence_output_head(3);

    const matrix<T> x = random_matrix<T>(D, N, gen);

    weights<T> bump_kv1 = w;
    weights<T> bump_kv0 = w;

    bump_kv1.bump_kv_head(1, 1.0f);
    bump_kv0.bump_kv_head(0, 1.0f);

    for(ai::backend<T>* b : backends) {
        const matrix<T> base = run(*b, w, x);

        ok(std::string("  ") + b->name() +
           ": the second group's key head cannot reach the silenced heads",
           worst(base, run(*b, bump_kv1, x)) == 0.0);

        ok(std::string("  ") + b->name() + ": while the first group's still does",
           worst(base, run(*b, bump_kv0, x)) > 0.0);
    }
}

/** The counts a real file states, which is what all of this was for. */
template<typename T>
static void a_tinyllama_shaped_block(const char* name, ai::backend<T>& b) {
    std::cout << "\na tinyllama-shaped block, " << name << ":\n";

    // 32 query heads over 4 key-value heads is what the GGUF says, and 2048
    // wide is what it says too -- but at 22 blocks that is a gigabyte of
    // weights, so this checks the arithmetic of the shape rather than
    // allocating it.
    ai::block<T> blk(b, 2048, 32, 4, 5632);

    ok("  32 query heads over 4 key-value heads",
       blk.heads() == 32 && blk.kv_heads() == 4);

    ok("  a head is 64 wide", blk.d_head() == 64,
       std::to_string(blk.d_head()));

    // 8 query heads per key-value head, contiguously.
    bool mapped = true;

    for(unsigned int h = 0; h < 32; h++)
        if(blk.kv_head_for(h) != h / 8) mapped = false;

    ok("  and each group of eight query heads shares one", mapped);

    // Which makes the key projection a quarter the width of the query
    // projection -- exactly the [2048, 256] against [2048, 2048] in the file.
    ok("  so the key weights are a quarter the width of the query weights",
       blk.wk()->cols() == 256 && blk.wq()->cols() == 2048,
       std::to_string(blk.wk()->cols()));
}

template<typename T>
static void the_backends_agree(const char* name,
                               std::vector<ai::backend<T>*>& backends)
{
    std::cout << "\nthe backends agree, " << name << ":\n";

    std::mt19937 gen(37);

    const weights<T> w(gen);
    const matrix<T> x = random_matrix<T>(D, N, gen);

    std::vector<matrix<T> > got;

    for(ai::backend<T>* b : backends) got.push_back(run(*b, w, x));

    for(std::size_t i = 1; i < backends.size(); i++)
        ok(std::string("  ") + backends[i]->name() + " agrees with host",
           worst(got[0], got[i]) < ((sizeof(T) == 2) ? 5e-2 : 1e-4),
           std::to_string(worst(got[0], got[i])));
}

template<typename T>
static void the_shapes_are_checked(const char* name, ai::backend<T>& b) {
    std::cout << "\nthe shapes are checked, " << name << ":\n";

    bool threw = false;
    try { ai::block<T> bad(b, 8, 3, 3, 16); }
    catch(std::exception&) { threw = true; }

    ok("  heads must divide d_model", threw);

    threw = false;
    try { ai::block<T> bad(b, 8, 4, 3, 16); }
    catch(std::exception&) { threw = true; }

    ok("  and kv heads must divide heads", threw);

    ai::block<T> blk(b, D, H, H, F);

    typename ai::backend<T>::tensor_ptr x = b.make(D, N);
    typename ai::backend<T>::tensor_ptr out = b.make(D, N);

    threw = false;
    try { blk.forward(x, out); }
    catch(std::exception&) { threw = true; }

    ok("  forward before reserve is refused", threw);

    blk.reserve(N);

    typename ai::backend<T>::tensor_ptr wrong = b.make(D, N + 1);

    threw = false;
    try { blk.forward(wrong, out); }
    catch(std::exception&) { threw = true; }

    ok("  and a sequence of the wrong length is too", threw);
}

/**
 * A cached block fed in chunks answers what an uncached one fed everything
 * answers.
 *
 * **The property chunked prefill rests on, and it had no test.** `scores` and
 * `probs` are (keys x queries), so a prompt of 4096 costs 2.4 GB of scratch
 * and 8192 costs 9.2 GB -- the only things in a block that grow as seq^2
 * (#195). Feeding the prompt in chunks bounds the width at the chunk instead,
 * and every chunk is an ordinary cached step, so nothing new has to be right
 * about the mask.
 *
 * Nothing new *has* to be, and that is the claim being checked here rather
 * than assumed: with a cache, query column c sits at absolute position
 * `cache_len + c` and the keys are everything before it, which is the
 * distinction #187 got wrong once already.
 *
 * Exactness is not the assertion. The two runs multiply different shapes --
 * one GEMM of 12 columns against three of 4 -- so the sums happen in a
 * different order and the last bits differ. What must agree is the answer.
 */
template<typename T>
static void chunks_agree_with_one_pass(const std::string& name,
                                       ai::backend<T>& b)
{
    std::cout << "\nfeeding a block in chunks, on " << name << ":\n";

    const unsigned int total = 12;
    const unsigned int chunk = 4;

    std::mt19937 gen(20260917);

    const weights<T> w(gen, H, H);
    const matrix<T> x = random_matrix<T>(D, total, gen, 0.5f);

    // Everything at once, no cache: the answer to compare against.
    matrix<T> whole(D, total);

    {
        ai::block<T> blk(b, D, H, H, F);

        load(blk, w);
        blk.set_rope(true);
        blk.reserve(total);

        typename ai::backend<T>::tensor_ptr tx = b.make(x);
        typename ai::backend<T>::tensor_ptr out = b.make(D, total);

        blk.forward(tx, out);
        b.wait();

        whole = out->read();
    }

    // The same input, a chunk at a time, through a cache.
    ai::block<T> blk(b, D, H, H, F);

    load(blk, w);
    blk.set_rope(true);
    blk.enable_cache(total);

    double worst = 0;

    for(unsigned int at = 0; at < total; at += chunk) {
        const unsigned int n = std::min(chunk, total - at);

        matrix<T> piece(D, n);

        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = 0; c < n; c++)
                piece(r,c) = x(r, at + c);

        blk.reserve(n);

        typename ai::backend<T>::tensor_ptr tp = b.make(piece);
        typename ai::backend<T>::tensor_ptr out = b.make(D, n);

        blk.forward(tp, out);
        b.wait();

        const matrix<T> got = out->read();

        for(unsigned int r = 0; r < D; r++)
            for(unsigned int c = 0; c < n; c++)
                worst = std::max(worst,
                                 std::fabs(double(got(r,c)) -
                                           double(whole(r, at + c))));
    }

    ok("  " + name + ": every chunk matches the single pass",
       worst < 2e-2, "worst element differs by " + std::to_string(worst));

    // And the cache holds what it was fed, which is what the offsets are
    // computed from.
    ok("  " + name + ": the cache counted every column",
       blk.cached() == total, std::to_string(blk.cached()));
}

template<typename T>
static void everything(const char* name, std::vector<ai::backend<T>*>& b) {
    a_zeroed_block_is_the_identity<T>(name, b);
    the_block_looks_only_backwards<T>(name, b);
    heads_are_routed_separately<T>(name, b);
    the_heads_are_summed<T>(name, b);
    the_branch_input_is_normalised<T>(name, b);
    rope_gives_the_block_a_sense_of_position<T>(name, b);
    sliding_the_window_changes_nothing<T>(name, b);
    sharing_a_head_equals_duplicating_it<T>(name, b);
    the_grouping_is_contiguous<T>(name, b);
    a_tinyllama_shaped_block<T>(name, *b[0]);
    chunks_agree_with_one_pass<T>(name, *b[0]);
    silu_is_x_times_sigmoid<T>(name, b);
    the_backends_agree<T>(name, b);
    the_shapes_are_checked<T>(name, *b[0]);
}

int main() {
    std::cout << std::unitbuf;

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
#endif
        everything<float>("float", b);
    }

    {
        ai::host_backend<_Float16> h;
        std::vector<ai::backend<_Float16>*> b{ &h };

#ifdef HAVE_METAL
        std::shared_ptr<jlib::metal::backend<_Float16> > g;
        try { g.reset(new jlib::metal::backend<_Float16>); b.push_back(g.get()); }
        catch(std::exception& e) { without_metal(e.what()); }
#endif
        everything<_Float16>("_Float16", b);
    }

    // What a green run does not establish.
    //
    // That the block is a *correct* transformer block, only that it is a
    // self-consistent one.  Nothing here compares against a reference
    // implementation, because there is no loader yet and so no real weights to
    // compare with.
    //
    // Specifically and by measurement: swapping silu onto the up projection
    // instead of the gate fails nothing here.  Which of the two is the gate is
    // a convention that only a real model's weights can settle, which is why
    // they are called w_gate() and w_up() rather than w1() and w3() -- the
    // interface states it because the tests cannot check it.
    //
    // Which of the two rope layouts a model wants.  Both are rotations, both
    // satisfy every property checked above, and they are not compatible with
    // each other -- so what is exercised here is the wiring, never the choice.
    // See ai::rope_layout.
    //
    // Nor that rope belongs on the queries and keys and not on the values.
    // Measured: rotating the values as well fails nothing here.  The reason it
    // is wrong is that a value carries what a position said rather than which
    // position said it, so rotating it would make the content attended *to*
    // depend on where it sat -- an argument about meaning, which no property
    // test reaches.
    //
    // Not a stack.  One block is tested; nothing checks that N of them compose,
    // and pre-norm exists precisely for what happens at depth.
    //
    // Not training.  forward() only, and silu deliberately refuses to give a
    // slope, so this block cannot currently be backpropagated through.
    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    if(!failures && no_gpu) {
        std::cout << "SKIP: this is in a sandbox, where there is no GPU, so only the host was tried\n";

        return 77;
    }

    return failures ? 1 : 0;
}
