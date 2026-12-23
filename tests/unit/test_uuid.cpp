#include "common/uuid.hpp"

#include <gtest/gtest.h>
#include <mutex>
#include <regex>
#include <set>
#include <thread>
#include <vector>

TEST(UuidTest, FormatMatchesCanonicalUuid) {
    auto id = dts::generate_uuid();
    // 8-4-4-4-12 hex format, version 4, variant 1.
    std::regex pattern(
        R"(^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$)");
    EXPECT_TRUE(std::regex_match(id, pattern))
        << "UUID does not match v4 format: " << id;
}

TEST(UuidTest, VersionBitIsSet) {
    // The 13th hex char (index 14 in string with hyphens) must be '4'.
    auto id = dts::generate_uuid();
    EXPECT_EQ(id[14], '4') << "Version nibble is not 4 in: " << id;
}

TEST(UuidTest, VariantBitIsSet) {
    // The 17th hex char (index 19) must be one of 8, 9, a, b.
    auto id = dts::generate_uuid();
    char c  = id[19];
    EXPECT_TRUE(c == '8' || c == '9' || c == 'a' || c == 'b')
        << "Variant nibble '" << c << "' is invalid in: " << id;
}

TEST(UuidTest, GeneratesUniqueIds) {
    constexpr int N = 10'000;
    std::set<std::string> ids;
    for (int i = 0; i < N; ++i) {
        ids.insert(dts::generate_uuid());
    }
    EXPECT_EQ(ids.size(), static_cast<size_t>(N))
        << "Collision detected in " << N << " UUIDs";
}

TEST(UuidTest, LengthIsExactly36) {
    EXPECT_EQ(dts::generate_uuid().size(), 36u);
}

TEST(UuidTest, ThreadSafetyNoCollisions) {
    constexpr int NUM_THREADS = 8;
    constexpr int PER_THREAD  = 5'000;

    std::mutex mtx;
    std::set<std::string> all_ids;
    std::vector<std::thread> threads;

    for (int t = 0; t < NUM_THREADS; ++t) {
        threads.emplace_back([&]() {
            std::vector<std::string> local;
            local.reserve(PER_THREAD);
            for (int i = 0; i < PER_THREAD; ++i) {
                local.push_back(dts::generate_uuid());
            }
            std::lock_guard<std::mutex> lock(mtx);
            for (auto& id : local) {
                all_ids.insert(std::move(id));
            }
        });
    }

    for (auto& t : threads) {
        t.join();
    }

    EXPECT_EQ(all_ids.size(), static_cast<size_t>(NUM_THREADS * PER_THREAD))
        << "Collision detected across " << NUM_THREADS << " threads";
}

TEST(UuidTest, AllCharsAreValidHex) {
    // Verify every non-hyphen character is a valid lowercase hex digit.
    auto id = dts::generate_uuid();
    for (size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            EXPECT_EQ(id[i], '-') << "Expected hyphen at position " << i;
        } else {
            EXPECT_TRUE(std::isxdigit(static_cast<unsigned char>(id[i]))
                        && !std::isupper(static_cast<unsigned char>(id[i])))
                << "Invalid hex char '" << id[i] << "' at position " << i;
        }
    }
}
