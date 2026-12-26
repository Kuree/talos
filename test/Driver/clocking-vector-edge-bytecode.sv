// The bytecode twin of clocking-vector-edge.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-vector-edge.sv -o %t
// RUN: %t | FileCheck %S/clocking-vector-edge.sv
