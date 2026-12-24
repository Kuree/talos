// RUN: talos-opt %s --convert-talos-sim-values-to-standard --canonicalize --cse | FileCheck %s

// IEEE 1800-2023 11.5.1: a selection as wide as the value it selects from can
// leave it over one end only. It needs no room beyond that width: a shift of
// the value padded on both sides, of 766 bits here, costs LLVM much time.

// CHECK-LABEL: func.func @extract(
// CHECK-NOT: i766
// CHECK: arith.shli %{{.*}} : i256
// CHECK: arith.shrui %{{.*}} : i256
// CHECK-NOT: i766
// CHECK-LABEL: func.func @insert(
// CHECK-NOT: i766
// CHECK: arith.shli %{{.*}} : i256
// CHECK: arith.shrui %{{.*}} : i256
// CHECK-NOT: i766

// Every comparison below is constant and holds.
// CHECK-LABEL: func.func @extracted()
// CHECK-NEXT: %[[TRUE:.*]] = arith.constant true
// CHECK-NEXT: return %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]] :
// CHECK-LABEL: func.func @inserted()
// CHECK-NEXT: %[[TRUE:.*]] = arith.constant true
// CHECK-NEXT: return %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]], %[[TRUE]] :
module {
  func.func @extract(%value: !simulation.logic<256>, %low: i67)
      -> !simulation.logic<256> {
    %part = simulation.logic.dyn_extract %value from %low : (!simulation.logic<256>, i67) -> !simulation.logic<256>
    return %part : !simulation.logic<256>
  }

  func.func @insert(%value: !simulation.logic<256>,
                    %part: !simulation.logic<256>, %low: i67)
      -> !simulation.logic<256> {
    %updated = simulation.logic.dyn_insert %part into %value at %low : (!simulation.logic<256>, !simulation.logic<256>, i67) -> !simulation.logic<256>
    return %updated : !simulation.logic<256>
  }

  func.func @extracted() -> (i1, i1, i1, i1, i1, i1, i1) {
    %value = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %low0 = simulation.logic.constant -5 : i5, 0 : i5 : !simulation.logic<5>
    %got0 = simulation.logic.dyn_extract %value from %low0 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want0 = simulation.logic.constant 0 : i5, 31 : i5 : !simulation.logic<5>
    %ok0 = simulation.logic.compare case_eq %got0, %want0 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low1 = simulation.logic.constant -4 : i5, 0 : i5 : !simulation.logic<5>
    %got1 = simulation.logic.dyn_extract %value from %low1 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want1 = simulation.logic.constant 0 : i5, 15 : i5 : !simulation.logic<5>
    %ok1 = simulation.logic.compare case_eq %got1, %want1 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low2 = simulation.logic.constant -1 : i5, 0 : i5 : !simulation.logic<5>
    %got2 = simulation.logic.dyn_extract %value from %low2 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want2 = simulation.logic.constant 12 : i5, 25 : i5 : !simulation.logic<5>
    %ok2 = simulation.logic.compare case_eq %got2, %want2 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low3 = simulation.logic.constant 0 : i5, 0 : i5 : !simulation.logic<5>
    %got3 = simulation.logic.dyn_extract %value from %low3 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want3 = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %ok3 = simulation.logic.compare case_eq %got3, %want3 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low4 = simulation.logic.constant 2 : i5, 0 : i5 : !simulation.logic<5>
    %got4 = simulation.logic.dyn_extract %value from %low4 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want4 = simulation.logic.constant 5 : i5, 27 : i5 : !simulation.logic<5>
    %ok4 = simulation.logic.compare case_eq %got4, %want4 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low5 = simulation.logic.constant 5 : i5, 0 : i5 : !simulation.logic<5>
    %got5 = simulation.logic.dyn_extract %value from %low5 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want5 = simulation.logic.constant 0 : i5, 31 : i5 : !simulation.logic<5>
    %ok5 = simulation.logic.compare case_eq %got5, %want5 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low6 = simulation.logic.constant 0 : i5, 1 : i5 : !simulation.logic<5>
    %got6 = simulation.logic.dyn_extract %value from %low6 : (!simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want6 = simulation.logic.constant 0 : i5, 31 : i5 : !simulation.logic<5>
    %ok6 = simulation.logic.compare case_eq %got6, %want6 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    return %ok0, %ok1, %ok2, %ok3, %ok4, %ok5, %ok6 : i1, i1, i1, i1, i1, i1, i1
  }

  func.func @inserted() -> (i1, i1, i1, i1, i1, i1, i1) {
    %value = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %part = simulation.logic.constant 11 : i5, 25 : i5 : !simulation.logic<5>
    %low0 = simulation.logic.constant -5 : i5, 0 : i5 : !simulation.logic<5>
    %got0 = simulation.logic.dyn_insert %part into %value at %low0 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want0 = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %ok0 = simulation.logic.compare case_eq %got0, %want0 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low1 = simulation.logic.constant -4 : i5, 0 : i5 : !simulation.logic<5>
    %got1 = simulation.logic.dyn_insert %part into %value at %low1 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want1 = simulation.logic.constant 22 : i5, 13 : i5 : !simulation.logic<5>
    %ok1 = simulation.logic.compare case_eq %got1, %want1 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low2 = simulation.logic.constant -1 : i5, 0 : i5 : !simulation.logic<5>
    %got2 = simulation.logic.dyn_insert %part into %value at %low2 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want2 = simulation.logic.constant 21 : i5, 12 : i5 : !simulation.logic<5>
    %ok2 = simulation.logic.compare case_eq %got2, %want2 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low3 = simulation.logic.constant 0 : i5, 0 : i5 : !simulation.logic<5>
    %got3 = simulation.logic.dyn_insert %part into %value at %low3 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want3 = simulation.logic.constant 11 : i5, 25 : i5 : !simulation.logic<5>
    %ok3 = simulation.logic.compare case_eq %got3, %want3 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low4 = simulation.logic.constant 2 : i5, 0 : i5 : !simulation.logic<5>
    %got4 = simulation.logic.dyn_insert %part into %value at %low4 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want4 = simulation.logic.constant 14 : i5, 4 : i5 : !simulation.logic<5>
    %ok4 = simulation.logic.compare case_eq %got4, %want4 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low5 = simulation.logic.constant 5 : i5, 0 : i5 : !simulation.logic<5>
    %got5 = simulation.logic.dyn_insert %part into %value at %low5 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want5 = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %ok5 = simulation.logic.compare case_eq %got5, %want5 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    %low6 = simulation.logic.constant 0 : i5, 1 : i5 : !simulation.logic<5>
    %got6 = simulation.logic.dyn_insert %part into %value at %low6 : (!simulation.logic<5>, !simulation.logic<5>, !simulation.logic<5>) -> !simulation.logic<5>
    %want6 = simulation.logic.constant 22 : i5, 12 : i5 : !simulation.logic<5>
    %ok6 = simulation.logic.compare case_eq %got6, %want6 : (!simulation.logic<5>, !simulation.logic<5>) -> i1
    return %ok0, %ok1, %ok2, %ok3, %ok4, %ok5, %ok6 : i1, i1, i1, i1, i1, i1, i1
  }
}
