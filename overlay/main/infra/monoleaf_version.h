#pragma once
#include <string>
#include <cstdlib>
#include <cstring>

// Keep the actual image version monotonic for legacy OTA clients.
// Only presentation changes: 1.0.21 -> 1.0.2, 1.0.22 -> 1.0.3, etc.
inline std::string MonoleafDisplayVersion(const char* build) {
    if (!build) return {};
    if (std::strncmp(build, "1.0.", 4) != 0 || build[4] < '0' || build[4] > '9')
        return build;
    char* end = nullptr;
    const auto patch = std::strtoul(build + 4, &end, 10);
    if (*end == '\0' && patch >= 21 && patch < 1000000)
        return "1.0." + std::to_string(patch - 19);
    return build;
}
