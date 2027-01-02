//===- ScheduleAttrInterfaces.td - Schedule attr interfaces ----*- td -*-===//

#ifndef TALOS_INTERFACES_SCHEDULEATTRINTERFACES_TD
#define TALOS_INTERFACES_SCHEDULEATTRINTERFACES_TD

include "mlir/IR/OpBase.td"

def LateInlineMetadataAttrInterface
    : AttrInterface<"LateInlineMetadataAttrInterface"> {
  let description = [{
    Marker interface implemented by schedule site attributes whose presence
    indicates late scheduling metadata that blocks simulation inlining.
  }];
  let cppNamespace = "::talos";
}

def ComputeGraphAttrInterface : AttrInterface<"ComputeGraphAttrInterface"> {
  let description = [{
    Interface implemented by the schedule dialect's compute-graph attribute so
    `simulation.design` can carry it without creating a dialect cycle.
  }];
  let cppNamespace = "::talos";
}

def ComputeEffectAttrInterface : AttrInterface<"ComputeEffectAttrInterface"> {
  let description = [{
    Interface implemented by compute-effect attributes carried in
    `simulation.func`'s effect summary without creating a dialect cycle.
  }];
  let cppNamespace = "::talos";
}

def ComputeEffectArrayAttr
    : TypedArrayAttrBase<ComputeEffectAttrInterface, "compute effect array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}

def FragmentABIAttrInterface : AttrInterface<"FragmentABIAttrInterface"> {
  let description = [{
    Interface implemented by fragment ABI attributes attached to
    `simulation.func` without creating a dialect cycle.
  }];
  let cppNamespace = "::talos";
}

def ContinuationSiteAttrInterface
    : AttrInterface<"ContinuationSiteAttrInterface"> {
  let description = [{
    Interface implemented by schedule continuation-site attributes attached to
    simulation suspension operations.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the continuation site identifier.",
      /*retTy=*/"uint32_t",
      /*methodName=*/"getId",
      /*args=*/(ins)
    >,
  ];
}

def TimingSiteAttrInterface : AttrInterface<"TimingSiteAttrInterface"> {
  let description = [{
    Interface implemented by schedule timing-site attributes attached to
    simulation delay suspension operations.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the timing site identifier.",
      /*retTy=*/"uint64_t",
      /*methodName=*/"getId",
      /*args=*/(ins)
    >,
  ];
}

def NBASiteAttrInterface : AttrInterface<"NBASiteAttrInterface"> {
  let description = [{
    Interface implemented by schedule NBA-site attributes attached to
    simulation NBA enqueue operations.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the NBA site identifier.",
      /*retTy=*/"uint64_t",
      /*methodName=*/"getId",
      /*args=*/(ins)
    >,
  ];
}

def EventSiteAttrInterface : AttrInterface<"EventSiteAttrInterface"> {
  let description = [{
    Interface implemented by schedule event-site attributes attached to
    simulation event trigger operations.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the event site identifier.",
      /*retTy=*/"uint64_t",
      /*methodName=*/"getId",
      /*args=*/(ins)
    >,
  ];
}

#endif // TALOS_INTERFACES_SCHEDULEATTRINTERFACES_TD
