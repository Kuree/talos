add_library(TalosCoverage STATIC
  CoverageDatabase.cpp
  CoverageDatabaseValidator.cpp
  CoverageFileSupport.cpp
)
add_dependencies(TalosCoverage
  TalosCoverageFormatDeclsIncGen
  TalosCoverageFormatParserIncGen
  TalosCoverageFormatSerializerIncGen)
target_include_directories(TalosCoverage PUBLIC
  $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>)
target_compile_features(TalosCoverage PUBLIC cxx_std_17)
llvm_config(TalosCoverage ${TALOS_LLVM_LINK_MODE} Support)
set_target_properties(TalosCoverage PROPERTIES POSITION_INDEPENDENT_CODE ON)
