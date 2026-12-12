// REQUIRES: native-elf
// RUN: %split-file %S/vpi-watch-remove-two-same-slot.sv %t
// RUN: %target_clang -fPIC -shared -nostdlib -DREREGISTER %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines
//
// From the first target callback, remove all watches and register fresh ones
// on level and target. They see only the subsequent changes in this slot,
// including the staged level update and both held updates (IEEE 1800-2023
// 4.6(b), 38.36.1, 38.37.2 and 38.39, lrm-2023.txt lines 3833, 74042-74048,
// 74679 and 74817-74820).
//
// CHECK: registered t=15
// CHECK-NEXT: target=1 t=15
// CHECK-NEXT: live level=0
// CHECK-NEXT: removed
// CHECK-NEXT: level=1 t=15
// CHECK-NEXT: target=2 t=15
// CHECK-NEXT: level=0 t=15
// CHECK-NEXT: final target=2 level=0
// CHECK-NOT: {{.+}}
