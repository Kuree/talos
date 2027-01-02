//===- Passes.h - Talos UPF pass entrypoints --------------------*- C++ -*-===//

#ifndef TALOS_UPF_PASSES_H
#define TALOS_UPF_PASSES_H

#include "mlir/Pass/Pass.h"

namespace talos {

#define GEN_PASS_DECL
#include "talos/UPF/Passes.h.inc"

#define GEN_PASS_REGISTRATION
#include "talos/UPF/Passes.h.inc"

} // namespace talos

#endif // TALOS_UPF_PASSES_H
