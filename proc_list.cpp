// proc_list.cpp — find the actual process name of the game
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <cwchar>

int main() {
    printf("=== processes matching 'rob' or 'run' ===\n\n");

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) { printf("[-] snapshot failed\n"); system("pause"); return 1; }

    PROCESSENTRY32W pe = { sizeof(pe) };
    int found = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            wchar_t low[260] = { 0 };
            for (int i = 0; pe.szExeFile[i] && i < 259; i++) low[i] = towlower(pe.szExeFile[i]);
            if (wcsstr(low, L"rob") || wcsstr(low, L"run")) {
                printf("  PID %6u  %ls\n", pe.th32ProcessID, pe.szExeFile);
                found++;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    if (!found) printf("  (none found)\n");

    printf("\n=== ALL processes (for reference) ===\n");
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                printf("  PID %6u  %ls\n", pe.th32ProcessID, pe.szExeFile);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    system("pause");
    return 0;
}