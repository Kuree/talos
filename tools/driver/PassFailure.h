//===- PassFailure.h - Name the pass that failed a compile ------*- C++ -*-===//

#ifndef TALOS_DRIVER_PASSFAILURE_H
#define TALOS_DRIVER_PASSFAILURE_H

#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassInstrumentation.h"
#include "mlir/Pass/PassManager.h"

#include <memory>
#include <mutex>
#include <string>

namespace talos::driver {

/// The first pass that failed, for a compile that would otherwise end without
/// saying why. Passes may fail on several threads.
class PassFailureRecord {
public:
  void record(llvm::StringRef name) {
    std::lock_guard<std::mutex> lock(mutex);
    if (pass.empty())
      pass = name.str();
  }
  std::string get() {
    std::lock_guard<std::mutex> lock(mutex);
    return pass;
  }

private:
  std::mutex mutex;
  std::string pass;
};

class PassFailureInstrumentation final : public mlir::PassInstrumentation {
public:
  explicit PassFailureInstrumentation(PassFailureRecord &failure)
      : failure(failure) {}

  void runAfterPassFailed(mlir::Pass *pass, mlir::Operation *) override {
    failure.record(pass->getName());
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
