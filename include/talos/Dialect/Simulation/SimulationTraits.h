//===- SimulationTraits.h - Simulation operation traits ----------*- C++
//-*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONTRAITS_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONTRAITS_H

#include "mlir/IR/OpDefinition.h"

namespace talos::sim::detail {
/// Verifies that `operation` sits directly in a module or a design, if
/// anywhere.
::mlir::LogicalResult verifyDesignLevel(::mlir::Operation *operation);
} // namespace talos::sim::detail

namespace mlir::OpTrait {

/// Marks a simulation operation that may allocate managed storage: a class
/// object, string, container, reference path, or coverage instance. Where code
/// roots managed values eagerly it is a collection point; under polled
/// collection it only records allocation pressure, and a poll must bound it
/// when it repeats. Calls into compiled code are summarized separately.
template <typename ConcreteType>
class AllocatesManagedStorage
    : public TraitBase<ConcreteType, AllocatesManagedStorage> {};

/// Marks an operation that sits directly in a module or a design, if anywhere:
/// a detached copy has no parent. Finding such operations therefore needs only
/// the operations of module and design blocks, never those of a function body
/// (talos::sim::forEachDesignOp).
template <typename ConcreteType>
class DesignLevel : public TraitBase<ConcreteType, DesignLevel> {
public:
  static LogicalResult verifyTrait(Operation *operation) {
    return ::talos::sim::detail::verifyDesignLevel(operation);
  }
};

/// Marks a `simulation.suspend.*` operation: it ends an activation with a wait.
/// The operation definitions derive it from the name.
template <typename ConcreteType>
class TypedSuspension : public TraitBase<ConcreteType, TypedSuspension> {};

} // namespace mlir::OpTrait

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONTRAITS_H
