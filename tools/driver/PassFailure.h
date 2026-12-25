//===- PassFailure.h - Name the pass that failed a compile ------*- C++ -*-===//

#ifndef TALOS_DRIVER_PASSFAILURE_H
#define TALOS_DRIVER_PASSFAILURE_H

#include "talos/Dialect/Simulation/SimulationDialect.h"

#include "mlir/Interfaces/FunctionInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassInstrumentation.h"
#include "mlir/Pass/PassManager.h"

#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace talos::driver {

/// The first pass that failed and where, for a compile that would otherwise end
/// without saying why. Passes may fail on several threads.
class PassFailureRecord {
public:
  void record(llvm::StringRef name, mlir::Operation *operation) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!pass.empty())
      return;
    pass = name.str();
    // The statement, or else the code unit. A whole design has no place in the
    // source that helps.
    if (auto statement = sim::get<sim::metadata::FailedStatement>(operation))
      location = mlir::Location(statement);
    else if (mlir::isa<mlir::FunctionOpInterface>(operation))
      location = operation->getLoc();
  }
  std::string get() {
    std::lock_guard<std::mutex> lock(mutex);
    return pass;
  }
  /// The place in the source, unknown if the pass worked on a whole design.
  mlir::Location getLocation(mlir::MLIRContext *context) {
    std::lock_guard<std::mutex> lock(mutex);
    return location ? *location : mlir::UnknownLoc::get(context);
  }

private:
  std::mutex mutex;
  std::string pass;
  std::optional<mlir::Location> location;
};

class PassFailureInstrumentation final : public mlir::PassInstrumentation {
public:
  explicit PassFailureInstrumentation(PassFailureRecord &failure)
      : failure(failure) {}

  void runAfterPassFailed(mlir::Pass *pass,
                          mlir::Operation *operation) override {
    failure.record(pass->getName(), operation);
  }

private:
  PassFailureRecord &failure;
};

inline void recordPassFailure(mlir::PassManager &manager,
                              PassFailureRecord *failure) {
  if (failure)
    manager.addInstrumentation(
        std::make_unique<PassFailureInstrumentation>(*failure));
}

} // namespace talos::driver

#endif // TALOS_DRIVER_PASSFAILURE_H
