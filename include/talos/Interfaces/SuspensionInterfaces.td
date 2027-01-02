//===- SuspensionInterfaces.td - Suspension & wait interfaces --*- td -*-===//

#ifndef TALOS_INTERFACES_SUSPENSIONINTERFACES_TD
#define TALOS_INTERFACES_SUSPENSIONINTERFACES_TD

include "mlir/IR/OpBase.td"

def SuspensionOpInterface : OpInterface<"SuspensionOpInterface"> {
  let description = [{
    Implemented by simulation and native schedule operations that transfer
    execution to a scheduler continuation, task call, process control, or
    control boundary.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns true for simulation.suspend.* wait operations.",
      /*retTy=*/"bool",
      /*methodName=*/"isTypedSuspension",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for simulation-level suspending terminators that "
               "end a compute-graph fragment and resume a continuation.",
      /*retTy=*/"bool",
      /*methodName=*/"isSuspensionTerminator",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true when this suspension always yields to the "
               "scheduler before resuming.",
      /*retTy=*/"bool",
      /*methodName=*/"returnsToScheduler",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
  ];
}

def WaitOpInterface : OpInterface<"WaitOpInterface"> {
  let description = [{
    Implemented by simulation and native schedule wait operations that register
    zero or more scheduler wait entries.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the number of runtime wait entries registered by this "
               "wait operation.",
      /*retTy=*/"uint32_t",
      /*methodName=*/"getWaitEntryCount",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return 0;"
    >,
  ];
}

#endif // TALOS_INTERFACES_SUSPENSIONINTERFACES_TD
