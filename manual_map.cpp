// manual_map.cpp — map a PE64 DLL into a remote process using only Mem (driver read/write/alloc).
// Sections are copied, imports are bound against locally-resolved addresses, base
// relocations are applied. No LoadLibrary, no thread creation.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "manual_map.h"
#include "client/efi_mem.h"

static uint16_t r16(const uint8_t* p, size_t o) { return *(uint16_t*)(p + o); }
static uint32_t r32(const uint8_t* p, size_t o) { return *(uint32_t*)(p + o); }
static uint64_t r64(const uint8_t* p, size_t o) { return *(uint64_t*)(p + o); }

// convert an image RVA to a file offset (sections are laid out differently in the
// file vs the mapped image)
static uint32_t rva_to_file(const uint8_t* p, uint32_t e_lfanew, uint32_t rva) {
    uint32_t coff = e_lfanew + 4;
    uint16_t num_sec = r16(p, coff + 2);
    uint16_t opt_size = r16(p, coff + 16);
    uint32_t opt = coff + 20;
    uint32_t sec_hdr = opt + opt_size;
    for (int i = 0; i < num_sec; i++) {
        const uint8_t* s = p + sec_hdr + i * 40;
        uint32_t vaddr = r32(s, 12), rawsz = r32(s, 16), rawptr = r32(s, 20);
        if (rva >= vaddr && rva < vaddr + rawsz) return rawptr + (rva - vaddr);
    }
    return 0;
}

MapResult manual_map(Mem& m, uint64_t pid, const char* dll_path) {
    MapResult out = { 0, 0, 0 };

    // 1. read the DLL file
    FILE* f = fopen(dll_path, "rb");
    if (!f) { printf("[-] cannot open %s\n", dll_path); return out; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> file(fsz);
    if (fread(file.data(), 1, fsz, f) != (size_t)fsz) { fclose(f); return out; }
    fclose(f);

    const uint8_t* p = file.data();
    if (r16(p, 0) != 0x5A4D) { printf("[-] not MZ\n"); return out; }
    uint32_t e_lfanew = r32(p, 0x3C);
    if (r32(p, e_lfanew) != 0x4550) { printf("[-] not PE\n"); return out; }

    uint32_t coff = e_lfanew + 4;
    uint16_t num_sec = r16(p, coff + 2);
    uint16_t opt_size = r16(p, coff + 16);
    uint32_t opt = coff + 20;

    uint32_t size_image = r32(p, opt + 0x38);
    uint32_t size_headers = r32(p, opt + 0x3C);
    uint32_t entry_rva = r32(p, opt + 0x10);
    uint64_t pref_base = r64(p, opt + 0x18);

    // data directories start at opt + 0x70 (PE32+) or opt + 0x60 (PE32)
    uint32_t ddir = opt + (r16(p, opt) == 0x20B ? 0x70 : 0x60);
    uint32_t imp_rva = r32(p, ddir + 8 * 1);       // import directory
    uint32_t imp_sz  = r32(p, ddir + 8 * 1 + 4);
    uint32_t reloc_rva = r32(p, ddir + 8 * 5);     // base relocation
    uint32_t reloc_sz  = r32(p, ddir + 8 * 5 + 4);
    uint32_t exp_rva = r32(p, ddir + 8 * 0);       // export directory
    uint32_t exp_sz  = r32(p, ddir + 8 * 0 + 4);
    uint32_t tls_rva = r32(p, ddir + 8 * 9);       // TLS directory

    // zero the TLS directory in the headers (manual mapping can't service TLS)
    if (tls_rva || r32(p, ddir + 8 * 9 + 4)) {
        *(uint32_t*)(file.data() + ddir + 8 * 9) = 0;
        *(uint32_t*)(file.data() + ddir + 8 * 9 + 4) = 0;
        printf("[*] zeroed TLS directory\n");
    }

    printf("[*] PE: sections=%u image=0x%X entry=0x%X imp=0x%X reloc=0x%X\n",
           num_sec, size_image, entry_rva, imp_rva, reloc_rva);

    // 2. allocate the image in the game
    uint64_t base = m.allocate(pid, size_image);
    if (!base || base > 0x7FFFFFFFFFFFULL) { printf("[-] alloc image failed (0x%llX)\n", base); return out; }
    printf("[+] image base = 0x%llX\n", base);

    // 3. write headers + sections
    if (!m.write(pid, base, p, size_headers)) { printf("[-] write headers failed\n"); return out; }

    uint32_t sec_hdr = opt + opt_size;
    for (int i = 0; i < num_sec; i++) {
        const uint8_t* s = p + sec_hdr + i * 40;
        uint32_t vsize = r32(s, 8);
        uint32_t vaddr = r32(s, 12);
        uint32_t rawsz = r32(s, 16);
        uint32_t rawptr = r32(s, 20);
        if (rawsz == 0 || rawptr == 0) continue;
        uint32_t n = rawsz < vsize ? rawsz : vsize;
        if (n && !m.write(pid, base + vaddr, p + rawptr, n)) {
            printf("[-] write section %d failed\n", i);
            return out;
        }
    }

    // 4. resolve imports (read PE structure from the FILE via rva_to_file, write IAT to the game)
    if (imp_rva && imp_sz) {
        size_t off = imp_rva;
        int desc_i = 0;
        while (desc_i < 512) {
            uint32_t foff = rva_to_file(p, e_lfanew, (uint32_t)off);
            uint32_t oft = r32(p, foff + 0);
            uint32_t name_rva = r32(p, foff + 12);
            uint32_t ft = r32(p, foff + 16);
            if (name_rva == 0 && ft == 0 && oft == 0) break;

            const char* dll_name = (const char*)p + rva_to_file(p, e_lfanew, name_rva);
            HMODULE lm = GetModuleHandleA(dll_name);
            if (!lm) lm = LoadLibraryA(dll_name);
            if (!lm) { printf("[-] import module %s not loaded\n", dll_name); return out; }

            uint32_t thunk_rva = oft ? oft : ft;   // OriginalFirstThunk if present
            uint32_t iat = ft;
            for (int t = 0; t < 4096; t++) {
                uint32_t tfoff = rva_to_file(p, e_lfanew, thunk_rva + t * 8);
                uint64_t thunk = r64(p, tfoff);
                if (thunk == 0) break;
                uint64_t addr = 0;
                if (thunk & 0x8000000000000000ULL) {
                    addr = (uint64_t)GetProcAddress(lm, (LPCSTR)(uintptr_t)(thunk & 0xFFFF));
                } else {
                    const char* fn = (const char*)p + rva_to_file(p, e_lfanew, (uint32_t)(thunk & 0x7FFFFFFF)) + 2;
                    addr = (uint64_t)GetProcAddress(lm, fn);
                }
                if (!addr) { printf("[-] import resolve failed in %s\n", dll_name); return out; }
                if (!m.write(pid, base + iat + t * 8, &addr, 8)) { printf("[-] write IAT failed\n"); return out; }
            }
            off += 20;   // sizeof IMAGE_IMPORT_DESCRIPTOR
            desc_i++;
        }
        printf("[+] imports resolved\n");
    }

    // 5. apply base relocations (read reloc blocks from FILE, read-modify-write values in game)
    if (reloc_rva && reloc_sz) {
        int64_t delta = (int64_t)base - (int64_t)pref_base;
        size_t off = reloc_rva;
        size_t end = reloc_rva + reloc_sz;
        while (off + 8 <= end) {
            uint32_t foff = rva_to_file(p, e_lfanew, (uint32_t)off);
            uint32_t page = r32(p, foff);
            uint32_t bsz = r32(p, foff + 4);
            if (bsz == 0) break;
            uint32_t n = (bsz - 8) / 2;
            for (uint32_t i = 0; i < n; i++) {
                uint16_t e = r16(p, foff + 8 + i * 2);
                uint16_t type = e >> 12;
                uint16_t roff = e & 0xFFF;
                if (type == 10) {  // DIR64
                    uint64_t val = 0;
                    m.read(pid, base + page + roff, &val, 8);
                    val += delta;
                    m.write(pid, base + page + roff, &val, 8);
                }
            }
            off += bsz;
        }
        printf("[+] relocations applied (delta=0x%llX)\n", delta);
    }

    // 6. resolve the "DllMain" export (custom entry, e.g. rr_mapped_entry) if present
    if (exp_rva && exp_sz) {
        uint32_t eoff = rva_to_file(p, e_lfanew, exp_rva);
        uint32_t num_names = r32(p, eoff + 24);
        uint32_t addr_funcs = r32(p, eoff + 28);
        uint32_t addr_names = r32(p, eoff + 32);
        uint32_t addr_ords = r32(p, eoff + 36);
        for (uint32_t i = 0; i < num_names; i++) {
            uint32_t name_rva = r32(p, rva_to_file(p, e_lfanew, addr_names + i * 4));
            const char* name = (const char*)p + rva_to_file(p, e_lfanew, name_rva);
            if (strcmp(name, "DllMain") == 0) {
                uint16_t ord = r16(p, rva_to_file(p, e_lfanew, addr_ords + i * 2));
                uint32_t func_rva = r32(p, rva_to_file(p, e_lfanew, addr_funcs + ord * 4));
                entry_rva = func_rva;
                printf("[+] found export DllMain -> rva 0x%X\n", func_rva);
                break;
            }
        }
    }

    out.base = base;
    out.entry = base + entry_rva;
    out.size_image = size_image;
    printf("[+] mapped: base=0x%llX entry(DllMain)=0x%llX\n", out.base, out.entry);
    return out;
}
