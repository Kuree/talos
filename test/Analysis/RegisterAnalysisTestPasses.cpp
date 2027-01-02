//===- RegisterAnalysisTestPasses.cpp - Register all analysis test passes -===//

#include "AnalysisTestPasses.h"

namespace talos {

void registerAllAnalysisTestPasses() {
  registerAccessFootprintAnalysisTestPass();
  registerActivationMemoryAnalysisTestPass();
  registerActivationPhaseAnalysisTestPass();
  registerActivationSupportAnalysisTestPass();
  registerBytecodeImageTestPass();
  registerClockInferenceAnalysisTestPass();
  registerDPIEffectAnalysisTestPass();
  registerVPIGateExposureAnalysisTestPass();
  registerClassDispatchAnalysisTestPass();
  registerNativeMethodEligibilityAnalysisTestPass();
  registerBytecodeBootstrapTestPass();
  registerCombinationalDependencyAnalysisTestPass();
  registerCoverageSchemaTestPass();
  registerManagedClassLayoutAnalysisTestPass();
  registerManagedCollectionAnalysisTestPass();
  registerLocalStorageAnalysisTestPass();
  registerLocalUnknownAnalysisTestPass();
  registerSteadyUnknownAnalysisTestPass();
  registerNativeAOTAnalysisTestPass();
  registerNativeWordAnalysisTestPass();
  registerMonitorWatchTestPass();
  registerWaiterLoadTestPass();
  registerNativeSizeCensusTestPass();
  registerNativeStateLayoutAnalysisTestPass();
  registerProcessWriteAnalysisTestPass();
  registerRandomProgramTestPass();
  registerRedundantWakeupAnalysisTestPass();
  registerSimulationEffectAnalysisTestPass();
  registerSimulationProcessFrameAnalysisTestPass();
  registerSimulationScheduleAnalysisTestPass();
  registerSimulationVPIAnalysisTestPass();
  registerStaticSpecializationAnalysisTestPass();
  registerSourceAssignmentAnalysisTestPass();
  registerSourceMemoryAnalysisTestPass();
  registerSourcePurityAnalysisTestPass();
  registerSourceNameAnalysisTestPass();
  registerStateDomainTestPasses();
  registerStorageWriteAnalysisTestPass();
  registerTaskActivationAnalysisTestPass();
  registerThreadObservationAnalysisTestPass();
  registerWaitStabilityAnalysisTestPass();
  registerModuleTestPasses();
  registerNativeBackendTestPipeline();
  registerValueInterfacesTestPass();
}

} // namespace talos
