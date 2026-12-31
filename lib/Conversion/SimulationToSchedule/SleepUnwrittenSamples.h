//===- SleepUnwrittenSamples.h - Samples of unwritten variables -*- C++ -*-===//

#ifndef TALOS_CONVERSION_SIMULATIONTOSCHEDULE_SLEEPUNWRITTENSAMPLES_H
#define TALOS_CONVERSION_SIMULATIONTOSCHEDULE_SLEEPUNWRITTENSAMPLES_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos {

/// Lets the processes that keep the histories and the `$sampled` copies of
/// variables that the design never writes sleep until a VPI client writes one.
void sleepUnwrittenSamples(sim::SimDesignOp design);

} // namespace talos

#endif // TALOS_CONVERSION_SIMULATIONTOSCHEDULE_SLEEPUNWRITTENSAMPLES_H
