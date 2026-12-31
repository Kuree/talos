add_subdirectory(SourceTokens)
add_subdirectory(SAIF)

if(WIN32)
  # Slang's expected<> header follows the Microsoft STL exception setting.
  # Match Slang's exception ABI in this isolated frontend library.
  set(LLVM_REQUIRES_EH ON)
endif()

add_mlir_library(TalosFrontend
  Frontend.cpp
  FrontendClocking.cpp
  FrontendLateLabels.cpp
  FrontendNodes.cpp
  FrontendPorts.cpp
  FrontendSourceClasses.cpp
  FrontendSourceSyntax.cpp
  FrontendSymbols.cpp
  FrontendTiming.cpp
  FrontendTypes.cpp
  SDF.cpp
  Tokens.cpp

  DEPENDS
  TalosSimulationAttrsIncGen
  TalosSimulationDialectIncGen
  TalosSimulationEnumsIncGen
  TalosSimulationTypesIncGen
  SlangEnumsIncGen
  SlangOpsIncGen
  TalosVPIObjectModelIncGen
  check-slang-ast-inventory

  LINK_LIBS PUBLIC
  TalosSDFIR
  TalosSlangIR
  TalosSourceTokens
  MLIRIR
  MLIRSupport
  slang::slang
)
target_compile_features(obj.TalosFrontend PRIVATE cxx_std_20)
# add_mlir_library compiles these sources in a separate object target.
# Slang's thread, Boost and debug settings are part of its public header ABI.
target_link_libraries(obj.TalosFrontend PRIVATE slang::slang)
