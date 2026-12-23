// RUN: talos -O0 --execution-tier=bytecode %S/constraint-size-guarded.sv -o %t
// RUN: %t | FileCheck %S/constraint-size-guarded.sv
