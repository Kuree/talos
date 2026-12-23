// RUN: talos -O1 --execution-tier=bytecode %S/parameter-dynamic-order.sv -o %t
// RUN: %t | FileCheck %S/parameter-dynamic-order.sv
