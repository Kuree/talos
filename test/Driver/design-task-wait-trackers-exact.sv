// RUN: talos -O0 --vpi=off --debug-check-wakeups -DZERO -DEXACT %S/design-task-wait-trackers.sv -o %t
// RUN: %t > %t.out
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %S/design-task-wait-trackers.sv < %t.out

// The same with cycle delays, conditions and an assertion, which the runtime
// serves with trackers of their own (IEEE 1800-2023 9.4.2.3, 14.11, 16.14).

// CHECK-DAG: {{^}}5 z0{{$}}
// CHECK-DAG: {{^}}65 z3{{$}}
// CHECK-DAG: {{^}}65 z00{{$}}
// CHECK-DAG: {{^}}105 z2{{$}}
// CHECK-DAG: {{^}}405 zb{{$}}
// CHECK-DAG: {{^}}2965 zb{{$}}
// CHECK-DAG: {{^}}e 0 100{{$}}
