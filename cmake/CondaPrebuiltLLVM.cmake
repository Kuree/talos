# Assemble a checksum-pinned SDK with the host's own micromamba executable.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  set(_talos_conda_platform "osx-arm64")
  set(_talos_conda_lock "${CMAKE_CURRENT_LIST_DIR}/macos-arm64-sdk.lock")
  set(_talos_mamba_sha256
    "500f5074feb8d02c4296ef9921c3650ed2874171805a9fbb8fbb53896433646b")
elseif(_talos_host_processor MATCHES "^(aarch64|arm64|ARM64)$")
  set(_talos_conda_platform "win-arm64")
  set(_talos_conda_lock "${CMAKE_CURRENT_LIST_DIR}/windows-arm64-sdk.lock")
  set(_talos_mamba_sha256
    "2a2f41f6bc3e385899d076794f3f9e664fa264aceb08b0a2eb5380eae7411761")
else()
  set(_talos_conda_platform "win-64")
  set(_talos_conda_lock "${CMAKE_CURRENT_LIST_DIR}/windows-sdk.lock")
  set(_talos_mamba_sha256
    "97a336f4ab794bd96a6a4da5e6ed63e75a1d31830414a182419b23d3b36f3fe0")
endif()
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
  set(_talos_mamba_exe "Library/bin/micromamba.exe")
  set(_talos_conda_sdk_subdir "/Library")
else()
  set(_talos_mamba_exe "bin/micromamba")
  set(_talos_conda_sdk_subdir "")
endif()
file(SHA256 "${_talos_conda_lock}" _talos_conda_lock_hash)
set(_talos_conda_prefix "${CMAKE_BINARY_DIR}/sdk")
set(_talos_conda_stamp "${_talos_conda_prefix}/.talos-sdk-lock")
set(_talos_conda_installed_hash "")
if(EXISTS "${_talos_conda_stamp}")
  file(READ "${_talos_conda_stamp}" _talos_conda_installed_hash)
  string(STRIP "${_talos_conda_installed_hash}" _talos_conda_installed_hash)
endif()
if(NOT _talos_conda_installed_hash STREQUAL _talos_conda_lock_hash)
  if(EXISTS "${_talos_conda_prefix}/conda-meta/history")
    message(FATAL_ERROR
      "The LLVM SDK was installed with a different package lock. Use a "
      "new build directory, or set TALOS_LLVM_INSTALL_DIR to an existing SDK.")
  endif()
  set(_talos_mamba_archive "${CMAKE_BINARY_DIR}/_downloads/micromamba.tar.bz2")
  set(_talos_mamba_dir "${CMAKE_BINARY_DIR}/micromamba")
  file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_downloads" "${_talos_mamba_dir}")
  file(DOWNLOAD
    "https://conda.anaconda.org/conda-forge/${_talos_conda_platform}/micromamba-2.9.0-0.tar.bz2"
    "${_talos_mamba_archive}"
    EXPECTED_HASH "SHA256=${_talos_mamba_sha256}"
    TLS_VERIFY ON SHOW_PROGRESS)
  file(ARCHIVE_EXTRACT INPUT "${_talos_mamba_archive}"
    DESTINATION "${_talos_mamba_dir}"
    PATTERNS "${_talos_mamba_exe}")
  execute_process(
    COMMAND "${_talos_mamba_dir}/${_talos_mamba_exe}" create
      --no-rc --root-prefix "${CMAKE_BINARY_DIR}/mamba-root"
      --prefix "${_talos_conda_prefix}" --file "${_talos_conda_lock}"
      --platform "${_talos_conda_platform}"
      --yes
    RESULT_VARIABLE _talos_mamba_result)
  if(NOT _talos_mamba_result EQUAL 0)
    message(FATAL_ERROR "Could not install the prebuilt LLVM SDK")
  endif()
  file(WRITE "${_talos_conda_stamp}" "${_talos_conda_lock_hash}\n")
endif()
set(TALOS_LLVM_DIST_DIR "${_talos_conda_prefix}${_talos_conda_sdk_subdir}")
