# ROB RUN Internal — UEFI driver + manual mapping (EOS bypass)

Cheat **interne** complet pour ROB RUN (Steam, Unity 6 IL2CPP, EOS AntiCheat).
ESP + aimbot + chams + menu in-game, rendus directement sur le swap chain du jeu.

> **Status : FONCTIONNEL.** La DLL RR-Studio est injectée par manual mapping,
> le hook `Present` est installé, et le jeu survit (EOS ne détecte rien).

---

## Architecture

```
Driver UEFI (memory.efi)  ← chargé au boot depuis la clé USB, sous Windows
        │  read / write / allocate / protect  (MmCopyVirtualMemory +
        │  KeStackAttachProcess + ZwAllocateVirtualMemory + ZwProtectVirtualMemory)
        ▼
uefi_map_inject.exe
        │  1. manual map RobRunInternal.dll (sections + imports + relocs + TLS)
        │  2. write stub one-shot (appelle DllMain une fois, puis pass-through)
        │  3. patch kernel32!Sleep → jmp stub (COW-safe, protect RWX puis RX)
        ▼
[le jeu appelle Sleep]
        ▼
stub → rr_mapped_entry(inst, 1, base) → _CRT_INIT → attach_module
        ▼
hook IDXGISwapChain::Present → ESP + menu sur le swap chain du jeu
```

**Pourquoi ça passe EOS :**
- **Manual mapping** (pas de `LoadLibraryA` → pas d'entrée PEB → pas de détection module)
- **Sleep hook one-shot** (pas de `CreateRemoteThread` → pas de scan de thread)
- **protect via driver** (`ZwProtectVirtualMemory` kernel, pas de `VirtualProtect` usermode hooké par EOS)
- **Pass-through** : après le 1er appel, le stub saute direct à la vraie Sleep (thunk target)

---

## Arborescence

```
rob_run_internal/
├── usb/                    ← CONTENU COMPLET DE LA CLÉ USB
│   ├── memory.efi          ← driver (avec token)
│   ├── startup.nsh         ← script de boot
│   ├── README.txt          ← instructions
│   └── EFI\Boot\bootx64.efi
├── uefi_driver/            Driver EFI (GNU-EFI, build dans WSL1)
│   ├── main.c              hook SetVariable + opcodes read/write/alloc/protect
│   ├── definitions.h       types + protocole MemoryCommand
│   ├── Makefile            build → memory.so puis elf2efi.py → memory.efi
│   ├── elf2efi.py          convertit ELF → PE (objcopy n'a plus les cibles efi-*)
│   └── memory.efi          ← À METTRE SUR LA CLÉ USB
├── client/                 Client usermode du driver UEFI
│   ├── efi_mem.h           classe Mem (open/read/write/allocate/protect/module)
│   └── efi_mem.cpp         protocole via NtSetSystemEnvironmentValueEx ("Alex")
├── MedaMan.cpp/.exe        launcher one-click (trouve le PID + injecte)
├── RobRunInternal.dll      la DLL du cheat (à côté de MedaMan.exe)
├── manual_map.h/.cpp       manual mapper PE64 (sections/imports/relocs/exports/TLS)
├── sleep_stub.h            générateur du shellcode (stub one-shot + pass-through)
├── uefi_map_inject.cpp/.exe  injecteur manuel (PID en argument)
├── proc_list.cpp/.exe      trouve le PID de ROB RUN
├── RR_Studio_Internal_src/ source interne complet (ESP/aim/menu/chams)
│   └── tools/gen_offsets.py  régénère robrun_offsets.h depuis dump.cs
└── _archive/               expériences abandonnées (patch EAC, vieux injecteurs, tests)
```

---

## Constantes du protocole UEFI

| constante | valeur |
|---|---|
| `baseOperation` | `0x12824` |
| `VARIABLE_NAME` | `L"Alex"` |
| `COMMAND_MAGIC` | `baseOperation * 0x54642` |
| `COMMAND_TOKEN` / `CMD_TOKEN` | `(baseOperation * 0x7A3C9E1D) ^ 0xA1B2C3D4E5F60718` |
| `OP_INIT` (init read/write) | `* 0x612` |
| `OP_RW` (read/write) | `* 0x823` |
| `OP_BASE` (base module) | `* 0x289` |
| `OP_INIT_EXT` (init injection) | `* 0x615` |
| `OP_ALLOC` (allouer) | `* 0x616` |
| `OP_INJECT` (thread, plus utilisé) | `* 0x617` |
| `OP_PROTECT` (protéger page) | `* 0x618` |

Exports kernel résolus par le client : `PsLookupProcessByProcessId`, `PsGetProcessPeb`,
`MmCopyVirtualMemory`, `KeStackAttachProcess`, `KeUnstackDetachProcess`,
`ZwAllocateVirtualMemory`, `ZwProtectVirtualMemory`, `RtlCreateUserThread`.

---

## Build

### 1. Driver (WSL1 Ubuntu)

```bash
wsl -d Ubuntu bash -c "cd /mnt/c/Users/Mejri/Desktop/rob_run_internal/uefi_driver && make clean && make"
```

Produit `memory.efi` → copier à la racine de la clé USB (avec `startup.nsh` + `EFI\Boot\bootx64.efi`).

### 2. DLL interne (MSVC, /MD)

```bat
cd RR_Studio_Internal_src\RR-Studio-Internal-Source
build_internal.bat
```

Produit `build\RobRunInternal.dll`.

### 3. Injecteur (MSVC)

```bat
cl /EHsc /std:c++17 /O2 /MD /utf-8 client\efi_mem.cpp manual_map.cpp uefi_map_inject.cpp /Fe:uefi_map_inject.exe /link psapi.lib
```

---

## Utilisation

1. **Boote sur la clé USB** (message bleu = driver chargé)
2. **Lance ROB RUN** (Steam)
3. **Double-clique `MedaMan.exe`** → il trouve le PID, mappe la DLL et patche Sleep.
4. **Entre en partie** → menu + ESP.

**Menu :** `INSERT` pour ouvrir/fermer. La barre "MedaMan" en haut permet de déplacer la fenêtre.

### Lancer sans MedaMan (manuel)

```powershell
tasklist | findstr /i "ROB"
uefi_map_inject.exe "RobRunInternal.dll" <PID>
```

Le log de preuve est `%LOCALAPPDATA%\RobRunInternal\entry.log` (`present hook installed`).

---

## Sécurité (token)

Le driver ne répond qu'aux commandes qui contiennent le **token secret** en plus du
magic. Un programme qui devine le nom de variable `"Alex"` mais n'a pas le token est
**rejeté** (la commande tombe dans le `oSetVariable` original).

Le token est **déterministe** (calculé depuis `baseOperation`), donc un rebuild donne
toujours le même. Il est défini à deux endroits qui **doivent rester identiques** :

| fichier | constante |
|---|---|
| `uefi_driver/main.c` | `COMMAND_TOKEN` |
| `client/efi_mem.cpp` | `CMD_TOKEN` |

### Révoquer une clé USB perdue

Si la clé est perdue ou volée, change le token pour que l'ancien driver ne marche
plus avec ton client :

1. Dans `uefi_driver/main.c`, change les constantes de dérivation :
   ```c
   #define COMMAND_TOKEN ((ptr64)(baseOperation * 0x7A3C9E1DULL ^ 0xA1B2C3D4E5F60718ULL))
   ```
   remplace `0x7A3C9E1D` et/ou `0xA1B2C3D4E5F60718` par d'autres valeurs aléatoires.
2. Dans `client/efi_mem.cpp`, applique **exactement la même expression** à `CMD_TOKEN`.
3. Rebuild le driver (WSL) et les clients (MSVC) :
   ```bash
   wsl -d Ubuntu bash -c "cd /mnt/c/Users/Mejri/Desktop/rob_run_internal/uefi_driver && make clean && make"
   ```
   ```bat
   cl /EHsc /std:c++17 /O2 /MD /utf-8 client\efi_mem.cpp manual_map.cpp MedaMan.cpp /Fe:MedaMan.exe /link psapi.lib
   ```
4. Recopie `uefi_driver\memory.efi` sur la clé USB (remplace l'ancien).
5. Reboot.

L'ancienne clé (avec l'ancien token) ne sera plus acceptée par le nouveau client, et
inversement. Tu as "révoqué" le couple perdu.

> ⚠️ Le token est de l'**obfuscation**, pas de la cryptographie : il est embarqué dans
> les binaires. Il bloque un programme aléatoire qui devine `"Alex"`, mais pas quelqu'un
> qui reverse-engineer tes binaires. Pour une vraie révocation, change aussi
> `VARIABLE_NAME` et/ou `baseOperation` puis rebuild tout.

### Retirer le driver

Le driver n'est **pas persistant** : il vit uniquement quand tu bootes sur la clé USB.

Pour le retirer complètement : **reboot sans la clé USB**. Windows démarre normalement,
le driver n'est plus chargé, le PC est normal.

---

## Notes techniques (pièges résolus)

- `MmCopyVirtualMemory` ne peut **pas écrire dans les pages RX** (STATUS_PARTIAL_COPY) →
  il faut `ZwProtectVirtualMemory` (protect RWX → write → restore RX).
- Le `KAPC_STATE` doit être **aligné 16** (`__attribute__((aligned(16)))`) sinon l'alloc échoue.
- `ZwCreateThreadEx`/`NtCreateThreadEx` sont **absents** des exports de ce Windows →
  `RtlCreateUserThread` à la place (mais finalement inutilisé, le Sleep hook suffit).
- La Sleep est un **thunk** (`jmp [rip+disp]`) → il faut sauter vers la **vraie** Sleep (thunk target).
- Le stub ne doit **pas** appeler `VirtualProtect` usermode (hooké par EOS) → le restore est fait
  par le driver, et le stub est un simple pass-through.
- Le DLL interne doit être buildé en **/MD** (CRT dynamique, ucrtbase déjà résident) et le
  **TLS directory zéro** (le manual mapping ne gère pas le TLS).
