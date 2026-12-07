#ifndef TALOS_UPF_SAVEINTENT_H
#define TALOS_UPF_SAVEINTENT_H

#ifdef TALOS_ENABLE_UPF
#include "mlir/IR/Location.h"
#include "mlir/Support/LogicalResult.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include <string>
#include <tcl.h>
#include <vector>

namespace talos {
class DesignQuery;

namespace upf_detail {
class SavedIntent {
  struct Command {
    std::string scope;
    std::vector<std::string> contexts;
    std::string words;
  };
  struct Request {
    std::string file, scope;
    mlir::Location location;
  };
  std::vector<Command> commands;
  std::vector<Request> requests;

  std::string script(const Request &request, const DesignQuery &queries) const;

public:
  void record(llvm::StringRef scope, llvm::ArrayRef<std::string> contexts,
              const char *name, Tcl_Size size, Tcl_Obj *const words[]);
  void request(std::string path, std::string scope, mlir::Location location);
  mlir::LogicalResult write(const DesignQuery &queries) const;
};
} // namespace upf_detail
} // namespace talos
#endif

#endif
