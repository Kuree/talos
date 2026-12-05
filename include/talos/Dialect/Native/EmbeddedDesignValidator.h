//===- EmbeddedDesignValidator.h - Compile-time design checks --*- C++ -*-===//

#ifndef TALOS_DIALECT_NATIVE_EMBEDDEDDESIGNVALIDATOR_H
#define TALOS_DIALECT_NATIVE_EMBEDDEDDESIGNVALIDATOR_H

#include "mlir/IR/DialectInterface.h"
#include "mlir/Support/TypeID.h"

struct talos_rt_execution_descriptor_v1;

namespace talos::native {

/// Validates a native executable's embedded design database at compile
/// time with the runtime's own loader. The executable checks the serialized
/// image and its layout at startup. The compiler libraries do not link the
/// runtime, so the driver registers this interface only when linking a native
/// executable with the matching runtime.
class EmbeddedDesignValidator
    : public mlir::DialectInterface::Base<EmbeddedDesignValidator> {
public:
  explicit EmbeddedDesignValidator(mlir::Dialect *dialect) : Base(dialect) {}

  /// Whether the runtime accepts the design database `descriptor` names.
  virtual bool
  validate(const talos_rt_execution_descriptor_v1 &descriptor) const = 0;
};

} // namespace talos::native

MLIR_DECLARE_EXPLICIT_TYPE_ID(talos::native::EmbeddedDesignValidator)

#endif // TALOS_DIALECT_NATIVE_EMBEDDEDDESIGNVALIDATOR_H
