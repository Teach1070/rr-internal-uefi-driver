// uefi_map_inject.cpp — manual map a DLL + run its DllMain via a one-shot Sleep hook.
// No LoadLibrary (EOS module-load detection avoided), no usermode VirtualProtect
// (EOS protection hooks avoided). The Sleep patch is a pass-through after the first call.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "client/efi_mem.h"
#include "sleep_stub.h"
#include "manual_map.h"

int main(int argc, char** argv) {
    printf("=== UEFI MANUAL-MAP INJECTOR ===\n\n");
    if (argc < 3) { printf("Usage: uefi_map_inject.exe <dll> <PID>\n"); return 1; }
    const char* dll = argv[1];
    DWORD pid = (DWORD)atoi(argv[2]);

    Mem m;
    if (!m.open()) { printf("[-] driver unreachable\n"); return 1; }
    printf("[+] UEFI driver connected\n");

    // 1. manual map the DLL
    MapResult mr = manual_map(m, pid, dll);
    if (!mr.base) { printf("[-] map failed\n"); return 1; }

    // 2. resolve Sleep + real Sleep (thunk target)
    uint64_t sleep_addr = (uint64_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "Sleep");
    uint8_t orig[16] = { 0 };
    if (!m.read(pid, sleep_addr, orig, 16)) { printf("[-] read Sleep failed\n"); return 1; }
    uint64_t real_sleep = sleep_addr;
    if (orig[0] == 0x48 && orig[1] == 0xFF && orig[2] == 0x25) {
        int32_t disp = *(int32_t*)(orig + 3);
        uint64_t slot = sleep_addr + 7 + disp;
        if (!m.read(pid, slot, &real_sleep, 8)) { printf("[-] read thunk target failed\n"); return 1; }
    }
    printf("[+] Sleep=0x%llX realSleep=0x%llX\n", sleep_addr, real_sleep);

    // 3. allocate RWX for the stub + flag
    const size_t BUF_SZ = 0x200;
    uint64_t stub_base = m.allocate(pid, BUF_SZ);
    if (!stub_base || stub_base > 0x7FFFFFFFFFFFULL) { printf("[-] stub alloc failed\n"); return 1; }
    uint64_t flag_addr = stub_base + 0x100;
    printf("[+] stub buffer at 0x%llX\n", stub_base);

    // 4. build the one-shot DllMain stub
    std::vector<uint8_t> s;
    emit_mov_imm64(s, 0, flag_addr);                    // mov rax, flag
    s.push_back(0x80); s.push_back(0x38); s.push_back(0x00);  // cmp byte [rax], 0
    s.push_back(0x75); s.push_back(0x00);               // jne SKIP (patched below)
    size_t jne_pos = s.size() - 1;
    s.push_back(0xC6); s.push_back(0x00); s.push_back(0x01);  // mov byte [rax], 1
    s.push_back(0x51);                                  // push rcx (save ms)
    emit_mov_imm64(s, 1, mr.base);                      // mov rcx, inst (mapped base)
    emit_mov_imm32(s, 2, 1);                            // mov rdx, 1 (DLL_PROCESS_ATTACH)
    emit_mov_imm64_ext(s, 8, mr.base);                  // mov r8, reserved (mapped base)
    emit_mov_imm32_ext(s, 9, 0);                        // mov r9, 0
    emit_mov_imm64(s, 0, mr.entry);                     // mov rax, entry (rr_mapped_entry)
    s.push_back(0xFF); s.push_back(0xD0);               // call rax
    s.push_back(0x59);                                  // pop rcx (restore ms)
    // SKIP target is here:
    size_t skip_off = s.size();
    s[jne_pos] = (uint8_t)(skip_off - (jne_pos + 1));   // jne rel8
    emit_mov_imm64(s, 0, real_sleep);                   // mov rax, real Sleep
    s.push_back(0xFF); s.push_back(0xE0);               // jmp rax
    printf("[+] stub = %zu bytes\n", s.size());

    std::vector<uint8_t> buf(BUF_SZ, 0);
    memcpy(buf.data(), s.data(), s.size());
    if (!m.write(pid, stub_base, buf.data(), BUF_SZ)) { printf("[-] write stub failed\n"); return 1; }

    // 5. patch Sleep -> jmp stub
    uint8_t patch[16] = { 0 };
    patch[0] = 0x48; patch[1] = 0xB8; memcpy(patch + 2, &stub_base, 8);
    patch[10] = 0xFF; patch[11] = 0xE0;
    patch[12] = patch[13] = patch[14] = patch[15] = 0x90;

    uint64_t oldP = m.protect(pid, sleep_addr, 16, 0x40);
    if (!oldP || oldP > 0xFF) { printf("[-] protect failed (0x%llX)\n", oldP); return 1; }
    if (!m.write(pid, sleep_addr, patch, 16)) { printf("[-] patch write failed\n"); return 1; }
    m.protect(pid, sleep_addr, 16, (uint32_t)oldP);
    printf("[+] patched Sleep -> one-shot DllMain stub\n");

    printf("\n[+] Done. When the game next calls Sleep, DllMain runs and %s is live.\n", dll);
    printf("    Check GAME_INJECTED.txt for the marker.\n");
    return 0;
}
