#pragma once

// The release version comes from the CMake project (CMakeLists.txt, project(... VERSION ...)), which passes it to
// the terminal program and the CheckerBoard library as REGICIDE_VERSION.
#ifndef REGICIDE_VERSION
#define REGICIDE_VERSION "dev"
#endif

namespace regicide {

inline constexpr const char* ENGINE_NAME = "Regicide " REGICIDE_VERSION;

}  // namespace regicide
