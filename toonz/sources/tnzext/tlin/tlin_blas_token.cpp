// The process token is not the BLAS library's to change.
//
// On Windows this library links the prebuilt static OpenBLAS
// (thirdparty/openblas/libopenblas_64.lib, built from
// thirdparty/openblas/xianyi-OpenBLAS-e6e87a2). Its first allocator for a
// work buffer, alloc_hugetlb in driver/others/memory.c, opens the process
// token, enables SeLockMemoryPrivilege, tries a large-page VirtualAlloc and
// then "undoes" that with
//
//   AdjustTokenPrivileges(hToken, TRUE, ...)
//
// whose TRUE is DisableAllPrivileges: every privilege of the whole process is
// turned off, whether or not the large pages were granted. The first sparse
// solve of a Plastic deformation (SuperLU calls the BLAS) does this, and from
// then on the process runs without SeChangeNotifyPrivilege (bypass traverse
// checking). A file still opens, but GetFinalPathNameByHandleW with
// FILE_NAME_NORMALIZED is refused with ERROR_ACCESS_DENIED, so every check
// that compares where a handle really lies with the approved path fails
// after the first Plastic render, in the editor and in the automation worker
// alike.
//
// The objects of that library reach these two functions through the import
// slots __imp_OpenProcessToken and __imp_AdjustTokenPrivileges. This file
// defines both slots, so the linker binds the library's calls here instead of
// to advapi32: the token cannot be opened, alloc_hugetlb returns before it
// changes anything and the BLAS takes its buffer from the next allocator
// (ordinary VirtualAlloc pages). Large pages are given up; they need
// SeLockMemoryPrivilege, which an ordinary account does not hold.
//
// No other code of this library may call either function: inside this
// library both are refused.
#if defined(_MSC_VER) && defined(_M_X64)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {

// Neither function is named in this file: a call to it would go through the
// slot defined below and so come back here.
BOOL WINAPI refuseTokenOpen(HANDLE, DWORD, PHANDLE token) {
  if (token) *token = nullptr;
  SetLastError(ERROR_ACCESS_DENIED);
  return FALSE;
}

BOOL WINAPI refuseTokenAdjustment(HANDLE, BOOL, PTOKEN_PRIVILEGES, DWORD,
                                  PTOKEN_PRIVILEGES, PDWORD) {
  SetLastError(ERROR_ACCESS_DENIED);
  return FALSE;
}

using TokenOpen       = BOOL(WINAPI*)(HANDLE, DWORD, PHANDLE);
using TokenAdjustment = BOOL(WINAPI*)(HANDLE, BOOL, PTOKEN_PRIVILEGES, DWORD,
                                      PTOKEN_PRIVILEGES, PDWORD);

}  // namespace

// The x64 import slots the OpenBLAS objects reference (no leading underscore
// on x64). Defined in an object of this library, they are bound before any
// import library is searched.
extern "C" const TokenOpen __imp_OpenProcessToken = &refuseTokenOpen;
extern "C" const TokenAdjustment __imp_AdjustTokenPrivileges =
    &refuseTokenAdjustment;

#endif
