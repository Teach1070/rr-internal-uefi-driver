// sleep_stub.h — shared Sleep-hook stub builder (used by uefi + local test).
//
// The stub runs when the game calls the patched kernel32!Sleep. It must:
//   1. VirtualProtect(Sleep,16,RWX)   — the Sleep page is RX, direct write faults
//   2. restore the original 16 bytes   — so LoadLibrary can't recurse into the hook
//   3. VirtualProtect(Sleep,16,old)    — restore the original page protection
//   4. LoadLibraryA(path)
//   5. jump back to the (now restored) Sleep
//
// Buffer layout (caller builds one RWX page):
//   [0x000] stub code
//   [0x200] saved 16 original Sleep bytes
//   [0x210] old_protect (8 bytes, writable)
//   [0x218] dummy (8 bytes, writable)
//   [0x240] DLL path (ANSI)
#pragma once
#include <cstdint>
#include <vector>

static void emit_mov_imm64(std::vector<uint8_t>& b, uint8_t reglo, uint64_t imm) {
    b.push_back(0x48);                       // REX.W
    b.push_back(0xB8 + reglo);               // mov r64, imm64 (B8=rax,B9=rcx,BA=rdx,B8+8=r8? no)
    for (int i = 0; i < 8; i++) b.push_back((uint8_t)(imm >> (i * 8)));
}
// mov r64, imm64 with full REX (for r8/r9 which need REX.B)
static void emit_mov_imm64_ext(std::vector<uint8_t>& b, uint8_t reg, uint64_t imm) {
    // reg: 0=rax 1=rcx 2=rdx 3=rbx 4=rsp 5=rbp 6=rsi 7=rdi 8=r8 9=r9
    uint8_t rex = 0x48;                       // REX.W
    if (reg >= 8) { rex |= 0x01; reg -= 8; }  // REX.B for r8-r15
    b.push_back(rex);
    b.push_back(0xB8 + reg);
    for (int i = 0; i < 8; i++) b.push_back((uint8_t)(imm >> (i * 8)));
}

static void emit_mov_imm32(std::vector<uint8_t>& b, uint8_t reglo, uint32_t imm) {
    b.push_back(0x48);                       // REX.W
    b.push_back(0xC7);                       // mov r/m64, imm32
    b.push_back(0xC0 + reglo);               // ModRM: 11 reglo
    for (int i = 0; i < 4; i++) b.push_back((uint8_t)(imm >> (i * 8)));
}
static void emit_mov_imm32_ext(std::vector<uint8_t>& b, uint8_t reg, uint32_t imm) {
    uint8_t rex = 0x48;
    if (reg >= 8) { rex |= 0x01; reg -= 8; }
    b.push_back(rex);
    b.push_back(0xC7);
    b.push_back(0xC0 + reg);
    for (int i = 0; i < 4; i++) b.push_back((uint8_t)(imm >> (i * 8)));
}

struct SLEEP_STUB_ADDRS {
    uint64_t sleep, virtprot, saved, old_prot, dummy, path, loadlib;
};

static std::vector<uint8_t> build_sleep_stub(const SLEEP_STUB_ADDRS& a, bool do_load = true) {
    std::vector<uint8_t> s;
    s.push_back(0x51);                              // push rcx (save dwMilliseconds)

    // VirtualProtect(Sleep, 16, PAGE_EXECUTE_READWRITE, &old)
    emit_mov_imm64(s, 1, a.sleep);                  // mov rcx, Sleep
    emit_mov_imm32(s, 2, 16);                       // mov rdx, 16
    emit_mov_imm32_ext(s, 8, 0x40);                 // mov r8, 0x40 (RWX)
    emit_mov_imm64_ext(s, 9, a.old_prot);           // mov r9, &old
    emit_mov_imm64(s, 0, a.virtprot);               // mov rax, VirtualProtect
    s.push_back(0xFF); s.push_back(0xD0);           // call rax

    // restore 16 bytes
    emit_mov_imm64(s, 0, a.sleep);                  // mov rax, Sleep
    emit_mov_imm64(s, 2, a.saved);                  // mov rdx, saved
    s.push_back(0x48); s.push_back(0x8B); s.push_back(0x0A);   // mov rcx, [rdx]
    s.push_back(0x48); s.push_back(0x89); s.push_back(0x08);   // mov [rax], rcx
    s.push_back(0x48); s.push_back(0x8B); s.push_back(0x4A); s.push_back(0x08); // mov rcx, [rdx+8]
    s.push_back(0x48); s.push_back(0x89); s.push_back(0x48); s.push_back(0x08); // mov [rax+8], rcx

    // VirtualProtect(Sleep, 16, old, &dummy)
    emit_mov_imm64(s, 1, a.sleep);                  // mov rcx, Sleep
    emit_mov_imm32(s, 2, 16);                       // mov rdx, 16
    emit_mov_imm64_ext(s, 8, a.old_prot);           // mov r8, &old
    s.push_back(0x4D); s.push_back(0x8B); s.push_back(0x00); // mov r8, [r8]
    emit_mov_imm64_ext(s, 9, a.dummy);              // mov r9, &dummy
    emit_mov_imm64(s, 0, a.virtprot);               // mov rax, VirtualProtect
    s.push_back(0xFF); s.push_back(0xD0);           // call rax

    if (do_load) {
        // LoadLibraryA(path)
        emit_mov_imm64(s, 1, a.path);               // mov rcx, path
        emit_mov_imm64(s, 0, a.loadlib);            // mov rax, LoadLibraryA
        s.push_back(0xFF); s.push_back(0xD0);       // call rax
    }

    // jump back to Sleep
    s.push_back(0x59);                              // pop rcx (restore dwMilliseconds)
    emit_mov_imm64(s, 0, a.sleep);                  // mov rax, Sleep
    s.push_back(0xFF); s.push_back(0xE0);           // jmp rax

    return s;
}

// One-shot pass-through stub: on the FIRST call it optionally runs work, then every
// call (including the first) jumps to the REAL Sleep (the thunk target we resolved).
// No VirtualProtect, no LoadLibrary, no restore — Sleep stays patched forever, and
// the stub becomes a cheap pass-through.
static std::vector<uint8_t> build_passthrough_stub(uint64_t real_sleep, uint64_t flag_addr) {
    std::vector<uint8_t> s;
    // if flag==0: set flag=1 (first call), else skip
    emit_mov_imm64(s, 0, flag_addr);                // mov rax, flag
    s.push_back(0x80); s.push_back(0x38); s.push_back(0x00);  // cmp byte [rax], 0
    s.push_back(0x75); s.push_back(0x03);           // jne +3 (skip the set)
    s.push_back(0xC6); s.push_back(0x00); s.push_back(0x01);  // mov byte [rax], 1
    // jump to real Sleep (rcx = dwMilliseconds is preserved)
    emit_mov_imm64(s, 0, real_sleep);               // mov rax, real Sleep
    s.push_back(0xFF); s.push_back(0xE0);           // jmp rax
    return s;
}
