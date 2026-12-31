//===- CovergroupSampling.h - Timing of covergroup samples ------*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERGROUPSAMPLING_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERGROUPSAMPLING_H

#include "Detail.h"

namespace talos::simlowering {

/// Whether clock events request an end-of-slot sample (19.3).
mlir::FailureOr<bool> samplesAtEndOfSlot(semantic::SVCovergroupTypeOp group);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERGROUPSAMPLING_H
