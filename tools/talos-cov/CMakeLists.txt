set(LLVM_TARGET_DEFINITIONS Options.td)
tablegen(LLVM Options.inc -gen-opt-parser-defs)
add_public_tablegen_target(TalosCoverageOptions)

function(embed_coverage_asset filename symbol output_variable)
  set(input "${CMAKE_CURRENT_SOURCE_DIR}/${filename}")
  set(output "${CMAKE_CURRENT_BINARY_DIR}/${filename}.inc")
  if("${filename}" MATCHES "\\.js$")
    set(html_element script)
  elseif("${filename}" MATCHES "\\.css$")
    set(html_element style)
  else()
    set(html_element "")
  endif()
  add_custom_command(
    OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}"
      "-DINPUT=${input}"
      "-DOUTPUT=${output}"
      "-DSYMBOL=${symbol}"
      "-DHTML_ELEMENT=${html_element}"
      -P "${PROJECT_SOURCE_DIR}/cmake/EmbedText.cmake"
    DEPENDS "${input}" "${PROJECT_SOURCE_DIR}/cmake/EmbedText.cmake"
    COMMENT "Embedding ${filename}"
    VERBATIM)
  set_source_files_properties("${output}" PROPERTIES
    GENERATED TRUE HEADER_FILE_ONLY TRUE)
  set(${output_variable} "${output}" PARENT_SCOPE)
endfunction()

embed_coverage_asset(CoverageReport.html CoverageReportHtml coverage_report_html)
embed_coverage_asset(CoverageReport.css CoverageReportCss coverage_report_css)
embed_coverage_asset(CoverageReport.js CoverageReportJavaScript coverage_report_js)

add_llvm_executable(talos-cov talos-cov.cpp Options.cpp
  "${coverage_report_html}"
  "${coverage_report_css}"
  "${coverage_report_js}")
add_dependencies(talos-cov TalosCoverageOptions)
target_include_directories(talos-cov PRIVATE
  "${CMAKE_CURRENT_BINARY_DIR}"
  "${PROJECT_SOURCE_DIR}/lib/Coverage")
target_link_libraries(talos-cov PRIVATE
  TalosCoverage
  TalosSourceTokens)
llvm_config(talos-cov ${TALOS_LLVM_LINK_MODE} Option Support)
target_compile_features(talos-cov PRIVATE cxx_std_17)
set_target_properties(talos-cov PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(EMSCRIPTEN)
  # The web playground's compiler worker turns a run's .obcov into an HTML
  # report with this module, the same way it drives the compiler.
  target_link_options(talos-cov PRIVATE
    "-sMODULARIZE=1"
    "-sEXPORT_NAME=createTalosCovModule"
    "-sEXPORTED_RUNTIME_METHODS=FS,callMain"
    "-sINVOKE_RUN=0"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sENVIRONMENT=web,worker,node")
endif()
