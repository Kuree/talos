//===- AnalysisTestPasses.h - Analysis test passes ------------*- C++ -*-===//

#ifndef TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
#define TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H

namespace talos {

void registerAllAnalysisTestPasses();
void registerAccessFootprintAnalysisTestPass();
void registerActivationMemoryAnalysisTestPass();
void registerActivationPhaseAnalysisTestPass();
void registerActivationSupportAnalysisTestPass();
void registerBoundedLoopAnalysisTestPass();
void registerBytecodeImageTestPass();
void registerClockedGuardArmAnalysisTestPass();
void registerClockInferenceAnalysisTestPass();
void registerContributionMirrorAnalysisTestPass();
void registerDPIEffectAnalysisTestPass();
void registerEvaluationStorageAnalysisTestPass();
void registerGuardedCoverTestPass();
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
void registerNetConnectivityAnalysisTestPass();
void registerObserverWriteAnalysisTestPass();
void registerPostponedChangeAnalysisTestPass();
void registerPrivateStorageAnalysisTestPass();
void registerReferenceWriteAnalysisTestPass();
void registerMonitorWatchTestPass();
void registerWaiterLoadTestPass();
void registerNativeSizeCensusTestPass();
void registerNativeStateLayoutAnalysisTestPass();
void registerProcessWriteAnalysisTestPass();
void registerRandomProgramTestPass();
void registerRedundantWakeupAnalysisTestPass();
void registerSimulationCallGraphTestPass();
void registerSimulationCopyProcessAnalysisTestPass();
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
void registerWaitCoverageTestPass();
void registerWaitStabilityAnalysisTestPass();
void registerModuleTestPasses();
void registerNativeBackendTestPipeline();
void registerValueInterfacesTestPass();

} // namespace talos

#endif // TALOS_TEST_ANALYSIS_ANALYSISTESTPASSES_H
