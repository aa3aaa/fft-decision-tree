// fcp_slot (bench/slot.hpp, bench/part.hpp): the plan list and its checks, the candidates and the
// twin, the rows, void rules (b) and (c), the ledger's parts, the arguments, the driver on a fake
// clock, and E0's and T0's parts on it. Nothing here times anything: plans are lowered, and run
// only by one part's real section 4 check, untimed. Every length is a train length of the builtin
// table, or a test or unlisted one for a refusal.
#include "slot.hpp"

#include "part.hpp"
#include "plan_accuracy.hpp"
#include "slot_fake.hpp"
#include "slot_list.hpp"
#include "vdsp.hpp"

#include "digest.hpp"
#include "plan_space.hpp"
#include "sha256.hpp"

#include "b3m.hpp"
#include "b4.hpp"
#include "fcp/plan.hpp"
#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::slot;
using namespace fcp::test::slot_fake;

// ---- Slots and the digest -----------------------------------------------------------------------

TEST(SlotNames, SlotsBuildsAndKinds)
{
    const std::vector<std::string> names{"S1", "S2", "S3", "E1", "E2", "E3",
                                         "T1", "T2", "T3", "E0", "T0"};
    for (const std::string &s : names) {
        slot_id id{};
        ASSERT_TRUE(parse_slot(s, id)) << s;
        EXPECT_EQ(name_of(id), s);
        EXPECT_EQ(build_of(id), s[1] == '2' ? 2 : 1) << s;
        EXPECT_EQ(is_gate(id), s[0] == 'S') << s;
        EXPECT_EQ(is_part(id), s[1] == '0') << s;
    }
    slot_id id{};
    for (const char *bad : {"S0", "E4", "S4", "s1", "e0", "", "S"}) {
        EXPECT_FALSE(parse_slot(bad, id)) << bad;
    }
}

TEST(SlotDigest, MatchesTheTestsOwnSha256)
{
    auto bytes = [](const std::string &s) { return std::vector<std::uint8_t>(s.begin(), s.end()); };
    // FIPS 180-4's examples.
    EXPECT_EQ(sha256_hex(bytes("abc")),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(sha256_hex(bytes("")),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    EXPECT_EQ(sha256_hex(bytes(two)), test::sha256_hex(bytes(two)));
    for (const std::uint64_t n : train_from(10, 3)) {
        const std::vector<std::uint8_t> blob =
            format::serialize(planner::lower(planner::b1prime_tree(n).chosen, false, false));
        EXPECT_EQ(sha256_hex(blob), test::sha256_hex(blob)) << n;
    }
    // A file, read in chunks: larger than one chunk.
    char name[] = "/tmp/fcp_slot_test_XXXXXX";
    const int fd = mkstemp(name);
    ASSERT_GE(fd, 0);
    std::vector<std::uint8_t> big(200000);
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<std::uint8_t>(i * 7 + 3);
    }
    ASSERT_EQ(write(fd, big.data(), big.size()), static_cast<ssize_t>(big.size()));
    close(fd);
    std::string hex, why;
    EXPECT_TRUE(sha256_file(name, hex, why)) << why;
    EXPECT_EQ(hex, test::sha256_hex(big));
    std::remove(name);
    EXPECT_FALSE(sha256_file(name, hex, why));
    EXPECT_NE(why.find("cannot open"), std::string::npos);
}

// ---- The plan list ------------------------------------------------------------------------------

TEST(SlotList, ReadsAndChecksAList)
{
    const std::vector<list_row> rows = two_lengths(false);
    std::istringstream in(text_of(rows) + "\n# the end\n");
    const std::vector<list_row> back = read_list(in);
    ASSERT_EQ(back.size(), rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        EXPECT_EQ(back[i].n, rows[i].n);
        EXPECT_EQ(back[i].role, rows[i].role);
        EXPECT_EQ(back[i].tree, rows[i].tree);
        EXPECT_EQ(back[i].sha256, rows[i].sha256);
    }
    EXPECT_EQ(check_list(table(), slot_id::e1, mode::rehearsal, back), "");
    EXPECT_EQ(check_list(table(), slot_id::s1, mode::rehearsal, two_lengths(true)), "");
    EXPECT_EQ(by_length(back).size(), 2u);
}

TEST(SlotList, RefusesMalformedLines)
{
    const std::string h = "n\trole\ttree\tsha256\n";
    const std::string sha(64, 'a');
    auto refused = [](const std::string &text) {
        std::istringstream in(text);
        EXPECT_THROW(read_list(in), std::invalid_argument) << text;
    };
    refused("");
    refused("n\trole\ttree\n");
    refused(h + "12\tb2_1\tdirect 12\n");
    refused(h + "12\tb2_1\tdirect 12\t" + sha + "\textra\n");
    refused(h + "1234567890\tb2_1\tdirect 2\t" + sha + "\n");
    refused(h + "-12\tb2_1\tdirect 2\t" + sha + "\n");
    refused(h + "12\tb2_4\tdirect 2\t" + sha + "\n");
    refused(h + "12\tb2\tdirect 2\t" + sha + "\n");
    refused(h + "12\taudit_64\tdirect 2\t" + sha + "\n");
    refused(h + "12\taudit_7\tdirect 2\t" + sha + "\n");
    refused(h + "12\ttwin\tdirect 2\t" + sha + "\n");
    refused(h + "12\tb2_1\t\t" + sha + "\n");
    refused(h + "12\tb2_1\tdirect 2\t" + std::string(64, 'A') + "\n");
    refused(h + "12\tb2_1\tdirect 2\t" + std::string(63, 'a') + "\n");
    for (const char *role : {"b0", "b1", "b1prime", "b1fit_3", "b2_2", "b2minus", "b3m", "b4",
                             "audit_00", "audit_63", "vdsp"}) {
        EXPECT_TRUE(role_ok(role)) << role;
    }
}

TEST(SlotList, ChecksEveryLineBeforeAnything)
{
    const std::vector<list_row> good = two_lengths(false);
    auto why = [](slot_id s, const std::vector<list_row> &v, mode m = mode::rehearsal) {
        return check_list(table(), s, m, v);
    };
    EXPECT_NE(why(slot_id::e1, {}), "");
    EXPECT_NE(why(slot_id::e1, good, mode::eval).find("not a test-A length"), std::string::npos);

    std::vector<list_row> v = good;
    v[3].sha256 = std::string(64, '0');
    EXPECT_NE(why(slot_id::e1, v).find("SHA-256"), std::string::npos);

    v = good;
    v.push_back(v[0]); // b1fit_1 of the first length again
    EXPECT_NE(why(slot_id::e1, v).find("twice"), std::string::npos);

    // An S slot times the six gate roles only.
    v = two_lengths(true);
    v.push_back(row_of("b0", plan_k(v[0].n, 4)));
    EXPECT_NE(why(slot_id::s2, v).find("b1fit_1..3"), std::string::npos);

    // A length that is not a train length, refused before it is lowered.
    v = good;
    const std::uint64_t u = first_unlisted(10);
    v.push_back({u, "b2_1", "direct " + std::to_string(u), std::string(64, 'a')});
    EXPECT_NE(why(slot_id::e1, v).find("not a train length"), std::string::npos);

    // A tree of another length, a tree that does not parse, a plan without a SHA-256.
    v = good;
    v[0].tree = good.back().tree;
    EXPECT_NE(why(slot_id::e1, v), "");
    v = good;
    v[0].tree = "not a tree";
    EXPECT_NE(why(slot_id::e1, v), "");
    v = good;
    v[0].sha256 = "-";
    EXPECT_NE(why(slot_id::e1, v).find("needs its blob"), std::string::npos);
}

TEST(SlotList, AnEvalSlotTimesEveryLengthOfItsSetInFull)
{
    ASSERT_TRUE(made_up().ok());
    const std::vector<std::uint64_t> n = train_from(10, 3);
    auto why = [](slot_id s, const std::vector<list_row> &v, const drop_set &drops = {}) {
        return check_list(made_up(), s, mode::eval, v, drops);
    };
    auto has = [](const std::string &got, const std::string &want) {
        EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
    };
    auto without = [](std::vector<list_row> v, std::uint64_t at_n, const std::string &role) {
        std::erase_if(
            v, [&](const list_row &x) { return x.n == at_n && (role.empty() || x.role == role); });
        return v;
    };
    const std::vector<list_row> gate = two_lengths(true);
    for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
        EXPECT_EQ(why(s, gate), "");
    }
    // The other way round: a rehearsal does not take them, and T's length is not S's or E's.
    has(check_list(made_up(), slot_id::s1, mode::rehearsal, gate), "not a train length");
    has(why(slot_id::s1, gate_rows(n[2])), "not a test-A length");
    has(why(slot_id::s1, {row_of("b2_1", plan_k(aa::kSentinelN, 0))}), "not a test-A length");
    // Every role of every length, but for what the accuracy file leaves out.
    for (const char *role : {"b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3"}) {
        const std::vector<list_row> v = without(gate, n[1], role);
        has(why(slot_id::s1, v), "n = " + std::to_string(n[1]) + " has no " + role);
        EXPECT_EQ(why(slot_id::s1, v, {{n[1], role}}), "");
        has(why(slot_id::s1, v, {{n[0], role}}), "leaves it out"); // n[0]'s line is still listed
    }
    has(why(slot_id::s1, without(gate, n[0], "")), "n = " + std::to_string(n[0]) + " has no");

    std::vector<list_row> e = full_rows(n[0]);
    for (const list_row &x : full_rows(n[1])) {
        e.push_back(x);
    }
    EXPECT_EQ(why(slot_id::e1, e), "");
    for (const char *role : {"b0", "b1", "b1prime", "b2minus", "b2_3", "audit_00", "audit_63"}) {
        has(why(slot_id::e3, without(e, n[0], role)), std::string("has no ") + role);
    }
    e.push_back(row_of("b3m", plan_k(n[0], 2))); // where E0 had a valid part
    EXPECT_EQ(why(slot_id::e1, e), "");
    const std::vector<list_row> t = full_rows(n[2]);
    for (const slot_id s : {slot_id::t1, slot_id::t2, slot_id::t3}) {
        EXPECT_EQ(why(s, t), "");
        has(why(s, e), "not a test-B length");
    }
    has(why(slot_id::e1, t), "not a test-A length");
}

TEST(SlotList, AnEvalSlotNeedsVdspWhereItHasAnEntryPoint)
{
    // A length vDSP takes, as the only test-A length of a table of its own.
    std::uint64_t n = 0;
    for (const std::uint64_t x : train_from(16, 60)) {
        if (vdsp::accepts(x, vdsp::entry::dft)) {
            n = x;
            break;
        }
    }
    ASSERT_NE(n, 0u);
    const length_table t = length_table::parse("n\tclass\tsplit\toctave\n" + std::to_string(n) +
                                               "\tsmooth\ttestA\t5\n");
    ASSERT_TRUE(t.ok());
    std::vector<list_row> v = full_rows(n);
    ASSERT_EQ(v.back().role, "vdsp");
    EXPECT_EQ(check_list(t, slot_id::e1, mode::eval, v), "");
    v.pop_back();
    EXPECT_NE(check_list(t, slot_id::e1, mode::eval, v).find("has no vdsp"), std::string::npos);
}

TEST(SlotList, VdspLinesOutsideTheGateOnly)
{
    const std::uint64_t n = 1024; // a train power of two that vDSP takes
    ASSERT_EQ(table().of(n), split::train);
    std::vector<list_row> v = gate_rows(n);
    v.push_back({n, "vdsp", "vdsp:fft", "-"});
    EXPECT_EQ(check_list(table(), slot_id::e2, mode::rehearsal, v), "");
    EXPECT_NE(check_list(table(), slot_id::s1, mode::rehearsal, v), "");
    v.back().tree = "vdsp:dft";
    EXPECT_EQ(check_list(table(), slot_id::t3, mode::rehearsal, v), "");
    v.back().sha256 = std::string(64, 'a');
    EXPECT_NE(check_list(table(), slot_id::e1, mode::rehearsal, v).find("no plan bytes"),
              std::string::npos);
    v.back() = {n, "vdsp", "vdsp:fast", "-"};
    EXPECT_NE(check_list(table(), slot_id::e1, mode::rehearsal, v), "");
    EXPECT_THROW(blob_of({n, "vdsp", "vdsp:fft", "-"}), std::invalid_argument);
}

TEST(SlotList, TheNullControlTimesB2AndASecondCopyOfEach)
{
    const std::vector<std::uint64_t> n = train_from(10, 2);
    std::vector<list_row> good = null_rows(n[0]);
    for (const list_row &r : null_rows(n[1])) {
        good.push_back(r);
    }
    std::istringstream in(text_of(good));
    EXPECT_EQ(read_list(in).size(), good.size());
    EXPECT_TRUE(is_null_control(good));
    EXPECT_FALSE(is_null_control(two_lengths(true)));
    EXPECT_FALSE(role_ok("copy_0"));
    EXPECT_FALSE(role_ok("copy_4"));
    EXPECT_FALSE(gate_role("copy_1"));
    EXPECT_EQ(played_role("copy_2"), "b1fit_2");
    EXPECT_EQ(played_role("b2_2"), "b2_2");

    auto why = [](const std::vector<list_row> &v, slot_id s = slot_id::s1) {
        return check_list(table(), s, mode::rehearsal, v);
    };
    auto has = [](const std::string &got, const std::string &want) {
        EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
    };
    EXPECT_EQ(why(good), "");
    // One session, S1's, on train lengths.
    for (const slot_id s : {slot_id::s2, slot_id::s3, slot_id::e1, slot_id::t1}) {
        has(why(good, s), "a rehearsal of S1");
    }
    has(check_list(made_up(), slot_id::s1, mode::eval, good), "a rehearsal of S1");
    // Every copy beside its b2_f, with its plan, and nothing else.
    for (std::size_t i = 0; i < good.size(); ++i) {
        std::vector<list_row> v = good;
        v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
        has(why(v), "n = " + std::to_string(good[i].n) + " has no " + good[i].role);
    }
    std::vector<list_row> v = good;
    v[3] = row_of("copy_1", plan_k(n[0], 2));
    has(why(v), "copy_1's plan is not b2_1's");
    for (const char *role : {"b1fit_1", "b0", "b2minus", "audit_00"}) {
        v = good;
        v.push_back(row_of(role, plan_k(n[0], 1)));
        has(why(v), "b2_1..3 and copy_1..3 only");
    }
}

// ---- Candidates ---------------------------------------------------------------------------------

TEST(SlotCandidates, ANullControlsCopyIsNeverShared)
{
    // b2_1 and b2_2 are one plan, as in a slot: one candidate. Their copies are two more, and the
    // twin a third.
    const std::uint64_t n = train_from(10, 1)[0];
    const std::vector<candidate_spec> c = candidates_of(null_rows(n));
    std::map<std::string, candidate_spec> by_key;
    for (const candidate_spec &s : c) {
        by_key[s.key] = s;
    }
    ASSERT_EQ(c.size(), 6u);
    ASSERT_EQ(by_key.size(), 6u);
    const std::string b = sha_of(plan_k(n, 1)), d = sha_of(plan_k(n, 2));
    EXPECT_EQ(by_key[b].roles, (std::vector<std::string>{"b2_1", "b2_2"}));
    EXPECT_EQ(by_key[d].roles, (std::vector<std::string>{"b2_3"}));
    for (const auto &[copy, sha] :
         std::map<std::string, std::string>{{"copy_1", b}, {"copy_2", b}, {"copy_3", d}}) {
        EXPECT_EQ(by_key[copy].roles, (std::vector<std::string>{copy}));
        EXPECT_EQ(by_key[copy].sha256, sha);
        EXPECT_EQ(by_key[copy].tree, by_key[sha].tree);
    }
    EXPECT_EQ(c.back().key, kTwinKey);
}

TEST(SlotCandidates, SharedBytesShareOneCandidateAndTheTwinComesLast)
{
    const std::uint64_t n = train_from(10, 1)[0];
    std::vector<list_row> rows = eval_rows(n);
    rows.push_back({n, "vdsp", "vdsp:dft", "-"});
    const std::vector<candidate_spec> c = candidates_of(rows);
    // a (b1fit_1..3, b1prime), b (b2_1, b2_2), c (b2_3, audit_63), d (audit_00), vdsp, twin.
    ASSERT_EQ(c.size(), 6u);
    for (std::size_t i = 0; i + 2 < c.size(); ++i) {
        EXPECT_LT(c[i].key, c[i + 1].key);
        EXPECT_EQ(c[i].key.size(), 64u);
    }
    EXPECT_EQ(c[4].key, kVdspKey);
    EXPECT_EQ(c[5].key, kTwinKey);
    EXPECT_TRUE(c[5].roles.empty());
    EXPECT_EQ(c[5].tree, planner::to_text(plan_k(n, 1))); // b2_1's
    std::map<std::string, std::vector<std::string>> roles;
    for (const candidate_spec &s : c) {
        roles[s.key] = s.roles;
    }
    EXPECT_EQ(roles[sha_of(plan_k(n, 0))],
              (std::vector<std::string>{"b1fit_1", "b1fit_2", "b1fit_3", "b1prime"}));
    EXPECT_EQ(roles[sha_of(plan_k(n, 1))], (std::vector<std::string>{"b2_1", "b2_2"}));
    EXPECT_EQ(roles[sha_of(plan_k(n, 2))], (std::vector<std::string>{"b2_3", "audit_63"}));
    // The order does not depend on the list's.
    std::vector<list_row> reversed(rows.rbegin(), rows.rend());
    const std::vector<candidate_spec> c2 = candidates_of(reversed);
    ASSERT_EQ(c2.size(), c.size());
    for (std::size_t i = 0; i < c.size(); ++i) {
        EXPECT_EQ(c2[i].key, c[i].key);
    }
    // No b2_1, no twin.
    std::vector<list_row> no_b2;
    for (const list_row &r : rows) {
        if (r.role != "b2_1") {
            no_b2.push_back(r);
        }
    }
    EXPECT_NE(candidates_of(no_b2).back().key, kTwinKey);
}

// ---- Rows and the void rules --------------------------------------------------------------------

cell_row cell_of(std::uint64_t n, const std::string &key, std::vector<std::string> roles,
                 bool missing, double T = 1000.0)
{
    cell_row c;
    c.spec = {n, key, std::move(roles), "", key};
    c.m = 64;
    c.missing = missing;
    if (!missing) {
        c.T = T;
        c.ns.assign(kRounds, T);
        c.ns[0] = T + 0.25;
    }
    return c;
}

TEST(SlotRows, TimesAndGateTimes)
{
    const std::uint64_t n = train_from(10, 1)[0];
    EXPECT_NE(class_of(n), "");
    EXPECT_EQ(class_of(first_unlisted(10)), "");
    EXPECT_EQ(class_of(1024), "pow2");
    const std::string h = times_header();
    EXPECT_EQ(h.substr(0, 20), "n\tsession\tkey\tt01\tt0");
    EXPECT_EQ(h.substr(h.size() - 4), "\tt31");
    const cell_row a = cell_of(n, std::string(64, 'a'), {"b1fit_1", "b2_1"}, false, 1500.5);
    const std::string line = times_line(slot_id::e2, a);
    EXPECT_EQ(line.substr(0, std::to_string(n).size() + 4), std::to_string(n) + "\tE2\t");
    EXPECT_NE(line.find("\t1500.75\t1500.5\t"), std::string::npos);
    EXPECT_EQ(std::count(line.begin(), line.end(), '\t'), 2 + kRounds);
    const cell_row miss = cell_of(n, kTwinKey, {}, true);
    const std::string ml = times_line(slot_id::t1, miss);
    EXPECT_EQ(std::count(ml.begin(), ml.end(), 'N'), kRounds);

    EXPECT_EQ(gate_times_header(),
              "n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin");
    // b1fit_1 and b2_1 share a's T; b2_3 is missing; the rest are not listed.
    const std::vector<cell_row> cells{a, cell_of(n, std::string(64, 'c'), {"b2_3"}, true),
                                      cell_of(n, kTwinKey, {}, false, 1499.0)};
    EXPECT_EQ(gate_times_line(slot_id::s3, n, cells),
              std::to_string(n) + "\t" + class_of(n) +
                  "\tS3\t1500.5\tNA\tNA\t1500.5\tNA\tNA\t1499");
}

TEST(SlotVoid, MissingForTheGateOrForG)
{
    const std::uint64_t n = 1024;
    const std::string a(64, 'a'), b(64, 'b');
    auto cells = [&](bool a_missing, bool b_missing, bool twin_missing) {
        return std::vector<cell_row>{cell_of(n, a, {"b1fit_2", "b1prime"}, a_missing),
                                     cell_of(n, b, {"b2_1", "b2_3"}, b_missing),
                                     cell_of(n, kTwinKey, {}, twin_missing)};
    };
    EXPECT_FALSE(length_missing(slot_id::s1, cells(false, false, false)));
    EXPECT_TRUE(length_missing(slot_id::s1, cells(true, false, false))); // b1fit_2
    EXPECT_TRUE(length_missing(slot_id::s1, cells(false, false, true)));
    // For G only b1fit_1, b2_1 and the twin count.
    EXPECT_FALSE(length_missing(slot_id::e1, cells(true, false, false)));
    EXPECT_TRUE(length_missing(slot_id::e1, cells(false, true, false)));
    EXPECT_TRUE(length_missing(slot_id::t2, cells(false, false, true)));
    // A missing audit plan is not.
    EXPECT_FALSE(length_missing(slot_id::e3, {cell_of(n, a, {"audit_05"}, true)}));
}

TEST(SlotRows, ANullControlsCopyPlaysB1fit)
{
    const std::uint64_t n = 1024;
    const std::string b(64, 'b');
    auto cells = [&](bool copy_missing) {
        return std::vector<cell_row>{cell_of(n, b, {"b2_1", "b2_2", "b2_3"}, false, 1500.5),
                                     cell_of(n, "copy_1", {"copy_1"}, false, 1501.0),
                                     cell_of(n, "copy_2", {"copy_2"}, copy_missing, 1502.0),
                                     cell_of(n, "copy_3", {"copy_3"}, false, 1503.0),
                                     cell_of(n, kTwinKey, {}, false, 1499.0)};
    };
    EXPECT_EQ(gate_times_line(slot_id::s1, n, cells(false)),
              "1024\tpow2\tS1\t1501\t1502\t1503\t1500.5\t1500.5\t1500.5\t1499");
    EXPECT_FALSE(length_missing(slot_id::s1, cells(false)));
    EXPECT_TRUE(length_missing(slot_id::s1, cells(true)));
}

TEST(SlotVoid, TheThresholdsAreStrict)
{
    // 20 lengths, 5 per band, each a train or unlisted length; void_c when more than 2 are
    // missing, or more than 1 of a band of 5 (2 of 5 is 40%, more than 25%; 1 of 5 is 20%).
    const std::array<std::uint64_t, 4> base{24, 512, 8192, 131072};
    std::array<std::vector<std::uint64_t>, 4> ns;
    for (std::size_t b = 0; b < 4; ++b) {
        for (std::uint64_t n = base[b]; ns[b].size() < 5; ++n) {
            const split sp = table().of(n);
            if (sp == split::train || sp == split::unlisted) {
                ns[b].push_back(n);
            }
        }
        ASSERT_EQ(band_of(ns[b].back()), static_cast<int>(b));
    }
    auto attempt = [&](const std::vector<int> &missing_per_band) {
        std::vector<cell_row> cells;
        for (std::size_t b = 0; b < 4; ++b) {
            for (int k = 0; k < 5; ++k) {
                cells.push_back(cell_of(ns[b][static_cast<std::size_t>(k)], kTwinKey, {},
                                        k < missing_per_band[b]));
            }
        }
        return cells;
    };
    void_check v = judge(slot_id::e1, attempt({1, 1, 0, 0}), 20, 1000, 100, true, false);
    ASSERT_TRUE(v.judged);
    EXPECT_FALSE(v.b); // exactly 10%
    EXPECT_FALSE(v.c); // 2 of 20 is 10%; 1 of 5 per band is 20%
    EXPECT_EQ(v.missing, 2);
    EXPECT_EQ(v.band_missing[0], 1);
    v = judge(slot_id::e1, attempt({1, 1, 0, 0}), 20, 1000, 101, true, false);
    EXPECT_TRUE(v.b);
    v = judge(slot_id::e1, attempt({1, 1, 1, 0}), 20, 1000, 0, true, false);
    EXPECT_TRUE(v.c); // 3 of 20
    v = judge(slot_id::e1, attempt({0, 2, 0, 0}), 20, 1000, 0, true, false);
    EXPECT_TRUE(v.c); // 2 of 20 overall, but 2 of 5 in one band
    // Not judged: stopped early, smoke, or a length that never ran.
    EXPECT_FALSE(judge(slot_id::e1, attempt({0, 0, 0, 0}), 20, 1000, 0, false, false).judged);
    EXPECT_FALSE(judge(slot_id::e1, attempt({0, 0, 0, 0}), 20, 1000, 0, true, true).judged);
    EXPECT_FALSE(judge(slot_id::e1, attempt({0, 0, 0, 0}), 21, 1000, 0, true, false).judged);
    const aa::key_values lines = void_lines(v);
    EXPECT_EQ(lines.back(), (std::pair<std::string, std::string>{"void_b_or_c", "1"}));
    // (b) and (c) as §3 is written, from the first tries. The batches that did not run could have
    // gone either way, so (b) can be unknown.
    using answer = void_check::written_check::answer;
    auto written = [&](int logical, int flagged, int not_run,
                       const std::vector<std::uint64_t> &lost, bool complete = true) {
        const std::vector<cell_row> cells = attempt({0, 0, 0, 0});
        void_check w = judge(slot_id::e1, cells, 20, 5000, 0, complete, false);
        std::vector<try_row> tries;
        for (const std::uint64_t n : lost) {
            try_row t;
            t.n = n;
            t.lost = true;
            tries.push_back(t);
            t.attempt = 1;
            t.lost = false;
            tries.push_back(t);
        }
        void_check::written_check first;
        first.logical_batches = logical;
        first.still_flagged = flagged;
        first.not_run = not_run;
        judge_as_written(w, slot_id::e1, cells, tries, first);
        EXPECT_FALSE(w.b || w.c); // the verdict in force stays its own
        return w;
    };
    void_check w = written(900, 50, 100, {ns[0][0], ns[1][0]});
    EXPECT_EQ(w.written.b, answer::unknown); // 5% if all would have passed, 15% if none
    EXPECT_DOUBLE_EQ(w.written.share_min, 0.05);
    EXPECT_DOUBLE_EQ(w.written.share_max, 0.15);
    EXPECT_EQ(w.written.missing, 2);
    EXPECT_FALSE(w.written.c);
    w = written(900, 50, 50, {ns[0][0], ns[0][1]});
    EXPECT_EQ(w.written.b, answer::unknown);                   // at most 100 of 950, just over 10%
    EXPECT_TRUE(w.written.c);                                  // 2 of 5 in one band
    EXPECT_EQ(written(950, 50, 50, {}).written.b, answer::no); // at most exactly 10%
    EXPECT_EQ(written(900, 101, 100, {}).written.b, answer::yes);
    EXPECT_EQ(value_of(void_lines(w), "written_void_b"), "unknown");
    EXPECT_EQ(value_of(void_lines(w), "written_void_c"), "1");
    EXPECT_EQ(value_of(void_lines(w), "void_b_or_c"), "0");
    EXPECT_EQ(value_of(void_lines(written(900, 0, 0, {}, false)), "written_void_b"), "NA");
    EXPECT_EQ(band_of(255), 0);
    EXPECT_EQ(band_of(256), 1);
    EXPECT_EQ(band_of(65535), 2);
    EXPECT_EQ(band_of(1u << 20), 3);
}

TEST(SlotLedger, PartsStayBelowTheCap)
{
    EXPECT_EQ(ledger_name(1024, 2), "ledger-1024-2.tsv");
    ledger_parts p(10, 100);   // a 10-byte header, files below 100 bytes
    EXPECT_EQ(p.place(40), 1); // 50
    EXPECT_EQ(p.place(49), 1); // 99, still below 100
    EXPECT_EQ(p.bytes(), 99u);
    EXPECT_EQ(p.place(1), 2); // 100 would not be below: a new part, 11
    EXPECT_EQ(p.bytes(), 11u);
    EXPECT_EQ(p.place(89), 3); // 100 again
    EXPECT_THROW(p.place(90), std::length_error);
    ledger_parts q(10);
    EXPECT_EQ(q.place(1000), 1);
}

TEST(SlotArgs, ParsesAndRefuses)
{
    auto parse = [](std::vector<std::string> args, options &o, std::string &why) {
        return parse_args(args, o, why);
    };
    options o;
    std::string why;
    ASSERT_EQ(parse({"--rehearsal", "--slot", "E2", "--attempt", "7", "--list", "l.tsv", "--out",
                     "out", "--max-load15", "1.5"},
                    o, why),
              command::run)
        << why;
    EXPECT_EQ(o.slot, slot_id::e2);
    EXPECT_EQ(o.attempt, 7);
    EXPECT_DOUBLE_EQ(o.max_load15, 1.5);
    EXPECT_EQ(seed_of(o), 0x4643505345535331ULL + 7);
    EXPECT_EQ(session_of(o).rounds, kRounds);
    auto refused = [&](std::vector<std::string> args, const std::string &part) {
        options x;
        std::string w;
        EXPECT_EQ(parse(args, x, w), command::usage);
        EXPECT_NE(w.find(part), std::string::npos) << w;
    };
    const std::vector<std::string> base{"--slot", "S1", "--attempt", "1",
                                        "--list", "l",  "--out",     "o"};
    refused(base, "--rehearsal");
    auto with = [&](std::vector<std::string> extra) {
        std::vector<std::string> v = base;
        v.insert(v.end(), extra.begin(), extra.end());
        return v;
    };
    refused(with({"--rehearsal", "--eval"}), "one of --rehearsal and --eval");
    refused(with({"--eval"}), "only through the launcher");
    refused({"--rehearsal", "--slot", "E0", "--attempt", "1", "--list", "l", "--out", "o"}, "E0");
    refused({"--rehearsal", "--slot", "S1", "--attempt", "0", "--list", "l", "--out", "o"}, "1 to");
    refused({"--rehearsal", "--slot", "S1", "--list", "l", "--out", "o"}, "required");
    refused(with({"--rehearsal", "--max-load15", "-1"}), "above 0");
    refused(with({"--rehearsal", "--frobnicate"}), "unknown");
    refused(with({"--rehearsal", "--out"}), "needs a value");
    options s;
    ASSERT_EQ(parse(with({"--rehearsal", "--smoke"}), s, why), command::run);
    EXPECT_EQ(session_of(s).rounds, kSmokeRounds);
}

TEST(SlotArgs, TheLaunchersOptions)
{
    const std::string commit(40, 'a'), sha(64, 'b');
    options o;
    std::string why;
    ASSERT_EQ(parse_args({"--rehearsal", "--slot", "S1", "--attempt", "1", "--list", "l", "--out",
                          "o", "--commit", commit, "--launcher-sha256", sha, "--handshake",
                          "--heartbeat-fd", "3", "--watchdog-s", "600"},
                         o, why),
              command::run)
        << why;
    EXPECT_TRUE(o.handshake);
    EXPECT_EQ(o.commit, commit);
    EXPECT_EQ(o.launcher_sha256, sha);
    EXPECT_EQ(o.heartbeat_fd, 3);
    EXPECT_EQ(o.watchdog_s, 600);
    o.pid = 4242; // fcp_slot's main sets these
    o.ppid = 4241;
    aa::key_values kv;
    add_launcher_lines(kv, o);
    EXPECT_EQ(kv, (aa::key_values{{"commit", commit},
                                  {"launcher_sha256", sha},
                                  {"handshake", "1"},
                                  {"heartbeat_fd", "3"},
                                  {"watchdog_s", "600.000"},
                                  {"pid", "4242"},
                                  {"ppid", "4241"}}));
    options none;
    aa::key_values nv;
    add_launcher_lines(nv, none);
    EXPECT_EQ(nv, (aa::key_values{{"commit", "NA (no launcher)"},
                                  {"launcher_sha256", "NA (no launcher)"},
                                  {"handshake", "0"},
                                  {"heartbeat_fd", "none"},
                                  {"watchdog_s", "none"},
                                  {"pid", "NA"},
                                  {"ppid", "NA"}}));
    // A launcher's smoke gives its SHA-256 and no commit: it reads no git.
    options smoke;
    smoke.launcher_sha256 = sha;
    aa::key_values sv;
    add_launcher_lines(sv, smoke);
    EXPECT_EQ(sv.front(), (std::pair<std::string, std::string>{"commit", "NA (smoke: no git)"}));
    const std::vector<std::string> base{"--rehearsal", "--slot", "S1",    "--attempt", "1",
                                        "--list",      "l",      "--out", "o"};
    for (const auto &[opt, bad] : std::vector<std::pair<std::string, std::string>>{
             {"--commit", std::string(39, 'a')},
             {"--commit", std::string(40, 'A')},
             {"--launcher-sha256", std::string(64, 'g')},
             {"--launcher-sha256", commit}}) {
        std::vector<std::string> v = base;
        v.insert(v.end(), {opt, bad});
        options x;
        std::string w;
        EXPECT_EQ(parse_args(v, x, w), command::usage) << opt << " " << bad;
        EXPECT_NE(w.find("hex digits"), std::string::npos) << w;
    }
    for (const auto &[opt, bad] :
         std::vector<std::pair<std::string, std::string>>{{"--heartbeat-fd", "2"},
                                                          {"--heartbeat-fd", "-3"},
                                                          {"--heartbeat-fd", "1000"},
                                                          {"--heartbeat-fd", ""},
                                                          {"--watchdog-s", "0"},
                                                          {"--watchdog-s", "x"},
                                                          {"--watchdog-s", "inf"}}) {
        std::vector<std::string> v = base;
        v.insert(v.end(), {opt, bad});
        options x;
        std::string w;
        EXPECT_EQ(parse_args(v, x, w), command::usage) << opt << " " << bad;
        EXPECT_NE(w.find(opt), std::string::npos) << w;
    }
}

TEST(SlotArgs, TheHandshakeWaitsForThePush)
{
    auto run = [](const std::string &reply, std::string &said, std::string &why) {
        std::FILE *in = std::tmpfile();
        std::fputs(reply.c_str(), in);
        std::rewind(in);
        char *buf = nullptr;
        std::size_t size = 0;
        std::FILE *out = open_memstream(&buf, &size);
        const bool ok = await_push(in, out, why);
        std::fclose(in);
        std::fclose(out);
        said.assign(buf, size);
        std::free(buf);
        return ok;
    };
    std::string said, why;
    EXPECT_TRUE(run("pushed\n", said, why)) << why;
    EXPECT_EQ(said, std::string(kStartReadyLine) + "\n");
    EXPECT_TRUE(run("pushed\r\n", said, why)) << why;
    EXPECT_FALSE(run("stop\n", said, why));
    EXPECT_EQ(why, "the launcher did not push the start record (stop)");
    EXPECT_FALSE(run("pushed later\n", said, why));
    EXPECT_FALSE(run("", said, why));
    EXPECT_EQ(why, "the launcher gave no reply to the start record");
}

TEST(SlotArgs, EvalModeIsTheLaunchers)
{
    const std::vector<std::string> good{"--eval",
                                        "--slot",
                                        "T2",
                                        "--attempt",
                                        "9",
                                        "--list",
                                        "l",
                                        "--out",
                                        "o",
                                        "--handshake",
                                        "--commit",
                                        std::string(40, 'a'),
                                        "--launcher-sha256",
                                        std::string(64, 'd'),
                                        "--heartbeat-fd",
                                        "3",
                                        "--watchdog-s",
                                        "900",
                                        "--b2_1",
                                        "b1",
                                        "--b2_2",
                                        "b2",
                                        "--b2_3",
                                        "b3",
                                        "--b1fit_1",
                                        "f1",
                                        "--b1fit_2",
                                        "f2",
                                        "--b1fit_3",
                                        "f3",
                                        "--accuracy",
                                        "acc"};
    options o;
    std::string why;
    ASSERT_EQ(parse_args(good, o, why), command::run) << why;
    EXPECT_TRUE(o.eval);
    EXPECT_EQ(mode_of(o), mode::eval);
    EXPECT_EQ(mode_name(o), "eval");
    EXPECT_EQ(input_files(o),
              (std::vector<std::pair<std::string, std::string>>{{"--b1fit_1", "f1"},
                                                                {"--b1fit_2", "f2"},
                                                                {"--b1fit_3", "f3"},
                                                                {"--b2_1", "b1"},
                                                                {"--b2_2", "b2"},
                                                                {"--b2_3", "b3"},
                                                                {"--accuracy", "acc"}}));
    // The preflight plans again with all six fits, and needs the file to check against.
    for (const std::string key :
         {"--b2_1", "--b2_2", "--b2_3", "--b1fit_1", "--b1fit_2", "--b1fit_3", "--accuracy"}) {
        std::vector<std::string> v = good;
        const auto it = std::find(v.begin(), v.end(), key);
        v.erase(it, it + 2);
        options x;
        EXPECT_EQ(parse_args(v, x, why), command::usage) << key;
        EXPECT_NE(why.find("it needs --b2_1..3, --b1fit_1..3 and --accuracy"), std::string::npos)
            << key << ": " << why;
    }
    // A rehearsal takes neither.
    for (const std::string key : {"--b2_1", "--b1fit_3", "--accuracy"}) {
        options x;
        EXPECT_EQ(parse_args({"--rehearsal", "--slot", "S1", "--attempt", "1", "--list", "l",
                              "--out", "o", key, "x"},
                             x, why),
                  command::usage)
            << key;
    }
    for (const std::string key :
         {"--handshake", "--commit", "--launcher-sha256", "--heartbeat-fd", "--watchdog-s"}) {
        std::vector<std::string> v = good;
        const auto it = std::find(v.begin(), v.end(), key);
        v.erase(it, it + (key == "--handshake" ? 1 : 2));
        options x;
        EXPECT_EQ(parse_args(v, x, why), command::usage) << key;
        EXPECT_NE(why.find("only through the launcher"), std::string::npos) << key << ": " << why;
    }
    std::vector<std::string> v = good;
    v.push_back("--smoke");
    options x;
    EXPECT_EQ(parse_args(v, x, why), command::usage);
    EXPECT_NE(why.find("no smoke in eval mode"), std::string::npos) << why;
    // A part takes the same, its length for the list.
    v = {"--eval", "--slot", "E0", "--attempt", "1", "--n", "64", "--out", "o"};
    v.insert(v.end(), good.begin() + 9, good.end());
    options y;
    EXPECT_EQ(parse_args(v, y, why), command::run) << why;
    EXPECT_EQ(y.accuracy, "acc");
}

TEST(SlotArgs, WhereOutputMayGo)
{
    options o;
    EXPECT_EQ(out_dir_refusal(o, "results/prereg/rehearsal-s1"), "");
    EXPECT_EQ(out_dir_refusal(o, "/tmp/x"), "");
    EXPECT_NE(out_dir_refusal(o, "results/raw/S1-1"), "");
    EXPECT_NE(out_dir_refusal(o, "./Results/RAW/S1-1"), "");
    EXPECT_NE(out_dir_refusal(o, "results/prereg/../raw/x"), "");
    EXPECT_NE(out_dir_refusal(o, ""), "");
    o.smoke = true;
    EXPECT_NE(out_dir_refusal(o, "results/dev/x"), "");
    EXPECT_EQ(out_dir_refusal(o, "/tmp/x"), "");
}

// ---- The driver on a fake clock -----------------------------------------------------------------

TEST(SlotSession, RefusesBeforeAnyHook)
{
    const std::vector<list_row> rows = two_lengths(true);
    auto refused = [&](options o, const std::vector<list_row> &r) {
        machine m;
        run_data d;
        const int exit = drive(m, o, d, r);
        EXPECT_TRUE(m.log.empty());
        return exit;
    };
    options o = rehearsal(slot_id::s1);
    o.rehearsal = false;
    EXPECT_EQ(refused(o, rows), 2);
    o = rehearsal(slot_id::s2);
    o.build = 1; // S2 runs build 2
    EXPECT_EQ(refused(o, rows), 2);
    o = rehearsal(slot_id::s1);
    o.release_native = false;
    EXPECT_EQ(refused(o, rows), 2);
    o = rehearsal(slot_id::s1);
    o.attempt = 0;
    EXPECT_EQ(refused(o, rows), 2);
    o = rehearsal(slot_id::s1);
    o.out = "results/raw/S1-1";
    EXPECT_EQ(refused(o, rows), 2);
    o.smoke = true;
    o.out = "results/dev/x";
    EXPECT_EQ(refused(o, rows), 2);
    EXPECT_EQ(refused(rehearsal(slot_id::s1), two_lengths(false)), 2); // b1prime in S1
    EXPECT_EQ(refused(rehearsal(slot_id::e1), {}), 2);
}

TEST(SlotSession, EvalModeRunsOnlyAsTheLauncherStartsIt)
{
    const std::vector<list_row> rows = two_lengths(true);
    auto run =
        [&](machine &m, const options &o, const std::vector<list_row> &list, run_data &d,
            const std::function<bool(const std::vector<list_row> &, drop_set &, std::string &)>
                &accuracy) {
            hooks h = fake_hooks(m);
            h.accuracy = accuracy;
            h.file_sha256 = [](const std::string &path, std::string &hex, std::string &) {
                hex = "sha256 of " + path;
                return true;
            };
            return run_slot(made_up(), o, list, "/Users/someone", m.t0, h, d);
        };
    const auto passes = [](const std::vector<list_row> &, drop_set &, std::string &) {
        return true;
    };
    auto refused = [&](const options &o, const std::vector<list_row> &list, const auto &accuracy) {
        machine m;
        run_data d;
        EXPECT_EQ(run(m, o, list, d, accuracy), 2);
        EXPECT_TRUE(m.log.empty()); // before any hook: nothing made, pushed or timed
        EXPECT_TRUE(m.ledger.empty());
    };
    const options good = eval_slot(slot_id::s1);
    // With no check against accuracy-model-v1.tsv, and with one that fails.
    refused(good, rows, nullptr);
    refused(good, rows, [](const std::vector<list_row> &, drop_set &, std::string &why) {
        why = "b2_1's plan of 10 is not the frozen one";
        return false;
    });
    refused(good, rows,
            [](const std::vector<list_row> &, drop_set &, std::string &) { return false; });
    // Not as the launcher starts it.
    for (int k = 0; k < 11; ++k) {
        options o = good;
        o.b2[1] = k == 8 ? "" : o.b2[1];
        o.b1fit[2] = k == 9 ? "" : o.b1fit[2];
        o.accuracy = k == 10 ? "" : o.accuracy;
        o.handshake = k != 0;
        o.commit = k == 1 ? "" : o.commit;
        o.launcher_sha256 = k == 2 ? "" : o.launcher_sha256;
        o.heartbeat_fd = k == 3 ? -1 : o.heartbeat_fd;
        o.watchdog_s = k == 4 ? 0 : o.watchdog_s;
        o.smoke = k == 5;
        o.rehearsal = k == 6;
        o.build = k == 7 ? 2 : o.build;
        refused(o, rows, passes);
    }
    // Not whole.
    std::vector<list_row> less = rows;
    less.pop_back();
    refused(good, less, passes);

    machine m;
    run_data d;
    ASSERT_EQ(run(m, good, rows, d, passes), 0);
    EXPECT_EQ(d.order.size(), 2u);
    EXPECT_EQ(machine::value(m.start, "mode"), "eval");
    EXPECT_EQ(machine::value(m.preflight, "mode"), "eval");
    EXPECT_EQ(machine::value(m.start, "slot"), "S1");
    EXPECT_EQ(machine::value(m.start, "length_rule"),
              "every test-A length of results/prereg/lengths.tsv (eval)");
    EXPECT_EQ(machine::value(m.start, "commit"), good.commit);
    EXPECT_EQ(machine::value(m.start, "b2_2"), "b2_2.txt");
    EXPECT_EQ(machine::value(m.start, "accuracy"), "~/accuracy.tsv");
    for (std::size_t f = 0; f < 3; ++f) { // each file's own
        const std::string k = "_" + std::to_string(f + 1) + "_sha256";
        EXPECT_EQ(machine::value(m.start, "b2" + k), "sha256 of " + good.b2[f]);
        EXPECT_EQ(machine::value(m.start, "b1fit" + k), "sha256 of " + good.b1fit[f]);
    }
    EXPECT_EQ(machine::value(m.start, "accuracy_sha256"), "sha256 of " + good.accuracy);
    EXPECT_TRUE(d.verdict.judged);
    for (const std::string &line : m.said) { // blind (§3): counts, and no time
        EXPECT_EQ(line.find(" ns"), std::string::npos) << line;
        EXPECT_EQ(line.find(" us"), std::string::npos) << line;
    }
    // A line the accuracy file leaves out is not missed, and the slot runs without it.
    machine m2;
    run_data d2;
    const list_row gone = rows.back();
    EXPECT_EQ(run(m2, good, less, d2,
                  [&](const std::vector<list_row> &, drop_set &drops, std::string &) {
                      drops.insert({gone.n, gone.role});
                      return true;
                  }),
              0);
}

TEST(SlotSession, StopsAtTheGatesWithNoAttempt)
{
    const std::vector<list_row> rows = two_lengths(true);
    auto run = [&](machine &m) {
        run_data d;
        return drive(m, rehearsal(slot_id::s1), d, rows);
    };
    {
        machine m;
        m.files_exist = true;
        EXPECT_EQ(run(m), 8);
        EXPECT_EQ(m.events("preflight"), 0);
    }
    {
        machine m;
        m.checks[0].ok = false;
        EXPECT_EQ(run(m), 6);
        EXPECT_EQ(m.events("create"), 0);
    }
    {
        machine m;
        m.qos_ok = false;
        EXPECT_EQ(run(m), 6);
        EXPECT_EQ(m.events("create"), 0);
    }
    {
        machine m;
        m.power_ok = false;
        EXPECT_EQ(run(m), 6);
        EXPECT_EQ(m.events("create"), 0);
    }
    // A failed preflight is logged, and starts no attempt: no start record, nothing timed.
    {
        machine m;
        m.sentinel_csw = true;
        EXPECT_EQ(run(m), 1);
        EXPECT_EQ(m.events("preflight_out"), 1);
        EXPECT_EQ(machine::value(m.preflight, "sentinel_preflight"), "FAIL a batch stayed flagged");
        EXPECT_EQ(m.events("start_out"), 0);
        EXPECT_TRUE(m.ledger.empty());
    }
    {
        machine m;
        m.f_sentinel = 4.2e9;
        EXPECT_EQ(run(m), 5);
        EXPECT_EQ(machine::value(m.preflight, "reference_guard"), "FAIL");
        EXPECT_EQ(m.events("start_out"), 0);
    }
    {
        machine m;
        m.preflight_out_ok = false;
        EXPECT_EQ(run(m), 3);
        EXPECT_EQ(m.events("start_out"), 0);
    }
    {
        machine m;
        m.start_out_ok = false;
        EXPECT_EQ(run(m), 3);
        EXPECT_EQ(m.events("push"), 0);
        EXPECT_TRUE(m.ledger.empty());
    }
    // The launcher's push fails: the start record exists, and nothing is timed.
    {
        machine m;
        m.push_ok = false;
        EXPECT_EQ(run(m), 4);
        EXPECT_EQ(m.events("start_out"), 1);
        EXPECT_TRUE(m.ledger.empty());
    }
}

TEST(SlotSession, TimesEveryCandidateOfAnEvalSlot)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    // The order of the steps: the preflight is logged, then the start record, then the push,
    // then the first length.
    const auto at = [&](const std::string &e) {
        return std::find(m.log.begin(), m.log.end(), e) - m.log.begin();
    };
    EXPECT_LT(at("hold_power"), at("create"));
    EXPECT_LT(at("preflight_out"), at("start_out"));
    EXPECT_LT(at("start_out"), at("push"));
    EXPECT_LT(at("push"), at("begin " + std::to_string(d.order[0])));
    // The start record.
    EXPECT_EQ(machine::value(m.start, "slot"), "E1");
    EXPECT_EQ(machine::value(m.start, "attempt"), "3");
    EXPECT_EQ(machine::value(m.start, "build"), "1");
    EXPECT_EQ(machine::value(m.start, "seed"), "0x4643505345535334");
    EXPECT_EQ(machine::value(m.start, "rounds"), "31");
    EXPECT_EQ(machine::value(m.start, "plans"), std::to_string(rows.size()));
    EXPECT_EQ(machine::value(m.start, "candidates"), "10"); // 4 keys and the twin, per length
    EXPECT_EQ(machine::value(m.start, "binary"), "~/b/fcp_slot");
    EXPECT_EQ(machine::value(m.start, "binary_sha256"), std::string(64, 'b'));
    EXPECT_EQ(machine::value(m.start, "plan_list_sha256"), std::string(64, 'c'));
    EXPECT_EQ(machine::value(m.start, "void_c_missing_for"), "G");
    EXPECT_EQ(machine::value(m.start, "deviation"), "5");
    EXPECT_EQ(machine::value(m.start, "bootstrap_seed"), "");
    EXPECT_NE(machine::value(m.start, "reference_frequency_hz"), "");
    // Every candidate, 31 accepted rounds; the twin with b2_1's m.
    ASSERT_EQ(d.cells.size(), 10u);
    for (const cell_row &c : d.cells) {
        EXPECT_FALSE(c.missing) << c.spec.key;
        EXPECT_EQ(c.ns.size(), static_cast<std::size_t>(kRounds));
        EXPECT_GT(c.m, 0u);
    }
    for (const std::uint64_t n : d.order) {
        std::uint64_t b2_m = 0, twin_m = 0;
        for (const cell_row &c : d.cells) {
            if (c.spec.n != n) {
                continue;
            }
            if (std::find(c.spec.roles.begin(), c.spec.roles.end(), "b2_1") != c.spec.roles.end()) {
                b2_m = c.m;
            }
            if (c.spec.key == kTwinKey) {
                twin_m = c.m;
            }
        }
        EXPECT_GT(b2_m, 0u);
        EXPECT_EQ(twin_m, b2_m) << n;
        EXPECT_EQ(m.first_m[std::string(kTwinKey) + std::to_string(n)], b2_m);
    }
    // The ledger: every candidate but the twin probed, the sentinel opening each round.
    std::map<std::string, int> probes, accepted;
    int sentinels = 0;
    for (const micro::ledger_rec &r : m.ledger) {
        const std::string who = r.r.id + "@" + std::to_string(r.r.n);
        if (r.r.round == kProbeRound) {
            probes[who] += r.r.batch_try == 0 ? 1 : 0; // a probe's first doubling
        } else if (r.r.id == "sentinel") {
            ++sentinels;
            EXPECT_EQ(r.r.n, aa::kSentinelN);
        } else if (r.r.accepted) {
            ++accepted[who];
        }
    }
    EXPECT_EQ(sentinels, 2 * kRounds);
    for (const cell_row &c : d.cells) {
        const std::string who = c.spec.key + "@" + std::to_string(c.spec.n);
        EXPECT_EQ(accepted[who], kRounds) << who;
        EXPECT_EQ(probes[who], c.spec.key == kTwinKey ? 0 : 1) << who;
    }
    // The times table: one line per candidate, no gate table outside S slots.
    EXPECT_EQ(d.times.size(), d.cells.size());
    EXPECT_TRUE(d.gate_times.empty());
    // Deviation 5: one battery row before every length and one at the end, after the gate's.
    ASSERT_EQ(d.power.size(), 4u);
    EXPECT_EQ(d.power[0].kind, "gate");
    EXPECT_EQ(d.power[1].kind, "length_start");
    EXPECT_EQ(d.power[1].n, d.order[0]);
    EXPECT_EQ(d.power[2].n, d.order[1]);
    EXPECT_EQ(d.power[3].kind, "final");
    EXPECT_FALSE(d.battery.empty());
    // The verdict.
    EXPECT_TRUE(d.verdict.judged);
    EXPECT_FALSE(d.verdict.b || d.verdict.c);
    EXPECT_EQ(d.verdict.still_flagged, 0);
    // Blind: no time from the attempt is said, at any of the precisions the tools print.
    EXPECT_EQ(machine::value(m.preflight, "preflight_utc"), "2026-12-16T10:00:00Z");
    EXPECT_EQ(m.said.front(), "preflight at 2026-12-16T10:00:00Z");
    for (const std::string &s : m.said) {
        EXPECT_EQ(s.find(" ns"), std::string::npos) << s;
        EXPECT_EQ(s.find("battery"), std::string::npos) << s;
        for (const cell_row &c : d.cells) {
            for (int decimals = 1; decimals <= 3; ++decimals) {
                EXPECT_EQ(s.find(clockdiag::fmt(c.T, decimals)), std::string::npos) << s;
            }
        }
    }
    // The same attempt, the same order and ledger; another attempt, another seed.
    machine m2;
    run_data d2;
    ASSERT_EQ(drive(m2, rehearsal(slot_id::e1), d2, rows), 0);
    EXPECT_EQ(d2.order, d.order);
    EXPECT_EQ(m2.ledger.size(), m.ledger.size());
    options o3 = rehearsal(slot_id::e1);
    o3.attempt = 4;
    machine m3;
    run_data d3;
    ASSERT_EQ(drive(m3, o3, d3, rows), 0);
    EXPECT_EQ(machine::value(m3.start, "seed"), "0x4643505345535335");
}

TEST(SlotSession, AnSSlotWritesTheGatesTable)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::s3), d, rows), 0);
    ASSERT_EQ(d.gate_times.size(), 2u);
    for (const micro::text_row &r : d.gate_times) {
        EXPECT_EQ(r.text.find("NA"), std::string::npos) << r.text; // every gate role is listed
        EXPECT_NE(r.text.find("\tS3\t"), std::string::npos);
    }
    EXPECT_EQ(machine::value(m.start, "void_c_missing_for"), "the gate");
    // Smoke: three rounds, no times, not judged.
    options o = rehearsal(slot_id::s3);
    o.smoke = true;
    o.out = "/tmp/smoke";
    o.release_native = false;
    machine ms;
    run_data ds;
    ASSERT_EQ(drive(ms, o, ds, rows), 0);
    EXPECT_TRUE(ds.times.empty());
    EXPECT_TRUE(ds.gate_times.empty());
    EXPECT_FALSE(ds.verdict.judged);
    EXPECT_EQ(ds.cells.front().ns.size(), static_cast<std::size_t>(kSmokeRounds));
}

TEST(SlotSession, FlaggedBatchesVoidTheAttempt)
{
    // Every candidate batch more than 10% off the reference frequency (flag 2's tolerance since
    // 16 Dec): flag 2 on every try, so every cell is missing, (b) holds, and every length is
    // missing for the gate, so (c) holds.
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.f_plans = 3.5e9;
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 0);
    EXPECT_TRUE(d.verdict.judged);
    EXPECT_TRUE(d.verdict.b);
    EXPECT_TRUE(d.verdict.c);
    EXPECT_EQ(d.verdict.missing, 2);
    for (const cell_row &c : d.cells) {
        EXPECT_TRUE(c.missing);
    }
    for (const micro::text_row &r : d.gate_times) {
        EXPECT_EQ(std::count(r.text.begin(), r.text.end(), 'N'), 7) << r.text;
    }
}

TEST(SlotSession, ABlobThatCannotBeWrittenStopsTheAttempt)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.throw_for = kTwinKey;
    run_data d;
    EXPECT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 3);
    EXPECT_TRUE(d.cells.empty());
    EXPECT_FALSE(d.verdict.judged);
    EXPECT_EQ(m.events("end " + std::to_string(d.order[0])), 1);
    EXPECT_EQ(d.power.back().kind, "final");
    EXPECT_EQ(d.order.size(), 1u);
    EXPECT_EQ(d.lengths_done, 0);
    ASSERT_EQ(d.tries.size(), 1u);
    EXPECT_TRUE(d.tries[0].stopped);
    const aa::key_values end = end_record(d, "e", 1.0, 3);
    EXPECT_EQ(machine::value(end, "lengths_begun"), "1");
    EXPECT_EQ(machine::value(end, "lengths_done"), "0");
}

TEST(SlotSession, ALengthThatCannotBeginStopsTheAttemptWithItsRecords)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.begin_throws = true;
    run_data d;
    EXPECT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 3);
    EXPECT_EQ(m.events("end " + std::to_string(d.order[0])), 1);
    EXPECT_TRUE(d.cells.empty());
    ASSERT_EQ(d.power.size(), 3u); // the gate's, before the first length, and the final one
    EXPECT_EQ(d.power.back().kind, "final");
    EXPECT_FALSE(d.battery.empty());
    EXPECT_FALSE(d.verdict.judged);
}

TEST(SlotSession, ASentinelThatCannotBeWrittenStartsNoAttempt)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.sentinel_throws = true;
    run_data d;
    EXPECT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 3);
    EXPECT_EQ(machine::value(m.preflight, "sentinel_preflight"), "FAIL cannot write sentinel.blob");
    EXPECT_EQ(m.events("start_out"), 0);
    EXPECT_TRUE(m.ledger.empty());
}

TEST(SlotSession, AB2WithNoMStopsTheAttempt)
{
    // b2_1's calls take no time, so its probe doubles 64 times and finds no m: the twin has none
    // to take, and the attempt stops on its own error.
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.zero_for = rows[3].sha256; // b2_1 of the first length
    ASSERT_EQ(rows[3].role, "b2_1");
    run_data d;
    EXPECT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 3);
    EXPECT_LE(d.lengths_done, 1);
    EXPECT_FALSE(d.verdict.judged);
    for (const micro::ledger_rec &r : m.ledger) {
        EXPECT_FALSE(r.r.id == kTwinKey && r.r.round >= 0) << "the twin was timed";
    }
}

// ---- Deviation 12: a candidate whose cell is missing is not timed again -------------------------

TEST(SlotDeviations, AMissingCandidateIsNotTimedAgain)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    run_data plain;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), plain, rows), 0);
    EXPECT_EQ(machine::value(m.start, "stop_missing"), "1 (deviation 12)");
    EXPECT_EQ(plain.verdict.not_run, 0);
    EXPECT_EQ(plain.verdict.written.logical_batches, plain.logical_batches);
    EXPECT_EQ(plain.verdict.written.b, void_check::written_check::answer::no);
    // A candidate that is neither b1fit_1, b2_1 nor the twin, so its length stays present for G.
    const auto it = std::find_if(plain.cells.begin(), plain.cells.end(), [](const cell_row &c) {
        return c.spec.key != kTwinKey && !length_missing(slot_id::e1, {[&] {
                                                             cell_row x = c;
                                                             x.missing = true;
                                                             return x;
                                                         }()});
    });
    ASSERT_NE(it, plain.cells.end());
    const std::string key = it->spec.key;
    machine m2;
    m2.csw_for = key; // flag 3 on every try
    run_data d;
    ASSERT_EQ(drive(m2, rehearsal(slot_id::e1), d, rows), 0);
    // Round 0's batch and its three re-runs, at each length it is listed for; then nothing.
    int lengths = 0;
    for (const cell_row &c : d.cells) {
        EXPECT_EQ(c.missing, c.spec.key == key) << c.spec.key;
        EXPECT_EQ(c.ns.size(), c.missing ? 0u : static_cast<std::size_t>(kRounds));
        lengths += c.spec.key == key ? 1 : 0;
    }
    ASSERT_GE(lengths, 1);
    int batches = 0, sentinels = 0;
    for (const micro::ledger_rec &r : m2.ledger) {
        if (r.r.round >= 0 && r.r.id == key) {
            ++batches;
            EXPECT_EQ(r.r.round, 0);
        }
        sentinels += r.r.round >= 0 && r.r.id == "sentinel" ? 1 : 0;
    }
    EXPECT_EQ(batches, 4 * lengths);
    EXPECT_EQ(sentinels, 2 * kRounds);
    EXPECT_EQ(d.still_flagged, lengths);
    EXPECT_EQ(d.not_run, (kRounds - 1) * lengths);
    EXPECT_EQ(d.logical_batches + d.not_run, plain.logical_batches);
    EXPECT_EQ(machine::value(void_lines(d.verdict), "batches_not_run"), std::to_string(d.not_run));
    EXPECT_EQ(d.verdict.not_run, d.not_run);
    EXPECT_EQ(d.verdict.written.not_run, d.not_run);
    EXPECT_FALSE(d.verdict.b || d.verdict.c || d.verdict.written.c);
    // A missing batch is not a length lost whole: nothing waits.
    EXPECT_EQ(m2.sleeps, 0);
    EXPECT_EQ(d.tries.size(), 2u);
}

// ---- Deviation 13: a length lost whole is timed again once the Mac is quiet ---------------------

TEST(SlotDeviations, ALengthLostWholeIsTimedAgainOnceTheMacIsQuiet)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}};
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    EXPECT_EQ(machine::value(m.start, "length_tries"), "3");
    EXPECT_EQ(machine::value(m.start, "quiet_max_host_load"), "0.50");
    EXPECT_EQ(machine::value(m.start, "quiet_wait_total_s"), "28800");
    ASSERT_EQ(d.tries.size(), 3u);
    const try_row &lost = d.tries[0], &again = d.tries[1], &next = d.tries[2];
    EXPECT_TRUE(lost.lost);
    EXPECT_FALSE(again.lost || next.lost);
    EXPECT_EQ(again.attempt, 1);
    EXPECT_EQ(again.n, lost.n);
    EXPECT_EQ(again.pos, 1);
    EXPECT_EQ(again.wait_end, "quiet");
    EXPECT_EQ(next.pos, 2);
    EXPECT_EQ(next.attempt, 0);
    EXPECT_EQ(d.order.size(), 2u); // a length's tries are one place in the order
    // Every window is a row, and the last ten were quiet.
    ASSERT_EQ(static_cast<int>(d.waits.size()), m.sleeps);
    ASSERT_GT(m.sleeps, kQuietWindows);
    EXPECT_EQ(again.windows, m.sleeps);
    EXPECT_GT(d.waits.front().w.host_load, 0.5);
    EXPECT_EQ(d.waits.back().w.quiet, kQuietWindows);
    EXPECT_EQ(d.waits.back().n, lost.n);
    EXPECT_EQ(d.waits.back().attempt, 1);
    EXPECT_EQ(wait_row::header(), "pos\tn\tattempt\twindow\tt_us\thost_load\tquiet");
    EXPECT_GE(m.flushes, m.sleeps); // the files change during the wait
    EXPECT_EQ(m.alive, m.sleeps);   // and the watchdog hears every window
    // The length's blobs and ledger files stay for its second try.
    EXPECT_EQ(m.events("begin " + std::to_string(lost.n)), 1);
    EXPECT_EQ(m.events("end " + std::to_string(lost.n)), 1);
    // The second try probes again, b2_1 first, and the twin takes its m. Only its cells are kept.
    ASSERT_EQ(d.cells.size(), 10u);
    EXPECT_EQ(d.times.size(), 10u);
    std::map<std::string, int> probes, kept;
    double first_row_us = 1e300;
    int marks = 0;
    for (const micro::ledger_rec &r : m.ledger) {
        const std::string who = r.r.id + "@" + std::to_string(r.r.n);
        probes[who] += r.r.round == kProbeRound && r.r.batch_try == 0 ? 1 : 0;
        if (r.t_us > again.t_us) {
            first_row_us = std::min(first_row_us, r.t_us);
            kept[who] += r.r.round >= 0 && r.r.accepted ? 1 : 0;
        }
        if (r.r.id == micro::kRoundId) {
            ++marks;
            EXPECT_LT(r.t_us, again.t_us);
            EXPECT_NE(r.r.b.flags & kFlagHostLoad, 0u);
        }
    }
    EXPECT_EQ(marks, 4);
    EXPECT_GE(first_row_us, again.t_us + kRetryWarmS * 1e6);
    for (const cell_row &c : d.cells) {
        const std::string who = c.spec.key + "@" + std::to_string(c.spec.n);
        EXPECT_FALSE(c.missing) << who;
        EXPECT_EQ(c.ns.size(), static_cast<std::size_t>(kRounds)) << who;
        EXPECT_EQ(kept[who], kRounds) << who;
        EXPECT_EQ(probes[who], c.spec.key == kTwinKey ? 0 : c.spec.n == lost.n ? 2 : 1) << who;
    }
    // Every try's batches count in (b): two lengths of 31 rounds and the lost round's four tries,
    // each the sentinel and five candidates.
    EXPECT_EQ(d.logical_batches, 2 * kRounds * 6 + 4 * 6);
    EXPECT_TRUE(d.verdict.judged);
    EXPECT_FALSE(d.verdict.b || d.verdict.c);
    // Without the second try one length of two would be missing, and (c) would hold.
    EXPECT_EQ(d.verdict.missing, 0);
    EXPECT_EQ(d.verdict.written.missing, 1);
    EXPECT_TRUE(d.verdict.written.c);
    EXPECT_EQ(machine::value(void_lines(d.verdict), "written_void_c"), "1");
    // Its batches as written are the first tries' alone.
    EXPECT_EQ(d.verdict.written.logical_batches, kRounds * 6 + 4 * 6);
    EXPECT_EQ(machine::value(void_lines(d.verdict), "void_b_or_c"), "0");
    // A battery read before the second try, and the counts in the end record.
    EXPECT_EQ(std::count_if(d.power.begin(), d.power.end(),
                            [](const power_row &r) { return r.kind == "length_retry"; }),
              1);
    const aa::key_values end = end_record(d, "e", 1.0, 0);
    EXPECT_EQ(machine::value(end, "lengths_retried"), "1");
    EXPECT_EQ(machine::value(end, "quiet_waits"), "1");
    EXPECT_EQ(machine::value(end, "quiet_wait_s"), clockdiag::fmt(again.wait_s, 3));
    EXPECT_EQ(machine::value(end, "lengths_begun"), "2");
    // Blind: the wait is said, with no time of a batch.
    EXPECT_TRUE(std::any_of(m.said.begin(), m.said.end(), [](const std::string &s) {
        return s.find("waiting for a quiet Mac") != std::string::npos;
    }));
    for (const std::string &s : m.said) {
        for (const cell_row &c : d.cells) {
            EXPECT_EQ(s.find(clockdiag::fmt(c.T, 1)), std::string::npos) << s;
        }
    }
}

TEST(SlotDeviations, ARetryGivesAStoppedCandidateAFreshStart)
{
    // A candidate goes missing in round 0 and stops; then the length is lost whole. Its second try
    // times every candidate again, the stopped one too, and it is present.
    const std::vector<list_row> rows = two_lengths(false);
    machine probe;
    run_data plain;
    ASSERT_EQ(drive(probe, rehearsal(slot_id::e1), plain, rows), 0);
    const std::uint64_t n = plain.order[0];
    std::string key;
    for (const cell_row &c : plain.cells) {
        if (c.spec.n == n && c.spec.key != kTwinKey) {
            key = c.spec.key; // any candidate of the first length
        }
    }
    double round5_us = 0;
    for (const micro::ledger_rec &r : probe.ledger) {
        if (r.r.round == 5 && round5_us == 0) {
            round5_us = r.t_us;
        }
    }
    ASSERT_GT(round5_us, 0);
    machine m;
    m.busy = {{m.t0 + ticks_for(round5_us / 1e6), m.t0 + ticks_for(600.0)}};
    m.csw_for = key;
    m.csw_until = m.t0 + ticks_for(600.0);
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    ASSERT_EQ(d.tries.size(), 3u);
    EXPECT_TRUE(d.tries[0].lost);
    int before = 0, after = 0;
    for (const micro::ledger_rec &r : m.ledger) {
        if (r.r.id == key && r.r.n == n && r.r.round >= 0) {
            (r.t_us < d.tries[1].t_us ? before : after) += 1;
        }
    }
    EXPECT_EQ(before, 4); // round 0's batch and its re-runs
    EXPECT_EQ(after, kRounds);
    for (const cell_row &c : d.cells) {
        EXPECT_FALSE(c.missing) << c.spec.key;
    }
    EXPECT_GT(d.not_run, 0);
    EXPECT_EQ(d.verdict.written.missing, 1);
}

TEST(SlotDeviations, ABlobThatCannotBeReadOnARetryStopsTheAttempt)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}};
    m.make_throws = m.t0 + ticks_for(600.0);
    run_data d;
    EXPECT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 3);
    ASSERT_EQ(d.tries.size(), 2u);
    EXPECT_TRUE(d.tries[0].lost);
    EXPECT_TRUE(d.tries[1].stopped);
    EXPECT_EQ(d.tries[1].attempt, 1);
    EXPECT_EQ(m.events("end " + std::to_string(d.order[0])), 1);
    EXPECT_EQ(d.order.size(), 1u);
    EXPECT_TRUE(d.cells.empty());
    EXPECT_FALSE(d.verdict.judged);
    EXPECT_EQ(machine::value(void_lines(d.verdict), "written_void_c"), "NA");
}

TEST(SlotDeviations, AMacThatIsNeverQuietSpendsTheWaitsAndTheAttemptIsVoid)
{
    const std::vector<list_row> rows = two_lengths(true);
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(1e6)}};
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::s1), d, rows), 0);
    // Three tries of the first length, then what is left of the 8 hours for the second.
    ASSERT_EQ(d.tries.size(), 5u);
    for (const try_row &t : d.tries) {
        EXPECT_TRUE(t.lost);
    }
    EXPECT_EQ(d.tries[4].wait_end, "timeout");
    EXPECT_EQ(d.wait_count, 3);
    EXPECT_EQ(d.retried, 2);
    EXPECT_NEAR(d.wait_s, kQuietWaitTotalS, 1e-3);
    EXPECT_EQ(m.sleeps, static_cast<int>(kQuietWaitTotalS / kQuietWindowS));
    EXPECT_EQ(d.lengths_done, 2);
    for (const cell_row &c : d.cells) {
        EXPECT_TRUE(c.missing);
    }
    EXPECT_TRUE(d.verdict.judged && d.verdict.c);
    // Smoke times each length once.
    options o = rehearsal(slot_id::s1);
    o.smoke = true;
    o.out = "/tmp/smoke";
    o.release_native = false;
    machine ms;
    ms.busy = m.busy;
    run_data ds;
    ASSERT_EQ(drive(ms, o, ds, rows), 0);
    EXPECT_EQ(machine::value(ms.start, "length_tries"), "1");
    EXPECT_EQ(ds.tries.size(), 2u);
    EXPECT_EQ(ms.sleeps, 0);
}

// ---- E0 and T0 parts (bench/part.hpp) -----------------------------------------------------------
// One length each, on a fake clock: the planners' calls move it, B3m and B4 time through the slot
// fakes, and nothing is timed. Train lengths only; the one real section 4 check is at a small one.

TEST(Slot, TheTimeTheMacSleptIsInTheEndRecord)
{
    // Entry 17, for the S, E and T slots too: a lid that closes on the charger sleeps the Mac.
    machine m;
    run_data d;
    hooks h = fake_hooks(m);
    const auto begin = h.length_begin;
    h.length_begin = [&](std::uint64_t n) {
        begin(n);
        m.asleep += ticks_for(30.0);
    };
    const std::vector<list_row> rows = two_lengths(true);
    ASSERT_EQ(run_slot(table(), rehearsal(slot_id::s1), rows, "/Users/someone", m.t0, h, d), 0);
    EXPECT_NEAR(d.slept_s, 60.0, 1e-6);
    EXPECT_EQ(machine::value(end_record(d, "e", 1.0, 0), "slept_s"), "60.000");
    EXPECT_EQ(d.battery.back(), "the Mac slept 60 s during the attempt, which its times leave out");
    // Unread, it is NA rather than 0, and the report has no line for it.
    machine m2;
    run_data d2;
    hooks h2 = fake_hooks(m2);
    h2.asleep = nullptr;
    ASSERT_EQ(run_slot(table(), rehearsal(slot_id::s1), rows, "/Users/someone", m2.t0, h2, d2), 0);
    EXPECT_EQ(machine::value(end_record(d2, "e", 1.0, 0), "slept_s"), "NA");
    EXPECT_EQ(d2.battery.size(), 1u);
}

// A train length with a factor 16, so that B3m's search holds radix-8 passes.
std::uint64_t part_n()
{
    for (const std::uint64_t n : train_from(10, 40)) {
        if (n % 16 == 0) {
            return n;
        }
    }
    return 0;
}

options part_options(std::uint64_t n)
{
    options o = rehearsal(slot_id::e0);
    o.list.clear();
    o.n = n;
    o.estimate = "theta0.txt";
    o.b2[0] = "b2_1.txt";
    o.vdsp = "fft-else-dft";
    o.partial = true;
    return o;
}

// The part's own fakes: planners that move the clock by 1 ms a call, a timer factory of the slot
// fakes, and a check that passes from B4's rank `pass_from` on (B3m's always).
struct part_rig {
    machine m;
    std::vector<in_context::ledger_line> ledger;
    std::vector<std::string> calls; // each planner call, by role
    int pass_from = 1;
    int flushes = 0;
    bool real_check = false;

    named_planner planner(const std::string &role,
                          std::function<std::pair<planner::tree, format::plan>(std::uint64_t)> f)
    {
        return {role, [this, role, f](std::uint64_t n) {
                    if (calls.empty()) {
                        first_call = m.t;
                    }
                    // A role's first call, which the part does not time, takes longer.
                    const bool first = std::count(calls.begin(), calls.end(), role) == 0;
                    calls.push_back(role);
                    m.advance(ticks_for(first ? 5e-3 : 1e-3));
                    return f(n);
                }};
    }

    part_hooks hooks()
    {
        part_hooks p;
        p.planners.push_back(planner("b0", [](std::uint64_t n) {
            planner::planned_tree t = planner::b0(n, false, false);
            return std::make_pair(t.chosen, t.plan);
        }));
        p.planners.push_back(planner("b1prime", [](std::uint64_t n) {
            planner::planned_tree t = planner::b1prime(n, false, false);
            return std::make_pair(t.chosen, t.plan);
        }));
        p.planners.push_back(
            planner("b2_1", [](std::uint64_t) -> std::pair<planner::tree, format::plan> {
                throw planner::unlowerable(planner::v1_limit::ops, "more than 4096 ops");
            }));
        p.vdsp = [this] {
            const bool first = std::count(calls.begin(), calls.end(), "vdsp") == 0;
            calls.push_back("vdsp");
            m.advance(ticks_for(first ? 1e-3 : 2e-4));
            return std::string("fft");
        };
        p.make_factory = [this](std::shared_ptr<const std::vector<std::uint8_t>> blob) {
            return fake_factory(m, "p" + std::to_string(blob->size()),
                                2e-6 + 1e-9 * static_cast<double>(blob->size()));
        };
        p.estimate_ns = [](const format::plan &) { return 1e9; };
        p.ledger = [this](const in_context::ledger_line &l) { ledger.push_back(l); };
        p.check = [this](const planner::tree &t) {
            accuracy a;
            if (real_check) {
                const std::unique_ptr<test::reference_set> r = test::reference_of(t.n);
                const test::accuracy_row row = test::check_tree(t.n, "-", t, false, false, *r);
                return accuracy{row.sha256, row.L, row.bound, row.error, row.verdict};
            }
            ++checked;
            a.sha256 = sha_of(t);
            a.L = 2;
            a.bound = 1e-15;
            // B3m's is the first check; B4's plans come after it.
            const int rank = checked - 1;
            a.error = (rank == 0 && !b3m_fails) || (rank > 0 && rank >= pass_from) ? 1e-16 : 1e-14;
            a.verdict = a.error <= a.bound ? "pass" : "fail";
            return a;
        };
        p.flush = [this](const part_data &) { ++flushes; };
        return p;
    }
    int checked = 0;
    bool b3m_fails = false;       // B3m's choice fails section 4
    std::uint64_t first_call = 0; // the fake clock at the first planner call
};

// Whether a line says a time: a number with a unit of time after it.
bool says_a_time(const std::string &s)
{
    static const std::regex time(R"(\d\s*(ns|us|µs|ms|s|sec|seconds)\b)");
    return std::regex_search(s, time);
}

int drive_part(part_rig &g, const options &o, part_data &d)
{
    return run_part(table(), o, "/Users/someone", g.m.t0, fake_hooks(g.m), g.hooks(), d);
}

// A part as the launcher starts it in eval mode.
options eval_part(slot_id s, std::uint64_t n)
{
    options o = eval_slot(s);
    o.list.clear();
    o.n = n;
    o.vdsp = "fft-else-dft";
    o.time_limit_s = 3600;
    return o;
}

TEST(SlotPart, PartsTakeTheirOwnArguments)
{
    auto parse = [](std::vector<std::string> a, options &o, std::string &why) {
        return parse_args(a, o, why);
    };
    options o;
    std::string why;
    EXPECT_EQ(parse({"--rehearsal",
                     "--slot",
                     "E0",
                     "--attempt",
                     "1",
                     "--n",
                     "48",
                     "--estimate",
                     "t0.txt",
                     "--b2_2",
                     "b.txt",
                     "--b1fit_3",
                     "f.txt",
                     "--vdsp",
                     "dft",
                     "--following-part",
                     "--time-limit-s",
                     "3600",
                     "--out",
                     "x"},
                    o, why),
              command::run)
        << why;
    EXPECT_TRUE(is_part(o.slot));
    EXPECT_EQ(o.n, 48u);
    EXPECT_EQ(o.estimate, "t0.txt");
    EXPECT_EQ(o.b2[1], "b.txt");
    EXPECT_EQ(o.b1fit[2], "f.txt");
    EXPECT_EQ(o.vdsp, "dft");
    EXPECT_TRUE(o.following_part);
    EXPECT_EQ(o.time_limit_s, 3600);
    const std::vector<std::vector<std::string>> bad{
        // A part takes --n and no list; another slot takes a list and none of a part's options.
        {"--rehearsal", "--slot", "E0", "--attempt", "1", "--out", "x"},
        {"--rehearsal", "--slot", "T0", "--attempt", "1", "--n", "48", "--list", "l", "--out", "x"},
        {"--rehearsal", "--slot", "E1", "--attempt", "1", "--list", "l", "--n", "48", "--out", "x"},
        {"--rehearsal", "--slot", "S1", "--attempt", "1", "--list", "l", "--following-part",
         "--out", "x"},
        {"--rehearsal", "--slot", "E0", "--attempt", "1", "--n", "0", "--out", "x"},
        {"--rehearsal", "--slot", "E0", "--attempt", "1", "--n", "48", "--vdsp", "fft", "--out",
         "x"},
        {"--rehearsal", "--slot", "E0", "--attempt", "1", "--n", "48", "--b2_4", "b", "--out", "x"},
        {"--rehearsal", "--slot", "E0", "--attempt", "1", "--n", "48", "--time-limit-s", "0",
         "--out", "x"},
    };
    for (const auto &a : bad) {
        options b;
        std::string w;
        EXPECT_EQ(parse(a, b, w), command::usage) << a[2] << " " << a.back();
        EXPECT_FALSE(w.empty());
    }
}

TEST(SlotPart, RefusesBeforeAnyHook)
{
    const std::uint64_t n = part_n();
    ASSERT_NE(n, 0u);
    auto refused = [](const options &o) {
        part_rig g;
        part_data d;
        const int exit = drive_part(g, o, d);
        EXPECT_TRUE(g.m.log.empty());
        EXPECT_TRUE(g.calls.empty());
        return exit;
    };
    options o = part_options(n);
    o.slot = slot_id::e1; // not a part
    EXPECT_EQ(refused(o), 2);
    o = part_options(8); // a test length
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.n = (std::uint64_t{1} << 20) + 1;
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.estimate.clear();
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.partial = false; // a full part needs all six θ and a vDSP rule
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.build = 2; // E0 runs build 1
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.rehearsal = false;
    EXPECT_EQ(refused(o), 2);
    o = part_options(n);
    o.slot = slot_id::t0;
    o.partial = false;
    for (std::size_t f = 0; f < 3; ++f) {
        o.b2[f] = "b2.txt";
        o.b1fit[f] = "fit.txt";
    }
    {
        part_rig g; // T0, with everything a full part needs, runs
        part_data d;
        EXPECT_EQ(drive_part(g, o, d), 0) << d.stopped;
        EXPECT_EQ(machine::value(g.m.start, "slot"), "T0");
        EXPECT_EQ(machine::value(g.m.start, "partial"), "0");
    }

    // The slot runner refuses E0 and T0, and a following part that is not a part.
    machine m;
    run_data rd;
    EXPECT_EQ(drive(m, rehearsal(slot_id::e0), rd, two_lengths(false)), 2);
    options s = rehearsal(slot_id::s1);
    s.following_part = true;
    machine m2;
    EXPECT_EQ(drive(m2, s, rd, two_lengths(true)), 2);
    EXPECT_TRUE(m.log.empty());
    EXPECT_TRUE(m2.log.empty());
}

TEST(SlotPart, EachPlannerIsCalledOnceUntimedThenThreeTimesTimed)
{
    const std::uint64_t n = part_n();
    part_rig g;
    part_data d;
    ASSERT_EQ(drive_part(g, part_options(n), d), 0) << d.stopped;
    EXPECT_TRUE(d.done);
    EXPECT_FALSE(d.void_d);
    const std::vector<std::string> want{"b0",      "b0",      "b0",   "b0",   "b1prime", "b1prime",
                                        "b1prime", "b1prime", "b2_1", "b2_1", "b2_1",    "b2_1",
                                        "vdsp",    "vdsp",    "vdsp", "vdsp"};
    EXPECT_EQ(g.calls, want);
    std::vector<std::string> roles;
    for (const planning_row &r : d.planning) {
        roles.push_back(r.role);
        EXPECT_EQ(r.n, n);
    }
    EXPECT_EQ(roles,
              (std::vector<std::string>{"b0", "b1prime", "b2_1", "vdsp", "b3m", "b4_own", "b4"}));
    for (std::size_t i = 0; i < 2; ++i) {
        const planning_row &r = d.planning[i];
        ASSERT_EQ(r.ns.size(), 3u) << r.role;
        for (const double ns : r.ns) {
            EXPECT_NEAR(ns, 1e6, 100) << r.role; // the fake planner's 1 ms, within a tick
        }
        EXPECT_EQ(r.sha256.size(), 64u);
        EXPECT_TRUE(r.note.empty());
    }
    EXPECT_EQ(d.planning[0].sha256, sha_of(planner::b0(n, false, false).chosen));
    // The first call took 5 ms and is not among the timed ones, which took 1 ms each.
    EXPECT_NEAR(d.planning[2].ns[0], 1e6, 100);
    const planning_row &none = d.planning[2];
    EXPECT_EQ(none.sha256, "-");
    EXPECT_EQ(none.ns.size(), 3u); // a planner with no plan still took its time
    EXPECT_EQ(none.note, "no plan (more than 4096 ops)");
    EXPECT_EQ(d.planning[3].note, "vdsp:fft");
    ASSERT_EQ(d.planning[3].ns.size(), 3u);
    for (const double ns : d.planning[3].ns) {
        EXPECT_NEAR(ns, 2e5, 100); // the first setup took 1 ms and is not timed
    }
    ASSERT_EQ(d.notes.size(), 1u);
    EXPECT_EQ(d.notes[0], "b2_1 at n " + std::to_string(n) + ": no plan (more than 4096 ops)");

    // The start record and the battery reads.
    EXPECT_EQ(machine::value(g.m.start, "slot"), "E0");
    EXPECT_EQ(machine::value(g.m.start, "n"), std::to_string(n));
    EXPECT_EQ(machine::value(g.m.start, "following_part"), "0");
    EXPECT_EQ(machine::value(g.m.start, "b2_1"), "b2_1.txt");
    EXPECT_EQ(machine::value(g.m.start, "b2_1_sha256"), std::string(64, 'c'));
    EXPECT_EQ(machine::value(g.m.start, "estimate_sha256"), std::string(64, 'c'));
    EXPECT_EQ(machine::value(g.m.start, "planning_runs"), "3");
    EXPECT_EQ(machine::value(g.m.start, "time_limit_s"), "none");
    EXPECT_EQ(machine::value(g.m.start, "timer_pause_s"), "0.100");
    EXPECT_EQ(machine::value(g.m.start, "timer_piece_flags"), "1,2,3,5"); // entry 15
    // Entry 16's values, with flag 4's h among the session's.
    EXPECT_EQ(machine::value(g.m.start, "timer_load_window_s"), "1.000");
    EXPECT_EQ(machine::value(g.m.start, "timer_wait_window_s"), "1.000");
    EXPECT_EQ(machine::value(g.m.start, "timer_quiet_windows"), "5");
    EXPECT_EQ(machine::value(g.m.start, "timer_wait_max_s"), "1800.000");
    EXPECT_EQ(machine::value(g.m.start, "timer_timings"), "3");
    EXPECT_FALSE(machine::value(g.m.start, "max_host_load").empty());
    EXPECT_EQ(machine::value(g.m.start, "build"), "1");
    ASSERT_EQ(d.run.power.size(), 3u); // the gate, before the planners, and the last
    EXPECT_EQ(d.run.power[1].kind, "length_start");
    EXPECT_EQ(d.run.power[1].n, n);
    EXPECT_EQ(d.run.power[2].kind, "final");
    EXPECT_FALSE(d.run.battery.empty());
    // Blind: no line said holds a time, only counts.
    EXPECT_TRUE(says_a_time("took 3.2 ms") && says_a_time("12s") && !says_a_time("12 pieces"));
    ASSERT_FALSE(g.m.said.empty());
    for (const std::string &s : g.m.said) {
        EXPECT_FALSE(says_a_time(s)) << s;
    }
}

TEST(SlotPart, WhatB3mAndB4LeaveOutIsCounted)
{
    const std::uint64_t n = 12;
    ASSERT_EQ(table().of(n), split::train);
    part_rig clean, g;
    part_data dc, d;
    ASSERT_EQ(drive_part(clean, part_options(n), dc), 0) << dc.stopped;
    EXPECT_EQ(dc.b3m_no_time + dc.b4_no_time + dc.b4_no_plan, 0u);
    // Again, with a context switch in every batch of the first piece's plan size.
    for (const std::string &l : clean.m.log) {
        if (l.rfind("make p", 0) == 0) {
            g.m.csw_for = l.substr(5);
            break;
        }
    }
    ASSERT_EQ(drive_part(g, part_options(n), d), 0) << d.stopped;
    // Each has its ledger line (deviations 6 and 9).
    std::size_t pieces = 0, wholes = 0;
    for (const in_context::ledger_line &l : g.ledger) {
        // A plan with no batch left is timed again (entry 16): its last timing counts.
        pieces += l.counts && !l.none.empty() && l.what != "whole" ? 1 : 0;
        wholes += l.counts && !l.none.empty() && l.what == "whole" ? 1 : 0;
    }
    EXPECT_GT(d.b3m_no_time, 0u);
    EXPECT_EQ(d.b3m_no_time, pieces);
    EXPECT_EQ(d.b4_no_time, wholes); // at 12 B4 times every plan whole, and asks for no piece
    const aa::key_values end = part_end_record(d, n, "2026-12-17T00:00:00Z", 1.0, 0);
    EXPECT_EQ(machine::value(end, "b3m_no_time"), std::to_string(d.b3m_no_time));
    EXPECT_EQ(machine::value(end, "b4_no_time"), std::to_string(d.b4_no_time));
    EXPECT_EQ(machine::value(end, "b4_no_plan"), std::to_string(d.b4_no_plan));
}

TEST(SlotPart, EachCountOfWhatIsLeftOutIsItsOwn)
{
    planner::model::b3m_result b3;
    planner::model::b4_result b4;
    b3.untimed.resize(3);
    b4.untimed.resize(5);
    b4.no_plan = 7;
    part_data d;
    count_left_out(b3, b4, d);
    EXPECT_EQ(d.b3m_no_time, 3u);
    EXPECT_EQ(d.b4_no_time, 5u);
    EXPECT_EQ(d.b4_no_plan, 7u);
}

TEST(SlotList, APlannerWithNoPlanIsALineThatSaysSo)
{
    const std::uint64_t n = train_from(10, 1)[0];
    const planner::tree t = plan_k(n, 0);
    const auto gives = [&](std::uint64_t) { return std::pair{t, planner::lower(t, false, false)}; };
    EXPECT_EQ(tree_or_why({"b1", gives}, n), planner::to_text(t));
    const auto throws = [](std::uint64_t) -> std::pair<planner::tree, format::plan> {
        throw planner::unlowerable(planner::v1_limit::ops, "made up");
    };
    EXPECT_EQ(tree_or_why({"b1", throws}, n).rfind("no plan: ", 0), 0u);
}

TEST(SlotPart, AnEvalPartChecksTheFreezeThenTimesEveryPlan)
{
    const std::uint64_t n = part_n();
    const auto called = [n](const std::string &split) {
        const length_table t = length_table::parse(
            "n\tclass\tsplit\toctave\n" + std::to_string(n) + "\tsmooth\t" + split + "\t3\n" +
            std::to_string(aa::kSentinelN) + "\tpow2\ttrain\t10\n");
        EXPECT_TRUE(t.ok());
        return t;
    };
    const length_table test_a = called("testA"), test_b = called("testB"), train = called("train");
    int checks = 0;
    double check_s = 0; // how long the accuracy check takes on the fake clock
    const auto run = [&](part_rig &g, const length_table &t, const options &o, part_data &d,
                         const std::string &why_not = "") {
        hooks h = fake_hooks(g.m);
        h.accuracy = [&](const std::vector<list_row> &rows, drop_set &, std::string &why) {
            EXPECT_TRUE(rows.empty()); // a part has no list
            EXPECT_TRUE(g.calls.empty());
            EXPECT_TRUE(g.m.log.empty()); // before the preflight
            ++checks;
            g.m.advance(ticks_for(check_s));
            why = why_not;
            return why_not.empty();
        };
        part_hooks p = g.hooks();
        p.estimate_ns = nullptr;
        return run_part(t, o, "/Users/someone", g.m.t0, h, p, d);
    };
    for (const slot_id s : {slot_id::e0, slot_id::t0}) {
        const bool b = s == slot_id::t0;
        part_rig g;
        part_data d;
        ASSERT_EQ(run(g, b ? test_b : test_a, eval_part(s, n), d), 0) << d.stopped;
        EXPECT_TRUE(d.done);
        EXPECT_EQ(d.rehearsed, 0u);
        EXPECT_EQ(d.timed, g.ledger.size());
        EXPECT_GT(d.timed, 0u);
        EXPECT_EQ(d.plans.size(), 2u);
        EXPECT_EQ(machine::value(g.m.start, "mode"), "eval");
        EXPECT_EQ(machine::value(g.m.start, "length_rule")
                      .find(std::string("a test-") + (b ? "B" : "A") + " length"),
                  0u);
        EXPECT_EQ(machine::value(g.m.start, "rehearsal_ns_per_count"),
                  "none (eval mode rehearses no plan)");
        EXPECT_EQ(machine::value(g.m.start, "accuracy_sha256"), std::string(64, 'c'));
        EXPECT_EQ(machine::value(g.m.start, "estimate_sha256"), "");
        for (const std::string &line : g.m.said) {
            EXPECT_FALSE(says_a_time(line)) << line;
        }
    }
    EXPECT_EQ(checks, 2);

    // The limit leaves out the accuracy check, which no rehearsal makes: a check of twice the limit
    // stops nothing. The same time before the check, or the limit's after it, stops the part.
    {
        options o = eval_part(slot_id::e0, n);
        part_rig g, h, slow;
        part_data d, late, opened_late;
        slow.m.advance(ticks_for(2 * o.time_limit_s));
        EXPECT_EQ(run(slow, test_a, o, opened_late), kTimeLimitExit);
        check_s = 2 * o.time_limit_s;
        EXPECT_EQ(run(g, test_a, o, d), 0) << d.stopped;
        EXPECT_FALSE(d.void_d);
        o.time_limit_s = 0.010;
        EXPECT_EQ(run(h, test_a, o, late), kTimeLimitExit);
        check_s = 0;
    }

    const auto refused = [&](const length_table &t, const options &o, const std::string &want,
                             const std::string &why_not = "") {
        part_rig g;
        part_data d;
        EXPECT_EQ(run(g, t, o, d, why_not), 2);
        EXPECT_NE(d.stopped.find(want), std::string::npos) << d.stopped;
        EXPECT_FALSE(d.started);
        EXPECT_TRUE(g.calls.empty());
        EXPECT_TRUE(g.m.log.empty());
    };
    const options good = eval_part(slot_id::e0, n);
    refused(test_a, good, "b2_1 at n", "b2_1 at n 64 plans another plan");
    checks = 0;
    refused(test_b, good, "not a test-A length");
    refused(train, good, "not a test-A length");
    refused(test_a, eval_part(slot_id::t0, n), "not a test-B length");
    options o = good;
    o.partial = true;
    refused(test_a, o, "--partial is for rehearsals");
    o = good;
    o.estimate = "theta0.txt";
    refused(test_a, o, "--estimate is for rehearsals");
    o = good;
    o.time_limit_s = 0;
    refused(test_a, o, "--time-limit-s is required");
    o = good;
    o.vdsp = "none";
    refused(test_a, o, "--vdsp");
    o = good;
    o.handshake = false;
    refused(test_a, o, "only through the launcher");
    EXPECT_EQ(checks, 1); // only the last came past the part's own refusals
    part_rig g;           // no check at all
    part_data d;
    EXPECT_EQ(run_part(test_a, good, "/Users/someone", g.m.t0, fake_hooks(g.m), g.hooks(), d), 2);
    EXPECT_NE(d.stopped.find("accuracy-model-v1.tsv"), std::string::npos) << d.stopped;
}

TEST(SlotPart, B3mThenB4ShareOneTimerAndB4sChoiceIsTheFirstToPass)
{
    const std::uint64_t n = part_n();
    part_rig g;
    g.pass_from = 2; // B4's fastest plan fails, its second passes
    part_data d;
    ASSERT_EQ(drive_part(g, part_options(n), d), 0) << d.stopped;
    ASSERT_GE(d.b4_plans, 2u);
    ASSERT_EQ(d.checks.size(), 3u);
    EXPECT_EQ(d.checks[0].role, "b3m");
    EXPECT_EQ(d.checks[0].rank, 0);
    EXPECT_EQ(d.checks[1].role, "b4");
    EXPECT_EQ(d.checks[1].rank, 1);
    EXPECT_EQ(d.checks[1].a.verdict, "fail");
    EXPECT_EQ(d.checks[2].rank, 2);
    EXPECT_EQ(d.checks[2].a.verdict, "pass");
    EXPECT_EQ(d.b4_choice, 2);
    ASSERT_EQ(d.plans.size(), 2u);
    EXPECT_EQ(d.plans[0].role, "b3m");
    EXPECT_EQ(d.plans[1].role, "b4");
    EXPECT_EQ(d.plans[1].sha256, d.checks[2].a.sha256);
    for (const list_row &r : d.plans) {
        EXPECT_EQ(r.n, n);
        EXPECT_EQ(sha256_hex(blob_of(r)), r.sha256);
    }
    // The choice's SHA on B3m's and B4's planning rows; B4's as written is B3m's plus its own.
    const planning_row &b3 = d.planning[d.planning.size() - 3];
    const planning_row &own = d.planning[d.planning.size() - 2];
    const planning_row &b4 = d.planning.back();
    EXPECT_EQ(b3.role, "b3m");
    EXPECT_EQ(b3.sha256, d.plans[0].sha256);
    EXPECT_EQ(own.sha256, d.plans[1].sha256);
    EXPECT_EQ(b4.sha256, d.plans[1].sha256);
    ASSERT_EQ(b4.ns.size(), 1u);
    EXPECT_DOUBLE_EQ(b4.ns[0], b3.ns[0] + own.ns[0]);
    EXPECT_GT(own.ns[0], 0);

    // One timer: every ledger line once, B3m's pieces not timed again for B4, and the spins all
    // B4's (deviation 4): one in each probe and one before each batch try of a plan timed whole.
    EXPECT_EQ(d.ledger_lines, g.ledger.size());
    EXPECT_EQ(d.timed + d.rehearsed, g.ledger.size());
    std::size_t spins = 0, wholes = 0;
    std::set<std::pair<std::string, std::string>> seen;
    for (const in_context::ledger_line &l : g.ledger) {
        EXPECT_EQ(l.n, n);
        spins += spins_of(l);
        wholes += l.what == "whole" ? 1 : 0;
        if (l.what == "piece") {
            EXPECT_TRUE(seen.insert({l.piece, l.context}).second) << l.piece;
        }
    }
    EXPECT_GT(wholes, 0u);
    EXPECT_EQ(b3.spins, 0u);
    EXPECT_EQ(own.spins, spins);
    EXPECT_EQ(b4.spins, spins);
    EXPECT_EQ(d.spins, spins);
}

TEST(SlotPart, WithNoPassingPlanB4HasNoChoice)
{
    part_rig g;
    g.pass_from = 1000;
    part_data d;
    ASSERT_EQ(drive_part(g, part_options(part_n()), d), 0) << d.stopped;
    EXPECT_EQ(d.b4_choice, 0);
    EXPECT_EQ(d.checks.size(), 1 + d.b4_plans); // every timed plan checked, in order
    ASSERT_EQ(d.plans.size(), 1u);              // B3m's alone
    EXPECT_EQ(d.planning.back().sha256, "-");
    EXPECT_NE(d.planning.back().note.find("passes section 4"), std::string::npos);
    EXPECT_TRUE(d.done);
}

TEST(SlotPart, AChecksRealVerdictsAtASmallTrainLength)
{
    part_rig g;
    g.real_check = true;
    part_data d;
    const std::uint64_t n = part_n();
    ASSERT_EQ(drive_part(g, part_options(n), d), 0) << d.stopped;
    ASSERT_FALSE(d.checks.empty());
    EXPECT_EQ(d.checks[0].a.verdict, "pass");
    EXPECT_EQ(d.b4_choice, 1); // every lowerable plan is accurate at n
    ASSERT_EQ(d.plans.size(), 2u);
    EXPECT_EQ(d.plans[1].sha256, d.checks[1].a.sha256);
    // The plans as a list, read back.
    std::istringstream in(list_text({"a part"}, d.plans));
    const std::vector<list_row> back = read_list(in);
    ASSERT_EQ(back.size(), 2u);
    EXPECT_EQ(back[1].tree, d.plans[1].tree);
}

TEST(SlotPart, APartPastItsTimeLimitStopsVoidUnderD)
{
    options o = part_options(part_n());
    // The opening (its spin and the sentinel's batches) comes first: a run with no limit gives
    // its length on the fake clock, and the same run with a limit 0.2 s past it stops there.
    double opening_s = 0;
    {
        part_rig unlimited;
        part_data d;
        ASSERT_EQ(drive_part(unlimited, o, d), 0) << d.stopped;
        opening_s = ticks_to_ns(unlimited.first_call - unlimited.m.t0) / 1e9;
    }
    {
        // The limit counts from the process's start: 10 ms past the opening, the first planner
        // (5 ms, then 3 of 1 ms) ends inside it, and the second's first call passes it. Counted
        // from the first planner call, the part would run on.
        part_rig early;
        o.time_limit_s = opening_s + 0.010;
        part_data d;
        EXPECT_EQ(drive_part(early, o, d), kTimeLimitExit);
        EXPECT_EQ(early.calls.size(), 5u);
        EXPECT_EQ(d.planning.size(), 1u);
        EXPECT_TRUE(early.ledger.empty());
    }
    part_rig g;
    o.time_limit_s = opening_s + 0.2;
    part_data d;
    EXPECT_EQ(drive_part(g, o, d), kTimeLimitExit);
    EXPECT_TRUE(d.void_d);
    EXPECT_FALSE(d.done);
    EXPECT_NE(d.stopped.find("time limit"), std::string::npos) << d.stopped;
    EXPECT_EQ(d.run.power.back().kind, "final"); // the last battery read is still made
    // The planners' 16 calls end well inside the limit; B4's spins of 0.1 s pass it.
    EXPECT_EQ(g.calls.size(), 16u);
    EXPECT_FALSE(g.ledger.empty());
    EXPECT_TRUE(d.checks.empty());
    // A part that stopped still counts what its timer ran: every line but those with no plan.
    std::size_t ran = 0;
    for (const in_context::ledger_line &l : g.ledger) {
        ran += l.none.rfind("no plan", 0) == 0 ? 0 : 1;
    }
    EXPECT_EQ(d.timed + d.rehearsed, ran);
    EXPECT_EQ(d.ledger_lines, g.ledger.size());
    const aa::key_values v = part_void_lines(d);
    EXPECT_EQ(machine::value(v, "void_d"), "yes");
    const aa::key_values end = part_end_record(d, o.n, "2026-12-17T00:00:00Z", 1.0, 7);
    EXPECT_EQ(machine::value(end, "done"), "0");
    EXPECT_EQ(machine::value(end, "exit"), "7");
    EXPECT_EQ(machine::value(end, "b4_choice_rank"), "none");
}

TEST(SlotPart, APlanTimedWhileOtherWorkRunsIsTimedAgainAndItsWaitIsInThePlanningTime)
{
    // Entry 16. Other work fills a core from the part's start to 2 s past its first planner call:
    // B3m's first timed plan reads that load over the window from the part's start, waits it out
    // in windows the watchdog hears, and is timed again once the Mac is quiet.
    const options o = part_options(part_n());
    std::uint64_t first_call = 0;
    {
        part_rig quiet;
        part_data d;
        ASSERT_EQ(drive_part(quiet, o, d), 0) << d.stopped;
        first_call = quiet.first_call;
        EXPECT_EQ(d.timed_again, 0u);
        EXPECT_EQ(d.waits, 0u);
        EXPECT_EQ(quiet.m.alive, 0);
        for (const in_context::ledger_line &l : quiet.ledger) {
            EXPECT_EQ(l.timing, 1);
            EXPECT_TRUE(l.counts);
            EXPECT_EQ(l.load_read, l.rehearsed.empty() && l.none.rfind("no plan", 0) != 0);
            if (l.load_read) {
                EXPECT_NEAR(l.load, 0.1, 0.02) << l.piece; // the fake's own background
            }
        }
    }
    part_rig g;
    g.m.busy.push_back({g.m.t0, first_call + ticks_for(2.0)});
    part_data d;
    ASSERT_EQ(drive_part(g, o, d), 0) << d.stopped;
    std::size_t again = 0, at = 0;
    for (std::size_t k = 0; k < g.ledger.size(); ++k) {
        if (!g.ledger[k].counts) {
            ++again;
            at = k;
        }
    }
    ASSERT_EQ(again, 1u);
    const in_context::ledger_line &first = g.ledger[at], &next = g.ledger[at + 1];
    EXPECT_GT(first.load, 0.5);
    EXPECT_EQ(next.piece, first.piece);
    EXPECT_EQ(next.timing, 2);
    EXPECT_EQ(next.wait.end, "quiet");
    EXPECT_GE(next.wait.windows, 5);
    EXPECT_LE(next.load, 0.5);
    EXPECT_TRUE(next.counts);
    EXPECT_EQ(g.m.alive, next.wait.windows); // each window counts as a batch ending
    const std::int64_t ms = std::llround(next.wait.seconds * 1000.0);
    EXPECT_EQ(d.timed_again, 1u);
    EXPECT_EQ(d.waits, 1u);
    EXPECT_EQ(d.wait_timeouts, 0u);
    EXPECT_EQ(d.wait_ms, ms);
    // The wait is inside B3m's planning time, and so in B4's as written; B4's own has none.
    const planning_row &b3 = d.planning[d.planning.size() - 3];
    const planning_row &own = d.planning[d.planning.size() - 2];
    const planning_row &b4 = d.planning.back();
    ASSERT_EQ(b3.role, "b3m");
    EXPECT_EQ(b3.wait_ms, ms);
    EXPECT_EQ(own.wait_ms, 0);
    EXPECT_EQ(b4.wait_ms, ms);
    EXPECT_GT(b3.ns[0], static_cast<double>(ms) * 1e6);
    for (std::size_t k = 0; k + 3 < d.planning.size(); ++k) {
        EXPECT_EQ(d.planning[k].wait_ms, 0) << d.planning[k].role;
    }
    const aa::key_values end = part_end_record(d, o.n, "2026-12-21T00:00:00Z", 1.0, 0);
    EXPECT_EQ(machine::value(end, "timed_again"), "1");
    EXPECT_EQ(machine::value(end, "waits"), "1");
    EXPECT_EQ(machine::value(end, "wait_ms"), std::to_string(ms));
    EXPECT_EQ(machine::value(end, "wait_timeouts"), "0");
}

// A part that lasts: other work fills a core for this long from its first planner call, and the
// part waits it out (entry 16).
void keep_busy(part_rig &g, std::uint64_t first_call, double s)
{
    g.m.busy.push_back({g.m.t0, first_call + ticks_for(s)});
}

std::uint64_t first_call_of(const options &o)
{
    part_rig g;
    part_data d;
    EXPECT_EQ(drive_part(g, o, d), 0) << d.stopped;
    return g.first_call;
}

TEST(SlotPart, TheBatteryIsReadOnceAMinuteWhileAPartRuns)
{
    // Entry 17. The part's 600 s hold nine reads or ten between its first and its last.
    const options o = part_options(part_n());
    part_rig g;
    keep_busy(g, first_call_of(o), 600);
    part_data d;
    ASSERT_EQ(drive_part(g, o, d), 0) << d.stopped;
    EXPECT_EQ(machine::value(g.m.start, "battery_every_s"), "60.000");
    const std::vector<power_row> &p = d.run.power;
    ASSERT_GE(p.size(), 12u);
    ASSERT_LE(p.size(), 13u);
    EXPECT_EQ(p[0].kind, "gate");
    EXPECT_EQ(p[1].kind, "length_start");
    EXPECT_EQ(p.back().kind, "final");
    for (std::size_t k = 2; k + 1 < p.size(); ++k) {
        EXPECT_EQ(p[k].kind, "during");
        EXPECT_EQ(p[k].sample, static_cast<int>(k));
        EXPECT_EQ(p[k].pos, 1);
        EXPECT_EQ(p[k].n, o.n);
        const double s = (p[k].t_us - p[k - 1].t_us) / 1e6;
        EXPECT_GE(s, 59.999);
        EXPECT_LE(s, 61.1); // a wait's window is 1 s
    }
    // Each is written as it is made: a flush each, beside the part's own.
    part_rig quiet;
    part_data dq;
    ASSERT_EQ(drive_part(quiet, o, dq), 0) << dq.stopped;
    EXPECT_EQ(dq.run.power.size(), 3u);
    EXPECT_EQ(g.flushes - quiet.flushes, static_cast<int>(p.size()) - 3);
    // All in condition, and no sleep: one line.
    EXPECT_EQ(d.run.battery.size(), 1u);
    EXPECT_EQ(d.run.slept_s, 0);
}

TEST(SlotPart, AChargerThatIsOutOnlyInTheMiddleOfAPartIsReported)
{
    // The rehearsal of 25 Dec at 966056: the reads at the part's start and end were in condition,
    // and it ran for hours on the battery between them, then slept.
    const options o = part_options(part_n());
    const std::uint64_t first_call = first_call_of(o);
    part_rig g;
    keep_busy(g, first_call, 600);
    g.m.unplugged.push_back({first_call + ticks_for(150), first_call + ticks_for(400)});
    part_data d;
    hooks h = fake_hooks(g.m);
    const auto power = h.power;
    h.power = [&] {
        if (g.m.t >= first_call + ticks_for(350)) {
            g.m.asleep = ticks_for(500.0 + 18026.0);
        }
        return power();
    };
    ASSERT_EQ(run_part(table(), o, "/Users/someone", g.m.t0, h, g.hooks(), d), 0) << d.stopped;
    EXPECT_FALSE(d.void_d); // information: it voids nothing
    ASSERT_TRUE(battery_in_condition(d.run.power[1].p));
    ASSERT_TRUE(battery_in_condition(d.run.power.back().p));
    const std::vector<std::string> &b = d.run.battery;
    ASSERT_EQ(b.size(), 5u);
    EXPECT_EQ(b[0].find("share 1.0000"), std::string::npos) << b[0];
    EXPECT_EQ(b[1].rfind("battery out of condition from 0.0", 0), 0u) << b[1];
    EXPECT_NE(b[1].find(" into the attempt, 4 reads: InstantAmperage -900 mA, ExternalConnected 0"),
              std::string::npos)
        << b[1];
    EXPECT_NE(b[2].find("35 W to NA"), std::string::npos) << b[2];
    EXPECT_NE(b[3].find("NA to 35 W"), std::string::npos) << b[3];
    EXPECT_EQ(b[4], "the Mac slept 18026 s during the attempt, which its times leave out");
    EXPECT_EQ(machine::value(part_end_record(d, o.n, "2026-12-26T00:00:00Z", 1.0, 0), "slept_s"),
              "18026.000");
    // Blind: neither is said while the part runs.
    for (const std::string &s : g.m.said) {
        EXPECT_EQ(s.find("battery"), std::string::npos) << s;
        EXPECT_EQ(s.find("slept"), std::string::npos) << s;
    }
}

TEST(SlotPart, WhatTheBatteryReadsFindChangesNothingAPartTimesOrChooses)
{
    // The same part on the charger and off it for most of its run, with the same reads: the same
    // ledger and the same plans.
    const options o = part_options(part_n());
    const std::uint64_t first_call = first_call_of(o);
    part_rig a, b;
    keep_busy(a, first_call, 600);
    keep_busy(b, first_call, 600);
    b.m.unplugged.push_back({first_call, first_call + ticks_for(500)});
    part_data da, db;
    ASSERT_EQ(drive_part(a, o, da), 0) << da.stopped;
    ASSERT_EQ(drive_part(b, o, db), 0) << db.stopped;
    ASSERT_EQ(a.ledger.size(), b.ledger.size());
    for (std::size_t k = 0; k < a.ledger.size(); ++k) {
        ASSERT_EQ(in_context::ledger_text(a.ledger[k]), in_context::ledger_text(b.ledger[k])) << k;
    }
    ASSERT_EQ(da.plans.size(), db.plans.size());
    ASSERT_FALSE(da.plans.empty());
    for (std::size_t k = 0; k < da.plans.size(); ++k) {
        EXPECT_EQ(da.plans[k].sha256, db.plans[k].sha256);
    }
    EXPECT_EQ(da.run.power.size(), db.run.power.size());
    EXPECT_NE(da.run.battery, db.run.battery);
}

TEST(SlotPart, APartStoppedAtItsLimitKeepsTheReadsItMade)
{
    options o = part_options(part_n());
    const std::uint64_t first_call = first_call_of(o);
    part_rig g;
    keep_busy(g, first_call, 600);
    o.time_limit_s = 300;
    part_data d;
    EXPECT_EQ(drive_part(g, o, d), kTimeLimitExit);
    EXPECT_GE(std::count_if(d.run.power.begin(), d.run.power.end(),
                            [](const power_row &r) { return r.kind == "during"; }),
              4);
    EXPECT_EQ(d.run.power.back().kind, "final");
}

TEST(SlotPart, APartNeedsTheWatchdogsHookBeforeAnythingRuns)
{
    // Entry 16's waits write no ledger line, so their windows beat the heartbeat through alive.
    part_rig g;
    hooks h = fake_hooks(g.m);
    h.alive = nullptr;
    part_data d;
    EXPECT_THROW(
        run_part(table(), part_options(part_n()), "/Users/someone", g.m.t0, h, g.hooks(), d),
        std::logic_error);
    EXPECT_EQ(g.m.start.size(), 0u);
    EXPECT_TRUE(g.ledger.empty());
}

TEST(SlotPart, APartPastItsTimeLimitDuringAWaitStopsThere)
{
    // Other work that never ends: the wait would last 30 minutes, but the limit, checked at each
    // window, stops the part a minute in.
    options o = part_options(part_n());
    std::uint64_t first_call = 0;
    {
        part_rig quiet;
        part_data d;
        ASSERT_EQ(drive_part(quiet, o, d), 0) << d.stopped;
        first_call = quiet.first_call;
    }
    part_rig g;
    g.m.busy.push_back({g.m.t0, ~0ULL});
    o.time_limit_s = ticks_to_ns(first_call - g.m.t0) / 1e9 + 60;
    part_data d;
    EXPECT_EQ(drive_part(g, o, d), kTimeLimitExit);
    EXPECT_NE(d.stopped.find("time limit"), std::string::npos) << d.stopped;
    EXPECT_TRUE(d.void_d);
    EXPECT_GE(g.m.alive, 55);
    EXPECT_LE(g.m.alive, 61);
    ASSERT_FALSE(g.ledger.empty());
    EXPECT_FALSE(g.ledger.back().counts); // stopped in the wait after it
    EXPECT_EQ(d.waits, 0u);               // no timing came after a wait
}

TEST(SlotPart, APlannerGivingOtherBytesStopsThePart)
{
    part_rig g;
    part_hooks p = g.hooks();
    int k = 0;
    p.planners = {g.planner("b0", [&k](std::uint64_t n) {
        planner::planned_tree t = planner::b0(n, false, false);
        if (++k == 3) {
            t = planner::b1prime(n, false, false);
        }
        return std::make_pair(t.chosen, t.plan);
    })};
    part_data d;
    const options o = part_options(part_n());
    EXPECT_EQ(run_part(table(), o, "/Users/someone", g.m.t0, fake_hooks(g.m), p, d), 3);
    EXPECT_TRUE(d.void_d);
    EXPECT_NE(d.stopped.find("other bytes"), std::string::npos) << d.stopped;
    EXPECT_TRUE(g.ledger.empty()); // B3m never began
}

TEST(SlotPart, AFollowingPartLeavesTheLoadAverageUnchecked)
{
    const options first = part_options(part_n());
    options following = first;
    following.following_part = true;
    for (const bool follow : {false, true}) {
        part_rig g;
        g.m.checks.push_back({"load_average", false, "load15 2.39 > 1.00"});
        part_data d;
        const int exit = drive_part(g, follow ? following : first, d);
        if (!follow) {
            EXPECT_EQ(exit, 6);
            EXPECT_EQ(g.m.events("start_out"), 0);
            continue;
        }
        EXPECT_EQ(exit, 0) << d.stopped;
        EXPECT_EQ(machine::value(g.m.preflight, "preflight.load_average"),
                  "ok not checked, a following part (load15 2.39 > 1.00)");
        EXPECT_EQ(machine::value(g.m.start, "following_part"), "1");
    }
}

TEST(SlotPart, AB3mChoiceThatFailsSectionFourIsNoPlan)
{
    // docs/prereg.md section 5: if B3m's choice fails section 4, B3m has no plan at that N.
    part_rig g;
    g.b3m_fails = true;
    part_data d;
    const options o = part_options(part_n());
    ASSERT_EQ(drive_part(g, o, d), 0) << d.stopped;
    ASSERT_FALSE(d.checks.empty());
    EXPECT_EQ(d.checks[0].role, "b3m");
    EXPECT_EQ(d.checks[0].a.verdict, "fail");
    ASSERT_EQ(d.plans.size(), 1u);
    EXPECT_EQ(d.plans[0].role, "b4");
    EXPECT_EQ(d.b4_choice, 1);
    bool noted = false;
    for (const std::string &s : d.notes) {
        noted = noted || s.find("B3m has no plan") != std::string::npos;
    }
    EXPECT_TRUE(noted);
    const aa::key_values end = part_end_record(d, o.n, "2026-12-17T00:00:00Z", 1.0, 0);
    EXPECT_EQ(machine::value(end, "b3m_plan"), "0");
}

TEST(SlotPart, AStopInTheOpeningIsNoAttemptAndSaysWhy)
{
    part_rig g;
    g.m.start_out_ok = false;
    part_data d;
    EXPECT_EQ(drive_part(g, part_options(part_n()), d), 3);
    EXPECT_FALSE(d.started);
    EXPECT_FALSE(d.void_d);
    EXPECT_EQ(d.stopped, "cannot write start.tsv; nothing timed");
    EXPECT_TRUE(g.calls.empty());
    const aa::key_values v = part_void_lines(d);
    EXPECT_EQ(machine::value(v, "void_d"), "no attempt started");
    EXPECT_EQ(machine::value(v, "void_d_reason"), "cannot write start.tsv; nothing timed");
    const aa::key_values end = part_end_record(d, 16, "2026-12-17T00:00:00Z", 1.0, 3);
    EXPECT_EQ(machine::value(end, "started"), "0");
}

TEST(SlotPart, SpinsAndReRunsAreCountedFromTheLedger)
{
    in_context::ledger_line l;
    l.what = "whole";
    l.t.probe_doublings = 7;
    for (int b = 0; b < 3; ++b) {
        l.t.tries.push_back({b, 0, {}, false});
    }
    l.t.tries.push_back({1, 1, {}, false}); // batch 1 re-run once
    EXPECT_EQ(spins_of(l), 5u);             // the probe's, then one before each of 4 tries
    EXPECT_EQ(reruns_of(l), 1u);
    l.t.tries.clear();
    EXPECT_EQ(spins_of(l), 1u); // a probe that found no m
    l.what = "piece";
    l.t.tries.push_back({0, 0, {}, false});
    EXPECT_EQ(spins_of(l), 0u);
    l.what = "root";
    EXPECT_EQ(spins_of(l), 0u);
    l.what = "whole";
    l.rehearsed = "n 8 is a test length";
    EXPECT_EQ(spins_of(l), 0u); // a rehearsed plan has no spin counted
}

TEST(SlotPart, RowsAsText)
{
    planning_row r;
    r.n = 48;
    r.role = "b0";
    r.sha256 = std::string(64, 'a');
    r.ns = {3.0, 1.0, 2.0};
    EXPECT_EQ(r.format(),
              "48\tb0\t" + std::string(64, 'a') + "\t2.000\t3.000;1.000;2.000\t0\t0\t-");
    r.ns.clear();
    r.note = "no plan (a\tb)";
    r.wait_ms = 5012;
    EXPECT_EQ(r.format(), "48\tb0\t" + std::string(64, 'a') + "\tNA\t-\t0\t5012\tno plan (a b)");
    EXPECT_EQ(planning_row::header(), "n\trole\tsha256\tmedian_ns\tns\tspins\twait_ms\tnote");
    check_row c{48, "b4", 2, {std::string(64, 'b'), 3, 2e-15, 5e-17, "pass"}};
    EXPECT_EQ(c.format(), "48\tb4\t2\t" + std::string(64, 'b') + "\t3\t2e-15\t5e-17\tpass");
}

} // namespace
