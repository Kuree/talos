// RUN: talos -O0 --execution-tier=bytecode %S/constraint-type-queries.sv -o %t
// RUN: %t | FileCheck %S/constraint-type-queries.sv
