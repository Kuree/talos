//===- AnalysisTestPasses.h - Analysis test passes ------------*- C++ -*-===//

#ifndef TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
#define TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H

namespace talos {

void registerAllAnalysisTestPasses();
void registerAccessFootprintAnalysisTestPass();
void registerActivationMemoryAnalysisTestPass();
void registerActivationPhaseAnalysisTestPass();
void registerActivationSupportAnalysisTestPass();
void registerBytecodeImageTestPass();
void registerClockInferenceAnalysisTestPass();
void registerDPIEffectAnalysisTestPass();
void registerVPIGateExposureAnalysisTestPass();
void registerClassDispatchAnalysisTestPass();
void registerNativeMethodEligibilityAnalysisTestPass();
void registerBytecodeBootstrapTestPass();
void registerCombinationalDependencyAnalysisTestPass();
void registerCoverageSchemaTestPass();
void registerManagedClassLayoutAnalysisTestPass();
void registerManagedCollectionAnalysisTestPass();
void registerLocalStorageAnalysisTestPass();
void registerLocalUnknownAnalysisTestPass();
void registerSteadyUnknownAnalysisTestPass();
void registerNativeAOTAnalysisTestPass();
void registerNativeWordAnalysisTestPass();
void registerMonitorWatchTestPass();
void registerWaiterLoadTestPass();
void registerNativeSizeCensusTestPass();
void registerNativeStateLayoutAnalysisTestPass();
void registerProcessWriteAnalysisTestPass();
void registerRandomProgramTestPass();
void registerRedundantWakeupAnalysisTestPass();
void registerSimulationEffectAnalysisTestPass();
void registerSimulationProcessFrameAnalysisTestPass();
void registerSimulationScheduleAnalysisTestPass();
void registerSimulationVPIAnalysisTestPass();
void registerStaticSpecializationAnalysisTestPass();
void registerSourceAssignmentAnalysisTestPass();
void registerSourceMemoryAnalysisTestPass();
void registerSourcePurityAnalysisTestPass();
void registerSourceNameAnalysisTestPass();
void registerStateDomainTestPasses();
void registerStorageWriteAnalysisTestPass();
void registerTaskActivationAnalysisTestPass();
void registerThreadObservationAnalysisTestPass();
void registerWaitStabilityAnalysisTestPass();
void registerModuleTestPasses();
void registerNativeBackendTestPipeline();
void registerValueInterfacesTestPass();

} // namespace talos

#endif // TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
