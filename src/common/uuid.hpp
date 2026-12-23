#pragma once

#include <string>

namespace dts {

/// Generate a version-4 (random) UUID string in the standard
/// 8-4-4-4-12 hex format.  Uses <random> with a properly seeded
/// engine — suitable for task IDs, not for cryptographic purposes.
std::string generate_uuid();

}  // namespace dts
