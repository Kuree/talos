//===- OperationAttributes.h - Attributes without a dictionary -*- C++ -*-===//

#ifndef TALOS_ANALYSIS_OPERATIONATTRIBUTES_H
#define TALOS_ANALYSIS_OPERATIONATTRIBUTES_H

#include "mlir/IR/Operation.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>

namespace talos::analysis {

/// The named attributes of `op` in name order, as `op->getAttrs()` lists
/// them: the discardable attributes and the inherent ones (its ODS attributes
/// and operand or result segment sizes). For an operation that stores
/// inherent attributes as properties, `getAttrs()` builds and uniques a new
/// dictionary on every call; this reads each property without one. As with
/// `getAttrs()`, properties that are not attributes are left out; no operation
/// of the dialects we walk keeps a symbol reference or a type in one.
inline llvm::SmallVector<mlir::NamedAttribute, 8>
collectAttributes(mlir::Operation *op) {
  mlir::DictionaryAttr discardable = op->getRawDictionaryAttrs();
  llvm::SmallVector<mlir::NamedAttribute, 8> attributes(discardable.begin(),
                                                        discardable.end());
  std::optional<mlir::RegisteredOperationName> info = op->getRegisteredInfo();
  if (!op->getPropertiesStorageSize() || !info)
    return attributes;
  for (mlir::StringAttr name : info->getAttributeNames())
    if (std::optional<mlir::Attribute> value =
            op->getInherentAttr(name.getValue());
        value && *value)
      attributes.emplace_back(name, *value);
  llvm::sort(attributes);
  return attributes;
}

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_OPERATIONATTRIBUTES_H
