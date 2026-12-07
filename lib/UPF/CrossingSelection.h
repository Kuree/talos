#ifndef TALOS_UPF_CROSSINGSELECTION_H
#define TALOS_UPF_CROSSINGSELECTION_H

#include "talos/Dialect/UPF/UPFOps.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include <optional>

namespace talos::upf_detail {

std::optional<unsigned> crossingGranularity(
    mlir::ArrayAttr elements, mlir::ArrayAttr excluded, llvm::StringRef instance,
    llvm::StringRef port);

bool hasIsolation(upf::UPFDomainOp domain);
mlir::FailureOr<upf::RepeaterStrategyAttr> selectRepeater(
    upf::UPFDomainOp domain, llvm::StringRef instance, llvm::StringRef port);

llvm::SmallVector<upf::IsolationStrategyAttr>
isolationStrategies(upf::UPFDomainOp domain);

mlir::FailureOr<upf::IsolationStrategyAttr> selectIsolation(
    upf::UPFDomainOp domain, llvm::ArrayRef<upf::IsolationStrategyAttr> rules,
    llvm::StringRef instance, llvm::StringRef port,
    llvm::function_ref<mlir::FailureOr<bool>(upf::IsolationStrategyAttr)>
        applies);

} // namespace talos::upf_detail

#endif
