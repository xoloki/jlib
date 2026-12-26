/* -*- mode: C++ c-basic-offset: 4 -*-
 *
 * Copyright (c) 2020 Joey Yandle <xoloki@gmail.com>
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

#include <jlib/crypt/groth.hh>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace jlib::crypt;
using jlib::crypt::curve::Commitment;
using jlib::crypt::curve::Point;
using jlib::crypt::curve::Scalar;

static int failures = 0;

static void ok(const std::string& what, bool good, const std::string& detail = "") {
    if(!good) ++failures;
    std::cout << (good ? "  ok   " : "  FAIL ") << what;
    if(!detail.empty()) std::cout << ": " << detail;
    std::cout << "\n";
}

template<typename F>
static bool throws(F f) {
    try {
        f();
    } catch(const std::exception&) {
        return true;
    }
    return false;
}

/**
 * A list of commitments to random values, except at zero_at, which commits to
 * zero with the blinding factor returned through blind -- which is what a
 * ZeroProof needs to know.
 */
static std::vector<Commitment> ring(std::size_t count, std::size_t zero_at, Scalar& blind) {
    std::vector<Commitment> C;

    for(std::size_t i = 0; i < count; i++) {
        if(i == zero_at) {
            blind = Scalar::random();
            C.push_back(Commitment(Scalar::zero(), blind));
        } else {
            C.push_back(Commitment(Scalar::random()));
        }
    }

    return C;
}

// The 32 bytes of a scalar or a point, from hex.
static std::array<unsigned char, 32> bytes(const std::string& hex) {
    std::array<unsigned char, 32> b{};
    sodium_hex2bin(b.data(), b.size(), hex.data(), hex.size(),
                   nullptr, nullptr, nullptr);

    return b;
}

static Point point(const std::string& hex) {
    return Point::from_bytes(bytes(hex).data());
}

static Commitment commitment(const std::string& hex) {
    return Commitment(point(hex));
}

static Scalar scalar(const std::string& hex) {
    return Scalar::from_bytes(bytes(hex).data());
}

int main(int argc, char** argv) {
    // libsodium requires this before any other call into it.
    if(sodium_init() < 0) {
        std::cerr << "sodium_init() failed" << std::endl;
        return -1;
    }

    std::cout << "groth::BinaryProof\n";
    {
        const Scalar r = Scalar::random();

        ok("a commitment to zero proves binary", groth::verify(groth::prove(Scalar::zero(), r),
                                                        Commitment(Scalar::zero(), r)));
        ok("a commitment to one proves binary", groth::verify(groth::prove(Scalar::one(), r),
                                                       Commitment(Scalar::one(), r)));

        // prove() used to return a proof that simply failed to verify.  The
        // prover knows m, so this is a mistake in the calling code, and
        // handing back an unverifiable proof buries it.
        ok("a value that is not a bit is refused rather than proven",
           throws([&r] { groth::prove(Scalar::random(), r); }));

        const Commitment C(Scalar::one(), r);
        const groth::BinaryProof p = groth::prove(Scalar::one(), r);

        groth::BinaryProof bad_f = p;
        bad_f.f = Scalar::random();
        ok("a changed f does not verify", !groth::verify(bad_f, C));

        groth::BinaryProof bad_z = p;
        bad_z.z_b = Scalar::random();
        ok("a changed z_b does not verify", !groth::verify(bad_z, C));

        // The statement is the verifier's, and the challenge covers it.
        ok("the proof does not transfer to another commitment to the same bit",
           !groth::verify(p, Commitment(Scalar::one(), Scalar::random())));
    }

    std::cout << "\ngroth::ZeroProof\n";
    {
        Scalar blind;
        const std::vector<Commitment> C = ring(8, 5, blind);

        ok("one of eight commitments is proven zero", groth::verify(groth::prove(C, 5, blind), C));

        // 6 is not a power of two, so prove() and verify() both pad to 8 by
        // repeating the last commitment.
        Scalar pad_blind;
        const std::vector<Commitment> six = ring(6, 1, pad_blind);
        const groth::ZeroProof padded = groth::prove(six, 1, pad_blind);
        ok("a list that is not a power of two is padded up", padded.C_l.size() == 3,
           "n is " + std::to_string(padded.C_l.size()));
        ok("and the padded proof verifies", groth::verify(padded, six));

        std::vector<Commitment> seven = six;
        seven.push_back(six.back());
        ok("and is one for the list with its last element repeated",
           groth::verify(padded, seven));

        // Nothing in the list opens to zero, so there is nothing to prove.
        // prove() cannot tell -- it is handed r and trusts it -- but the
        // proof it builds must not verify.
        std::vector<Commitment> none;
        for(std::size_t i = 0; i < 4; i++)
            none.push_back(Commitment(Scalar::random()));
        ok("a list with no zero commitment yields a proof that does not verify",
           !groth::verify(groth::prove(none, 0, Scalar::random()), none));

        Scalar wrong_blind;
        const std::vector<Commitment> four = ring(4, 3, wrong_blind);
        ok("naming the wrong index does not verify",
           !groth::verify(groth::prove(four, 0, wrong_blind), four));
        ok("and the right index with the wrong blinding factor does not verify",
           !groth::verify(groth::prove(four, 3, Scalar::random()), four));

        ok("one commitment hides nothing among the others and is refused",
           throws([&four] { groth::prove(std::vector<Commitment>{four[0]}, 0, Scalar::random()); }));
        ok("an empty list is refused",
           throws([] { groth::prove(std::vector<Commitment>{}, 0, Scalar::random()); }));
        ok("an index outside the list is refused",
           throws([&four, &wrong_blind] { groth::prove(four, 4, wrong_blind); }));
    }

    std::cout << "\nthe statement is the verifier's\n";
    {
        Scalar blind;
        const std::vector<Commitment> C = ring(4, 2, blind);
        const groth::ZeroProof p = groth::prove(C, 2, blind);

        Scalar other_blind;
        ok("a proof does not verify against another list",
           !groth::verify(p, ring(4, 2, other_blind)));

        std::vector<Commitment> altered = C;
        altered[0] = Commitment(Scalar::random());
        ok("nor with one commitment changed", !groth::verify(p, altered));

        std::vector<Commitment> reordered = C;
        std::swap(reordered[0], reordered[1]);
        ok("nor with the list reordered", !groth::verify(p, reordered));

        // What arrives over a wire is 32 bytes a point, and has to be enough.
        const auto received = [](const Point& P) {
            return Commitment(Point::from_bytes(P.data()));
        };

        groth::ZeroProof q = p;
        for(auto* v : { &q.C_l, &q.C_a, &q.C_b })
            for(Commitment& c : *v)
                c = received(c);
        for(Point& D : q.C_d)
            D = Point::from_bytes(D.data());

        std::vector<Commitment> theirs;
        for(const Commitment& c : C)
            theirs.push_back(received(c));

        ok("a proof and list rebuilt from their points verify", groth::verify(q, theirs));
    }

    std::cout << "\n#414 a proof's vector lengths are as untrusted as its contents\n";
    {
        // verify() reads n out of the proof and then indexes seven vectors
        // with it.  It used to take n from c_a alone and index the rest
        // unchecked, so any proof whose vectors disagreed read past the end
        // of a std::vector -- reachable by anyone who can hand us a proof.
        //
        // What these assertions pin is the contract: a proof of the wrong
        // shape is rejected.  They do not, on their own, catch the
        // out-of-bounds read.  Checked by sabotage: with the shape check
        // removed, eleven of the thirteen still passed, because reading one
        // element past a vector's size usually lands inside its capacity and
        // returns a wrong answer rather than crashing -- so verify() returned
        // false anyway and the test went green against the code it is meant
        // to catch.  The read is only visible with the container annotations
        // on:
        //
        //   clang++ -fsanitize=address tests/crypt_groth_test.cc \
        //       jlib/crypt/groth.cc jlib/crypt/curve.cc ...
        //
        // which on the unchecked version aborts with
        // "container-overflow ... READ of size 32" inside Commitment's
        // constructor, and on this one exits clean.
        Scalar blind;
        const std::vector<Commitment> C = ring(4, 2, blind);
        const groth::ZeroProof good = groth::prove(C, 2, blind);

        ok("the proof these are derived from verifies", groth::verify(good, C));

        struct {
            const char* what;
            void (*break_it)(groth::ZeroProof&);
        } cases[] = {
            { "a short f",     [](groth::ZeroProof& p) { p.f.pop_back(); } },
            { "a short z_a",   [](groth::ZeroProof& p) { p.z_a.pop_back(); } },
            { "a short z_b",   [](groth::ZeroProof& p) { p.z_b.pop_back(); } },
            { "a short C_a",   [](groth::ZeroProof& p) { p.C_a.pop_back(); } },
            { "a short C_b",   [](groth::ZeroProof& p) { p.C_b.pop_back(); } },
            { "a short C_d",   [](groth::ZeroProof& p) { p.C_d.pop_back(); } },
            { "a short C_l",   [](groth::ZeroProof& p) { p.C_l.pop_back(); } },
            { "a long f",      [](groth::ZeroProof& p) { p.f.push_back(Scalar::random()); } },
            { "a long C_d",    [](groth::ZeroProof& p) { p.C_d.push_back(Point::random()); } },
        };

        for(const auto& c : cases) {
            groth::ZeroProof p = good;
            c.break_it(p);
            ok(std::string("#414 ") + c.what + " is rejected", !groth::verify(p, C));
        }

        ok("#414 an empty proof is rejected", !groth::verify(groth::ZeroProof(), C));

        // A list of a length the proof's shape cannot be about.  The longer
        // one matters most: padding it to 2^n would cut it back to C.
        std::vector<Commitment> longer = C;
        longer.push_back(Commitment(Scalar::random()));
        ok("#414 a list too long for the proof is rejected", !groth::verify(good, longer));
        ok("#414 a list too short for the proof is rejected",
           !groth::verify(good, std::vector<Commitment>(C.begin(), C.begin() + 2)));
        ok("#414 an empty list is rejected", !groth::verify(good, {}));
    }

    std::cout << "\nproofs saved before\n";
    {
        // Made by the code as of d0d8776.
        const std::vector<Commitment> C = {
            commitment("d09ceeee1e21f8d28dc333abe55fdf85698ef2c081ceba4fe856ca0b0cff3016"),
            commitment("dcad62c1a8d3a06ce6e8db81d471128031f318d32801ec1c4ad066f3adfdc306"),
            commitment("c2eaa9c914a2114a464c40a92b9a6c9e3ec4eb3a08a28a44515e801319ceb364")
        };

        groth::ZeroProof z;
        z.C_l = { commitment("2e2dd86d57adc1b34dcf85bf39e7c4bd21fd50ff796cb0cf105354e12a481331"),
                  commitment("10a15ba7cf88419f75df4316bb67fcf63ecbf5ffc0ad0204d4e39207dbf5d722") };
        z.C_a = { commitment("36360ed82dcc4087d7b01979b7f03e873fe156c74d84d5683fe3f3022c29f438"),
                  commitment("44f29d6d46fa36f370bfa4bcfa5229de18c0d884025921127834b5538b7c564b") };
        z.C_b = { commitment("e6ce9c6b489c25b612a17285c632b3ba5af6e50ec32fdeb739a11634c8adbd6a"),
                  commitment("32eea94779e8e1d32350e86fd765fce7b487da1cceca806b86546c8b2483ef20") };
        z.C_d = { point("408ccb7764e238729a9bdf44b804847cfe60eaf2f683e765a71794e1f1f79901"),
                  point("1cfa7274f0a336a3459d6f310ca30acd9c62f38777ddbb8e715d1c056779a876") };
        z.f = { scalar("f685a7988b080c52f79940202409991f0fb70e642c3344fba9a2413bf5d73e04"),
                  scalar("245a3d60c0065eb4aa6ac50196b5d00795defb01645f4d00afad771f999e3505") };
        z.z_a = { scalar("423cc08fa7761dc25e034b1f551c3f03b6d0501a38c7476e1a146e9565601c02"),
                  scalar("fd8060e86890532b757d96bdaec9017132d922d4fae2985987e85508cef3b409") };
        z.z_b = { scalar("7735de723c8a5d90cc6ea31f5d7f732b25242d03632a0caebfdc7d234df66b08"),
                  scalar("f1e7a441a2300142eb3bc6cf8d9a5567248503f4f0d23a4ca475c47ef8b5ea0d") };
        z.z_d = scalar("d648ec8be50656c83ab1f74e7f0803521cc99436ea3e5de3d5add3d28d6ee805");

        ok("a saved ZeroProof still verifies", groth::verify(z, C));

        const groth::BinaryProof b = {
            commitment("f006c7ea4b1c1e892a67b58828b983b50dc150a3d3eb23ddc8560b9b7355a462"),
            commitment("d4e529a63bde33d9363a7164603ba2771a705e893516bccb801948d08c610f42"),
            scalar("b0db261b28545441b13ef27db0708461f8af42036f882903b0299c9c125c5d0e"),
            scalar("d4126cbfe7633460d5ca8babe35a196b368a247493e451e4711c649486a9010d"),
            scalar("8010ea83240c63ce8a0fc1b2edead3fbbe8cd743a73cc9c45015af38de3e7b03")
        };

        ok("a saved BinaryProof still verifies",
           groth::verify(b, commitment("6a950be5b768911fec3ec6c858432d61d57931a01a729abf5d0e3fd96423f613")));
    }

    // What the saved proofs above cover, and what they do not.  prove() and
    // verify() share challenge(), so they agree whatever goes into it; a proof
    // made earlier stops verifying if anything is left out of it, or the order
    // changes.  That shows the challenge has not changed, not that it was right
    // to begin with: that is argued in groth.hh.  A deliberate change to the
    // challenge needs new saved proofs.
    //
    // Deliberately not tested here: the timing of prove()/verify().  The old test printed both; a
    // number with nothing to compare it against is not an assertion, and
    // asserting one would key on the host's load rather than on this code.

    std::cout << "\n" << (failures ? "FAILED" : "PASSED") << ": " << failures
              << " failure(s)\n";

    return failures ? 1 : 0;
}
