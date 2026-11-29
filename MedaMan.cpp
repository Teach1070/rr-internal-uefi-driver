// MedaMan.cpp — one-click launcher for the ROB RUN internal cheat.
// Finds the game PID automatically, manual-maps RobRunInternal.dll, patches Sleep.
// Usage: just double-click MedaMan.exe (after booting the USB driver + launching the game).
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "client/efi_mem.h"
#include "sleep_stub.h"
#include "manual_map.h"

static DWORD find_game_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W p = { 0 };
    p.dwSize = sizeof(p);
    DWORD found = 0;
    if (Process32FirstW(snap, &p)) do {
        if (!_wcsicmp(p.szExeFile, L"ROB RUN.exe")) { found = p.th32ProcessID; break; }
    } while (Process32NextW(snap, &p));
    CloseHandle(snap);
    return found;
}

int main() {
    printf("========================================\n");
    printf("   MedaMan - ROB RUN Internal Launcher\n");
    printf("========================================\n\n");

    // 1. find the game
    DWORD pid = 0;
    printf("[*] Looking for ROB RUN.exe...\n");
    for (int i = 0; i < 60 && !pid; i++) {
        pid = find_game_pid();
        if (!pid) Sleep(1000);
    }
    if (!pid) { printf("[-] ROB RUN.exe not found. Start the game first.\n"); printf("Press Enter to exit..."); getchar(); return 1; }
    printf("[+] Game found: PID %u\n", pid);

    // 2. connect to the UEFI driver
    Mem m;
    if (!m.open()) {
        printf("[-] UEFI driver unreachable.\n");
        printf("    Did you boot from the USB stick? (blue message at boot)\n");
        printf("Press Enter to exit..."); getchar(); return 1;
    }
    printf("[+] UEFI driver connected\n");

    // 3. locate the DLL next to this exe
    char exe_path[MAX_PATH], dll_path[MAX_PATH];
    GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    char* slash = strrchr(exe_path, '\\');
    if (slash) *(slash + 1) = 0; else exe_path[0] = 0;
    snprintf(dll_path, MAX_PATH, "%sRobRunInternal.dll", exe_path);
    if (GetFileAttributesA(dll_path) == INVALID_FILE_ATTRIBUTES) {
        printf("[-] RobRunInternal.dll not found next to MedaMan.exe\n");
        printf("Press Enter to exit..."); getchar(); return 1;
    }
    printf("[*] DLL: %s\n", dll_path);

    // 4. manual map
    printf("[*] Manual mapping...\n");
    MapResult mr = manual_map(m, pid, dll_path);
    if (!mr.base) { printf("[-] map failed\n"); printf("Press Enter to exit..."); getchar(); return 1; }
    printf("[+] Mapped at 0x%llX (entry 0x%llX)\n", mr.base, mr.entry);

    // 5. resolve Sleep + real Sleep (thunk target)
    uint64_t sleep_addr = (uint64_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "Sleep");
    uint8_t orig[16] = { 0 };
    if (!m.read(pid, sleep_addr, orig, 16)) { printf("[-] read Sleep failed\n"); getchar(); return 1; }
    uint64_t real_sleep = sleep_addr;
    if (orig[0] == 0x48 && orig[1] == 0xFF && orig[2] == 0x25) {
        int32_t disp = *(int32_t*)(orig + 3);
        m.read(pid, sleep_addr + 7 + disp, &real_sleep, 8);
    }

    // 6. write the one-shot stub
    const size_t BUF_SZ = 0x200;
    uint64_t stub_base = m.allocate(pid, BUF_SZ);
    if (!stub_base || stub_base > 0x7FFFFFFFFFFFULL) { printf("[-] stub alloc failed\n"); getchar(); return 1; }
    uint64_t flag_addr = stub_base + 0x100;

    std::vector<uint8_t> s;
    emit_mov_imm64(s, 0, flag_addr);                    // mov rax, flag
    s.push_back(0x80); s.push_back(0x38); s.push_back(0x00);  // cmp byte [rax], 0
    s.push_back(0x75); s.push_back(0x00);               // jne SKIP (patched below)
    size_t jne_pos = s.size() - 1;
    s.push_back(0xC6); s.push_back(0x00); s.push_back(0x01);  // mov byte [rax], 1
    s.push_back(0x51);                                  // push rcx (save ms)
    emit_mov_imm64(s, 1, mr.base);                      // mov rcx, inst
    emit_mov_imm32(s, 2, 1);                            // mov rdx, DLL_PROCESS_ATTACH
    emit_mov_imm64_ext(s, 8, mr.base);                  // mov r8, reserved (base)
    emit_mov_imm32_ext(s, 9, 0);                        // mov r9, 0
    emit_mov_imm64(s, 0, mr.entry);                     // mov rax, entry
    s.push_back(0xFF); s.push_back(0xD0);               // call rax
    s.push_back(0x59);                                  // pop rcx
    size_t skip_off = s.size();
    s[jne_pos] = (uint8_t)(skip_off - (jne_pos + 1));
    emit_mov_imm64(s, 0, real_sleep);                   // mov rax, real Sleep
    s.push_back(0xFF); s.push_back(0xE0);               // jmp rax

    std::vector<uint8_t> buf(BUF_SZ, 0);
    memcpy(buf.data(), s.data(), s.size());
    if (!m.write(pid, stub_base, buf.data(), BUF_SZ)) { printf("[-] write stub failed\n"); getchar(); return 1; }

    // 7. patch Sleep -> stub
    uint8_t patch[16] = { 0 };
    patch[0] = 0x48; patch[1] = 0xB8; memcpy(patch + 2, &stub_base, 8);
    patch[10] = 0xFF; patch[11] = 0xE0;
    patch[12] = patch[13] = patch[14] = patch[15] = 0x90;

    uint64_t oldP = m.protect(pid, sleep_addr, 16, 0x40);
    if (!oldP || oldP > 0xFF) { printf("[-] protect failed\n"); getchar(); return 1; }
    if (!m.write(pid, sleep_addr, patch, 16)) { printf("[-] patch write failed\n"); getchar(); return 1; }
    m.protect(pid, sleep_addr, 16, (uint32_t)oldP);

    printf("\n[+] MedaMan injected!\n");
    printf("    Enter a match (loading screen triggers Sleep) -> the menu appears.\n");
    printf("    Menu toggle key: INSERT (see the source if it differs).\n");
    printf("\nPress Enter to exit..."); getchar();
    return 0;
}
