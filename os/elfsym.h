#pragma once
#include <cstdint>

namespace m5os {

struct Export {
  uint32_t hash;   // 名前の FNV-1a 32 ビット（tools/gen_exports.py と同じ式）。表はこの順
  uintptr_t addr;
};

uint32_t hashName(const char *name);

uint32_t exportCount();
uintptr_t findExport(const char *name);

}  // namespace m5os
