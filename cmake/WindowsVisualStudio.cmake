# LLVM's PDB component links Microsoft's DIA SDK on Windows. Support both a
# Visual Studio developer prompt and an ordinary shell using the same SDK.
if(NOT DEFINED ENV{VSINSTALLDIR})
  find_program(_talos_vswhere vswhere
    HINTS "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer")
  if(_talos_vswhere)
    execute_process(COMMAND "${_talos_vswhere}" -latest -products "*"
      -property installationPath
      OUTPUT_VARIABLE _talos_visual_studio OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_talos_visual_studio)
      set(ENV{VSINSTALLDIR} "${_talos_visual_studio}/")
    endif()
  endif()
endif()

if(DEFINED ENV{VSINSTALLDIR} AND NOT LLVM_WINSYSROOT)
  file(TO_CMAKE_PATH "$ENV{VSINSTALLDIR}" _talos_vs_dir)
  cmake_path(APPEND _talos_vs_dir "DIA SDK" OUTPUT_VARIABLE _talos_dia_dir)
  set(MSVC_DIA_SDK_DIR "${_talos_dia_dir}" CACHE PATH "Microsoft DIA SDK")
endif()

# FindDIASDK selects lib/arm64 from the developer-shell target architecture.
# In an ordinary native ARM64 shell its pointer-size fallback selects amd64.
if(NOT DEFINED ENV{VSCMD_ARG_TGT_ARCH} AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|ARM64|aarch64)$")
  set(ENV{VSCMD_ARG_TGT_ARCH} "arm64")
endif()
