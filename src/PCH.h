#pragma once

#include "RE/Starfield.h"
#include "REL/REL.h"
#include "SFSE/SFSE.h"

#include <spdlog/spdlog.h>
#include <xbyak/xbyak.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace logger = spdlog;

using namespace std::literals;
