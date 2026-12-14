#pragma once

#include <string_view>

/// The version of this CrowdyCPP (0.99.0). A program that was handed the SDK as source, or
/// that wants to say in its own log which SDK it runs, reads it here; a CMake consumer also
/// has `CrowdyCPP_VERSION` from the package. tests/parity/release-version-agreement.test.mjs
/// holds these to `project(CrowdyCPP VERSION ...)` in CMakeLists.txt: change them together.
#define CROWDYCPP_VERSION_MAJOR 0
#define CROWDYCPP_VERSION_MINOR 99
#define CROWDYCPP_VERSION_PATCH 0
#define CROWDYCPP_VERSION "0.99.0"

namespace crowdy {

inline constexpr int kVersionMajor = CROWDYCPP_VERSION_MAJOR;
inline constexpr int kVersionMinor = CROWDYCPP_VERSION_MINOR;
inline constexpr int kVersionPatch = CROWDYCPP_VERSION_PATCH;
/// "0.99.0".
inline constexpr std::string_view kVersion = CROWDYCPP_VERSION;

}  // namespace crowdy
