//===- CaseChecks.h - Reachable case violations ----------------*- C++ -*-===//
#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_CASECHECKS_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_CASECHECKS_H

#include "talos/Dialect/Talos/TalosOps.h"

namespace talos::simlowering {

/// Whether the labels and default rule out every report (12.5.3).
bool caseCannotReport(ir::SVCaseStatementOp op);

} // namespace talos::simlowering
#endif
