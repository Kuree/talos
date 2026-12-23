// RUN: talos -O0 --execution-tier=bytecode %S/constraint-size-operators.sv -o %t
// RUN: %t | FileCheck %S/constraint-size-operators.sv
