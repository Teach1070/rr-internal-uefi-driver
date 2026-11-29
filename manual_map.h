// manual_map.h — simple PE64 manual mapper (sections + imports + relocs) via the
// UEFI driver. Imports are resolved with GetProcAddress locally and reused directly
// (system DLLs are at the same address in every process).
#pragma once
#include <cstdint>

class Mem;

struct MapResult {
    uint64_t base;        // remote mapped image base
    uint64_t entry;       // remote entry point (DllMain)
    uint32_t size_image;
};

MapResult manual_map(Mem& m, uint64_t pid, const char* dll_path);
