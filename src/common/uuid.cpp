#include "common/uuid.hpp"

#include <array>
#include <cstdio>
#include <random>

namespace dts {

std::string generate_uuid() {
    // Thread-local engine avoids contention across workers.
    thread_local std::mt19937_64 rng{std::random_device{}()};
    std::uniform_int_distribution<uint64_t> dist;

    uint64_t hi = dist(rng);
    uint64_t lo = dist(rng);

    // Set version 4 (bits 48..51 of hi = 0100).
    hi = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    // Set variant 1 (bits 62..63 of lo = 10).
    lo = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;

    // Format: 8-4-4-4-12
    // All %x arguments cast to unsigned int to match the format specifier
    // (uint16_t would be promoted to int via variadic promotion, mismatching %x).
    std::array<char, 37> buf{};
    std::snprintf(buf.data(), buf.size(),
        "%08x-%04x-%04x-%04x-%012llx",
        static_cast<unsigned>(hi >> 32),
        static_cast<unsigned>((hi >> 16) & 0xFFFF),
        static_cast<unsigned>(hi & 0xFFFF),
        static_cast<unsigned>(lo >> 48),
        static_cast<unsigned long long>(lo & 0x0000FFFFFFFFFFFFULL));

    return std::string(buf.data());
}

}  // namespace dts
