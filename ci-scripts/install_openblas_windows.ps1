<#
.SYNOPSIS
Build the OpenBLAS static library the Windows build links, from the pinned upstream source.

.DESCRIPTION
tnzext's sparse solves (Plastic deformation) call the BLAS through SuperLU (dgemv_, dtrsv_, ...)
and directly through CBLAS (cblas_dgemv, cblas_daxpy). The library was a prebuilt MinGW archive
of a 2013 OpenBLAS (thirdparty/openblas/xianyi-OpenBLAS-e6e87a2) whose large-page allocator
switched off every privilege of the process; it is built here instead:

  - from the official OpenBLAS release archive, checked against its SHA-256;
  - with the workflow's own MSVC, so it has the application's ABI and C runtime (/MD). MSVC
    builds OpenBLAS's pure C kernels (TARGET=GENERIC): its compiler cannot assemble the
    CPU-specific ones, and the application's BLAS work is a few small sparse solves;
  - as a static library, single-threaded (the application runs its own threads) with locking,
    so that render threads may call it at once;
  - without Fortran, LAPACK or LAPACKE, which nothing here calls, and without large pages
    (HUGETLB_ALLOCATION is off), so the library never touches the process token.

The library is then checked: it must define every BLAS symbol SuperLU and tnzext call, and must
not import OpenProcessToken or AdjustTokenPrivileges.

.PARAMETER Cache
A folder that keeps the built library between runs. A library there that was built from the
same pinned source with the same options is checked and used without building again.

.PARAMETER Destination
Where the build expects the library (thirdparty/openblas/libopenblas_64.lib).

.PARAMETER Generator
The CMake generator of the workflow's Visual Studio.
#>
param(
  [Parameter(Mandatory = $true)][string]$Cache,
  [Parameter(Mandatory = $true)][string]$Destination,
  [string]$Generator = "Visual Studio 18 2026"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$Version = "0.3.34"
$SourceSha256 = "cd7e129868320cc2d033afa920e31202dfe0b8066a5b66661900ccc0f197dfed"
$SourceUrl = "https://github.com/OpenMathLib/OpenBLAS/releases/download/v$Version/OpenBLAS-$Version.tar.gz"
$Options = @(
  "-DTARGET=GENERIC",
  "-DDYNAMIC_ARCH=OFF",
  "-DBINARY=64",
  "-DINTERFACE64=0",
  "-DNOFORTRAN=1",
  "-DBUILD_WITHOUT_LAPACK=ON",
  "-DBUILD_WITHOUT_LAPACKE=ON",
  "-DC_LAPACK=OFF",
  "-DUSE_THREAD=0",
  "-DUSE_OPENMP=0",
  "-DUSE_LOCKING=ON",
  "-DBUILD_STATIC_LIBS=ON",
  "-DBUILD_SHARED_LIBS=OFF",
  "-DBUILD_TESTING=OFF",
  "-DBUILD_BENCHMARKS=OFF",
  "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL"
)
# What SuperLU (thirdparty/superlu/SuperLU_*_64.lib) and tnzext (tlin_cblas_wrap.cpp) call.
$Required = @(
  "cblas_daxpy", "cblas_dgemv",
  "caxpy_", "ccopy_", "cgemm_", "cgemv_", "cswap_", "ctrsm_", "ctrsv_",
  "dasum_", "daxpy_", "dcopy_", "dgemm_", "dgemv_", "dnrm2_", "dswap_", "dtrsm_", "dtrsv_",
  "sasum_", "saxpy_", "scopy_", "sgemm_", "sgemv_", "snrm2_", "sswap_", "strsm_", "strsv_",
  "zaxpy_", "zcopy_", "zgemm_", "zgemv_", "zswap_", "ztrsm_", "ztrsv_"
)
# The 2013 library's large-page allocator disabled every privilege of the process through these.
$Forbidden = @("OpenProcessToken", "AdjustTokenPrivileges")

$LibraryName = "libopenblas_64.lib"
$Provenance = [ordered]@{
  version       = $Version
  source_sha256 = $SourceSha256
  generator     = $Generator
  options       = $Options
}
$ProvenanceText = $Provenance | ConvertTo-Json -Compress

function Assert-Library([string]$Path) {
  # A static library holds each defined and imported name as text in its symbol tables.
  $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($Path))
  $missing = @($Required | Where-Object { -not $text.Contains($_ + [char]0) })
  if ($missing.Count -gt 0) {
    throw "The OpenBLAS library defines no $($missing -join ', ')"
  }
  $found = @($Forbidden | Where-Object { $text.Contains($_) })
  if ($found.Count -gt 0) {
    throw "The OpenBLAS library imports $($found -join ', '): it must not change the process token"
  }
}

function Build-Library([string]$Work, [string]$Library) {
  if (Test-Path -LiteralPath $Work) { Remove-Item -LiteralPath $Work -Recurse -Force }
  New-Item -ItemType Directory -Force -Path $Work | Out-Null
  $archive = Join-Path $Work "OpenBLAS-$Version.tar.gz"
  & curl.exe -fsSL --retry 4 --retry-connrefused --connect-timeout 20 --max-time 300 -o $archive $SourceUrl
  if ($LASTEXITCODE -ne 0) { throw "Could not download $SourceUrl" }
  $digest = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
  if ($digest -ne $SourceSha256) {
    throw "OpenBLAS-$Version.tar.gz has SHA-256 $digest, not the pinned $SourceSha256"
  }
  & tar.exe -xzf $archive -C $Work
  if ($LASTEXITCODE -ne 0) { throw "Could not unpack OpenBLAS-$Version.tar.gz" }
  $source = Join-Path $Work "OpenBLAS-$Version"
  $build = Join-Path $Work "build"
  $install = Join-Path $Work "install"
  & cmake -S $source -B $build -G $Generator -A x64 @Options
  if ($LASTEXITCODE -ne 0) { throw "OpenBLAS did not configure" }
  & cmake --build $build --config Release --parallel
  if ($LASTEXITCODE -ne 0) { throw "OpenBLAS did not build" }
  & cmake --install $build --config Release --prefix $install
  if ($LASTEXITCODE -ne 0) { throw "OpenBLAS did not install" }
  $built = @(Get-ChildItem -LiteralPath (Join-Path $install "lib") -Filter "*.lib" -File)
  if ($built.Count -ne 1) {
    throw "Expected one static library from the OpenBLAS install, found: $($built.Name -join ', ')"
  }
  Copy-Item -LiteralPath $built[0].FullName -Destination $Library -Force
}

New-Item -ItemType Directory -Force -Path $Cache | Out-Null
$library = Join-Path $Cache $LibraryName
$record = Join-Path $Cache "openblas-build.json"
$cached = (Test-Path -LiteralPath $library -PathType Leaf) -and
  (Test-Path -LiteralPath $record -PathType Leaf) -and
  ((Get-Content -LiteralPath $record -Raw).Trim() -eq $ProvenanceText)
if ($cached) {
  Write-Output "Using the OpenBLAS $Version library kept from an earlier build"
} else {
  Remove-Item -LiteralPath $library, $record -Force -ErrorAction SilentlyContinue
  $work = Join-Path ([System.IO.Path]::GetTempPath()) "openblas-$Version-build"
  Build-Library $work $library
  Set-Content -LiteralPath $record -Value $ProvenanceText -Encoding utf8
  Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
Assert-Library $library

$target = Split-Path -Parent $Destination
New-Item -ItemType Directory -Force -Path $target | Out-Null
Copy-Item -LiteralPath $library -Destination $Destination -Force
$size = (Get-Item -LiteralPath $Destination).Length
Write-Output "OpenBLAS $Version ($($Options -join ' ')) installed at $Destination ($size bytes)"
