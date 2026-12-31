//===- AnalysisTestPasses.h - Analysis test passes ------------*- C++ -*-===//

#ifndef TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
#define TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H

namespace talos {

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
void registerLocalStorageAnalysisTestPass();
void registerLocalUnknownAnalysisTestPass();
void registerSteadyUnknownAnalysisTestPass();
void registerNativeAOTAnalysisTestPass();
void registerMonitorWatchTestPass();
void registerWaiterLoadTestPass();
void registerNativeSizeCensusTestPass();
void registerNativeStateLayoutAnalysisTestPass();
void registerProcessWriteAnalysisTestPass();
void registerRandomProgramTestPass();
void registerRedundantWakeupAnalysisTestPass();
void registerSimulationProcessFrameAnalysisTestPass();
void registerSimulationScheduleAnalysisTestPass();
void registerSimulationVPIAnalysisTestPass();
void registerStaticSpecializationAnalysisTestPass();
void registerSourceAssignmentAnalysisTestPass();
void registerSourcePurityAnalysisTestPass();
void registerSourceNameAnalysisTestPass();
void registerStateDomainTestPasses();
void registerStorageWriteAnalysisTestPass();
void registerTaskActivationAnalysisTestPass();
void registerWaitStabilityAnalysisTestPass();
void registerModuleTestPasses();
void registerNativeBackendTestPipeline();
void registerValueInterfacesTestPass();

} // namespace talos

#endif // TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
