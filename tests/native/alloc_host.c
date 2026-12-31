// A C program that counts the allocations of the exported decoder. It puts functions that count in
// its own import table, through which all of its code calls Windows: the host, the library, nex_rt
// and the static C runtime, whose malloc and realloc are the controls. What does not go through
// this table shows in the undefined symbols of the library, which export_test.cpp lists.
#include "export_check.h"
#include "payload_export.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef LPVOID(WINAPI* HeapAllocCall)(HANDLE, DWORD, SIZE_T);
typedef LPVOID(WINAPI* HeapReAllocCall)(HANDLE, DWORD, LPVOID, SIZE_T);
typedef LPVOID(WINAPI* VirtualAllocCall)(LPVOID, SIZE_T, DWORD, DWORD);

static HeapAllocCall heap_alloc;
static HeapReAllocCall heap_re_alloc;
static VirtualAllocCall virtual_alloc;

static volatile int heap_allocs = 0;
static volatile int heap_re_allocs = 0;
static volatile int virtual_allocs = 0;

static LPVOID WINAPI count_heap_alloc(HANDLE heap, DWORD flags, SIZE_T size) {
    ++heap_allocs;
    return heap_alloc(heap, flags, size);
}

static LPVOID WINAPI count_heap_re_alloc(HANDLE heap, DWORD flags, LPVOID block, SIZE_T size) {
    ++heap_re_allocs;
    return heap_re_alloc(heap, flags, block, size);
}

static LPVOID WINAPI count_virtual_alloc(LPVOID address, SIZE_T size, DWORD type, DWORD access) {
    ++virtual_allocs;
    return virtual_alloc(address, size, type, access);
}

// Puts the function in every place of the import table that has the name, and gives what was there
// before, or 0 where there is no such place.
static ULONGLONG replace_import(const char* name, ULONGLONG function) {
    BYTE* const image = (BYTE*)GetModuleHandleW(NULL);
    const IMAGE_NT_HEADERS* const headers =
        (const IMAGE_NT_HEADERS*)(image + ((const IMAGE_DOS_HEADER*)image)->e_lfanew);
    const DWORD imports =
        headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    ULONGLONG found = 0;
    for (const IMAGE_IMPORT_DESCRIPTOR* library = (const IMAGE_IMPORT_DESCRIPTOR*)(image + imports);
         library->Name != 0; ++library) {
        const IMAGE_THUNK_DATA* named =
            (const IMAGE_THUNK_DATA*)(image + library->OriginalFirstThunk);
        IMAGE_THUNK_DATA* place = (IMAGE_THUNK_DATA*)(image + library->FirstThunk);
        for (; named->u1.AddressOfData != 0; ++named, ++place) {
            if (IMAGE_SNAP_BY_ORDINAL(named->u1.Ordinal) ||
                strcmp(((const IMAGE_IMPORT_BY_NAME*)(image + named->u1.AddressOfData))->Name,
                       name) != 0) {
                continue;
            }
            DWORD access = 0;
            if (!VirtualProtect(place, sizeof *place, PAGE_READWRITE, &access)) {
                return 0;
            }
            found = place->u1.Function;
            place->u1.Function = function;
            VirtualProtect(place, sizeof *place, access, &access);
        }
    }
    return found;
}

static int all_allocs(void) { return heap_allocs + heap_re_allocs + virtual_allocs; }

// Whether the call gives the status and allocates nothing.
static int is_free(const uint8_t* input, size_t length, size_t* out, int32_t status) {
    const int before = all_allocs();
    const int32_t given = nex_payload_size(input, length, out);
    return all_allocs() == before && given == status;
}

int main(void) {
    heap_alloc = (HeapAllocCall)replace_import("HeapAlloc", (ULONGLONG)count_heap_alloc);
    heap_re_alloc = (HeapReAllocCall)replace_import("HeapReAlloc", (ULONGLONG)count_heap_re_alloc);
    virtual_alloc =
        (VirtualAllocCall)replace_import("VirtualAlloc", (ULONGLONG)count_virtual_alloc);
    if (heap_alloc == NULL || heap_re_alloc == NULL || virtual_alloc == NULL) {
        puts("an import is missing");
        return 2;
    }

    // Each function that counts does so. A compiler must not see that the memory is not used.
    int before = heap_allocs;
    void* volatile block = malloc(100);
    CHECK(block != NULL && heap_allocs == before + 1);
    before = heap_re_allocs;
    block = realloc(block, 100000);
    CHECK(block != NULL && heap_re_allocs == before + 1);
    free(block);
    before = virtual_allocs;
    void* const page = VirtualAlloc(NULL, 1, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    CHECK(page != NULL && virtual_allocs == before + 1);

    const uint8_t input[] = {3, 78, 101, 120};
    size_t out = 0;
    CHECK(is_free(input, 4, &out, 0));
    CHECK(is_free(NULL, 0, &out, 1));
    CHECK(is_free(input, 0, &out, 1));
    CHECK(is_free(input, 3, &out, 2));
    CHECK(is_free(NULL, 4, &out, 3));
    CHECK(is_free(input, SIZE_MAX, &out, 3));
    CHECK(is_free(input, 4, NULL, 3));

    // The count still works after the calls.
    before = heap_allocs;
    block = malloc(100);
    CHECK(block != NULL && heap_allocs == before + 1);
    free(block);
    return finish();
}
