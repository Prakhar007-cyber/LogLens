#include "loglens/posting_list.h"

#include <gtest/gtest.h>

#include <random>
#include <set>

using loglens::DocId;
using loglens::PostingList;
namespace postings = loglens::postings;

TEST(Postings, BasicSetOperations) {
    const PostingList a{1, 3, 5, 7, 9};
    const PostingList b{2, 3, 4, 7, 10};
    EXPECT_EQ(postings::intersect(a, b), (PostingList{3, 7}));
    EXPECT_EQ(postings::unite(a, b), (PostingList{1, 2, 3, 4, 5, 7, 9, 10}));
    EXPECT_EQ(postings::subtract(a, b), (PostingList{1, 5, 9}));
}

TEST(Postings, EmptyInputs) {
    const PostingList a{1, 2, 3};
    const PostingList e;
    EXPECT_TRUE(postings::intersect(a, e).empty());
    EXPECT_TRUE(postings::intersect(e, a).empty());
    EXPECT_EQ(postings::unite(a, e), a);
    EXPECT_EQ(postings::subtract(a, e), a);
    EXPECT_TRUE(postings::subtract(e, a).empty());
}

TEST(Postings, GallopingPathMatchesLinearMerge) {
    PostingList big;
    for (DocId i = 0; i < 10000; ++i) big.push_back(i * 3);
    const PostingList small{0, 2, 3, 2999, 3000, 29997, 29998, 40000};
    ASSERT_GE(big.size() / small.size(), postings::kGallopRatio);
    EXPECT_EQ(postings::intersect(small, big), (PostingList{0, 3, 3000, 29997}));
    EXPECT_EQ(postings::intersect(big, small), (PostingList{0, 3, 3000, 29997}));
}

// Property test against std::set as an oracle, across many size ratios so
// both the merge path and the galloping path are exercised.
TEST(Postings, RandomisedAgainstStdSet) {
    std::mt19937_64 rng(1234);
    for (int round = 0; round < 300; ++round) {
        const std::size_t na = rng() % 50;
        const std::size_t nb = rng() % 5000;
        const DocId universe = 1 + rng() % 20000;
        std::set<DocId> sa, sb;
        while (sa.size() < std::min<std::size_t>(na, universe)) sa.insert(rng() % universe);
        while (sb.size() < std::min<std::size_t>(nb, universe)) sb.insert(rng() % universe);
        const PostingList a(sa.begin(), sa.end());
        const PostingList b(sb.begin(), sb.end());

        PostingList inter, uni, diff;
        for (DocId x : sa) {
            if (sb.count(x)) inter.push_back(x);
            else diff.push_back(x);
        }
        std::set<DocId> su(sa);
        su.insert(sb.begin(), sb.end());
        uni.assign(su.begin(), su.end());

        ASSERT_EQ(postings::intersect(a, b), inter) << "round " << round;
        ASSERT_EQ(postings::intersect(b, a), inter) << "round " << round;
        ASSERT_EQ(postings::unite(a, b), uni);
        ASSERT_EQ(postings::subtract(a, b), diff);
    }
}

TEST(Postings, Validity) {
    EXPECT_TRUE(postings::is_valid(PostingList{}));
    EXPECT_TRUE(postings::is_valid(PostingList{1, 2, 9}));
    EXPECT_FALSE(postings::is_valid(PostingList{1, 1}));
    EXPECT_FALSE(postings::is_valid(PostingList{3, 2}));
}
