// RUN: talos -O0 --execution-tier=bytecode %S/sva-vacuous-order.sv -o %t
// RUN: %t | FileCheck %S/sva-vacuous-order.sv
// RUN: %t +nonvacuous | FileCheck %S/sva-vacuous-order.sv --check-prefix=NONVACUOUS
