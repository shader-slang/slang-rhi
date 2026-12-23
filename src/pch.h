#pragma once

// Precompiled header for the slang-rhi library (see SLANG_RHI_ENABLE_PCH).
//
// Contains the headers that are expensive to parse, rarely change and are used by most translation units:
// the standard library and Slang. Backend specific headers (windows.h, d3d12.h, vulkan.h, ...) are
// intentionally not included, as they would be forced into every translation unit.
//
// This header is only force-included when precompiled headers are enabled, so source files must still
// include everything they use.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <slang.h>
#include <slang-com-helper.h>
#include <slang-com-ptr.h>
