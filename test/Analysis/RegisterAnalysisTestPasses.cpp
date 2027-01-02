//===- RegisterAnalysisTestPasses.cpp - Register all analysis test passes -===//

#include "AnalysisTestPasses.h"

namespace talos {

void registerAllAnalysisTestPasses() {
  registerAccessFootprintAnalysisTestPass();
  registerActivationMemoryAnalysisTestPass();
  registerActivationPhaseAnalysisTestPass();
  registerActivationSupportAnalysisTestPass();
  registerBoundedLoopAnalysisTestPass();
  registerBytecodeImageTestPass();
  registerClockedGuardArmAnalysisTestPass();
  registerClockInferenceAnalysisTestPass();
  registerContributionMirrorAnalysisTestPass();
  registerDPIEffectAnalysisTestPass();
  registerEvaluationStorageAnalysisTestPass();
  registerGuardedCoverTestPass();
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
  registerNetConnectivityAnalysisTestPass();
  registerObserverWriteAnalysisTestPass();
  registerPostponedChangeAnalysisTestPass();
  registerPrivateStorageAnalysisTestPass();
  registerReferenceWriteAnalysisTestPass();
  registerMonitorWatchTestPass();
  registerWaiterLoadTestPass();
  registerNativeSizeCensusTestPass();
  registerNativeStateLayoutAnalysisTestPass();
  registerProcessWriteAnalysisTestPass();
  registerRandomProgramTestPass();
  registerRedundantWakeupAnalysisTestPass();
  registerSimulationCallGraphTestPass();
  registerSimulationCopyProcessAnalysisTestPass();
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
  registerWaitCoverageTestPass();
  registerWaitStabilityAnalysisTestPass();
  registerModuleTestPasses();
  registerNativeBackendTestPipeline();
  registerValueInterfacesTestPass();
}

} // namespace talos
