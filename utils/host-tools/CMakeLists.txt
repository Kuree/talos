cmake_minimum_required(VERSION 3.20)
project(talos-host-tools LANGUAGES C CXX)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/LLVMVersion.cmake")
if(WIN32)
  include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/WindowsVisualStudio.cmake")
endif()
find_package(LLVM ${TALOS_LLVM_VERSION} EXACT REQUIRED CONFIG)
find_package(MLIR ${TALOS_LLVM_VERSION} EXACT REQUIRED CONFIG)

list(APPEND CMAKE_MODULE_PATH "${LLVM_CMAKE_DIR}" "${MLIR_CMAKE_DIR}")
include(AddLLVM)
include(HandleLLVMOptions)

include_directories(${LLVM_INCLUDE_DIRS} ${MLIR_INCLUDE_DIRS})

get_filename_component(TALOS_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.."
  ABSOLUTE)
set(TALOS_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated" CACHE PATH
  "Output tree shared with target builds")

set(LLVM_LINK_COMPONENTS TableGen)
add_llvm_executable(talos-tblgen DISABLE_LLVM_LINK_LLVM_DYLIB
  "${TALOS_SOURCE_DIR}/utils/talos-tblgen/talos-tblgen.cpp")
llvm_update_compile_flags(talos-tblgen)
target_compile_options(talos-tblgen PRIVATE
  "$<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang,GNU>:-Werror=deprecated-declarations>"
  "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/we4996>")
target_link_libraries(talos-tblgen PRIVATE MLIRTblgenLib)
set_target_properties(talos-tblgen PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

set(_talos_generated_files)
function(talos_add_generated_file relative_output)
  cmake_parse_arguments(ARG "" "TOOL;INPUT" "ARGS;DEPENDS" ${ARGN})
  if(NOT ARG_TOOL OR NOT ARG_INPUT)
    message(FATAL_ERROR
      "talos_add_generated_file requires TOOL and INPUT")
  endif()
  set(output "${TALOS_GENERATED_DIR}/${relative_output}")
  get_filename_component(output_directory "${output}" DIRECTORY)
  add_custom_command(
    OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${output_directory}"
    COMMAND "$<TARGET_FILE:${ARG_TOOL}>" ${ARG_ARGS} "${ARG_INPUT}"
      --write-if-changed -o "${output}" -d "${output}.d"
    DEPENDS ${ARG_TOOL} "${ARG_INPUT}" ${ARG_DEPENDS}
    DEPFILE "${output}.d"
    VERBATIM
    COMMENT "Generating ${relative_output}")
  set_property(GLOBAL APPEND PROPERTY TALOS_HOST_GENERATED_FILES "${output}")
endfunction()

function(talos_register_generated_file)
  cmake_parse_arguments(ARG "" "NAME;OUTPUT;TOOL;INPUT"
    "ARGS;DEPENDS;INCLUDE_DIRS" ${ARGN})
  if(ARG_UNPARSED_ARGUMENTS OR ARG_KEYWORDS_MISSING_VALUES OR
      NOT ARG_NAME OR NOT ARG_OUTPUT OR NOT ARG_TOOL OR NOT ARG_INPUT)
    message(FATAL_ERROR
      "invalid generated-file manifest entry ${ARG_NAME}")
  endif()
  get_property(registered_names GLOBAL PROPERTY TALOS_GENERATED_NAMES)
  get_property(registered_outputs GLOBAL PROPERTY TALOS_GENERATED_OUTPUTS)
  if(ARG_NAME IN_LIST registered_names OR ARG_OUTPUT IN_LIST registered_outputs)
    message(FATAL_ERROR
      "duplicate generated-file NAME or OUTPUT for ${ARG_NAME}")
  endif()
  set_property(GLOBAL APPEND PROPERTY TALOS_GENERATED_NAMES "${ARG_NAME}")
  set_property(GLOBAL APPEND PROPERTY TALOS_GENERATED_OUTPUTS "${ARG_OUTPUT}")
  set(depends)
  foreach(dependency IN LISTS ARG_DEPENDS)
    list(APPEND depends "${TALOS_SOURCE_DIR}/${dependency}")
  endforeach()
  set(include_args)
  foreach(include_dir IN LISTS ARG_INCLUDE_DIRS)
    list(APPEND include_args -I "${TALOS_SOURCE_DIR}/${include_dir}")
  endforeach()
  talos_add_generated_file("${ARG_OUTPUT}"
    TOOL "${ARG_TOOL}"
    INPUT "${TALOS_SOURCE_DIR}/${ARG_INPUT}"
    ARGS ${ARG_ARGS} ${include_args}
    DEPENDS ${depends})
endfunction()

include("${TALOS_SOURCE_DIR}/cmake/TalosGeneratedFiles.cmake")

get_property(_talos_generated_files GLOBAL
  PROPERTY TALOS_HOST_GENERATED_FILES)
add_custom_target(talos-generated-files ALL
  DEPENDS ${_talos_generated_files})
