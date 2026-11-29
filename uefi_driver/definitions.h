#ifndef _SUPER_EFI_INCLUDE_
#define _SUPER_EFI_INCLUDE_

#define GNU_EFI_USE_MS_ABI 1

#define MicrosoftCallingType __attribute__((ms_abi))

#include <efi.h>
#include <efilib.h>

// Dummy protocol struct
typedef struct _DummyProtocalData {
    UINTN blank;
} DummyProtocalData;

typedef unsigned long long ptr64;

// Pointers to original functions
extern EFI_GET_TIME oGetTime;
extern EFI_SET_TIME oSetTime;
extern EFI_GET_WAKEUP_TIME oGetWakeupTime;
extern EFI_SET_WAKEUP_TIME oSetWakeupTime;
extern EFI_SET_VIRTUAL_ADDRESS_MAP oSetVirtualAddressMap;
extern EFI_CONVERT_POINTER oConvertPointer;
extern EFI_GET_VARIABLE oGetVariable;
extern EFI_SET_VARIABLE oSetVariable;
extern EFI_GET_NEXT_VARIABLE_NAME oGetNextVariableName;
extern EFI_GET_NEXT_HIGH_MONO_COUNT oGetNextHighMonotonicCount;
extern EFI_RESET_SYSTEM oResetSystem;
extern EFI_UPDATE_CAPSULE oUpdateCapsule;
extern EFI_QUERY_CAPSULE_CAPABILITIES oQueryCapsuleCapabilities;
extern EFI_QUERY_VARIABLE_INFO oQueryVariableInfo;

// Struct containing data used to communicate with the client
// token: shared secret. Only a client that knows COMMAND_TOKEN can run commands,
// so a random program that guessed the variable name cannot drive the driver.
typedef struct _MemoryCommand {
    int magic;
    int operation;
    ptr64 token;
    ptr64 data[6];
} MemoryCommand;

// Functions (Windows only)
typedef int (MicrosoftCallingType* PsLookupProcessByProcessId)(
    void* ProcessId,
    void* OutPEProcess
    );
typedef void* (MicrosoftCallingType* PsGetProcessSectionBaseAddress)(
    void* PEProcess
    );
typedef int (MicrosoftCallingType* MmCopyVirtualMemory)(
    void* SourceProcess,
    void* SourceAddress,
    void* TargetProcess,
    void* TargetAddress,
    ptr64 BufferSize,
    char PreviousMode,
    void* ReturnSize
    );

// NEW: injection support functions
typedef void (MicrosoftCallingType* KeStackAttachProcess)(
    void* Process,
    void* ApcState
    );
typedef void (MicrosoftCallingType* KeUnstackDetachProcess)(
    void* ApcState
    );
typedef int (MicrosoftCallingType* ZwAllocateVirtualMemory)(
    void* ProcessHandle,
    void** BaseAddress,
    ptr64 ZeroBits,
    ptr64* RegionSize,
    ptr64 AllocationType,
    ptr64 Protect
    );
typedef int (MicrosoftCallingType* ZwCreateThreadEx)(
    void* ProcessHandle,
    void* SecurityDescriptor,
    unsigned char CreateSuspended,
    unsigned long StackZeroBits,
    ptr64 StackReserve,
    ptr64 StackCommit,
    void* StartAddress,
    void* Parameter,
    void** ThreadHandle,
    void* ClientId
    );
typedef int (MicrosoftCallingType* ZwProtectVirtualMemory)(
    void* ProcessHandle,
    void** BaseAddress,
    ptr64* RegionSize,
    unsigned int NewProtect,
    unsigned int* OldProtect
    );

EFI_STATUS RunCommand(MemoryCommand* cmd);
EFI_STATUS EFIAPI mySetVariable(IN CHAR16* VariableName, IN EFI_GUID* VendorGuid, IN UINT32 Attributes, IN UINTN DataSize, IN VOID* Data);
VOID EFIAPI SetVirtualAddressMapEvent(IN EFI_EVENT Event, IN VOID* Context);
VOID EFIAPI ExitBootServicesEvent(IN EFI_EVENT Event, IN VOID* Context);
VOID* SetServicePointer(IN OUT EFI_TABLE_HEADER* ServiceTableHeader, IN OUT VOID** ServiceTableFunction, IN VOID* NewFunction);
EFI_STATUS EFI_FUNCTION efi_unload(IN EFI_HANDLE ImageHandle);
EFI_STATUS efi_main(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE* SystemTable);


#endif
